#include "ow/world/character.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/decode.hpp"
#include "ow/formats/m2.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/model_prep.hpp"
#include "ow/world/textures.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace ow::world {
namespace {

using namespace db::schema;

// CharSections base sections.
constexpr std::uint32_t kSkin = 0, kFace = 1, kFacialHair = 2, kHair = 3, kUnderwear = 4;

std::string directoryOf(std::string_view path) {
    const auto slash = path.find_last_of("\\/");
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash + 1));
}

// orig: CGUnit_C_UpdateCollisionBox @ 0x006D78C0 -> CMovement_SetCollisionSize @ 0x006E9570. A
// model without a collision box keeps the default shape (the client logs NOCOLLISIONBOX and leaves
// the unit's shape as it was).
UnitShape collisionShape(const db::RecordView& modelData, float scale) {
    const float width = modelData.getFloat(CreatureModelData::kCollisionWidth);
    const float height = modelData.getFloat(CreatureModelData::kCollisionHeight);
    if (!(width > 1e-6f) || !(height > 1e-6f)) {
        return {};
    }
    return UnitShape::fromModel(width, height, scale);
}

std::optional<formats::Image> loadImage(const vfs::FileSystem& fs, const std::string& path) {
    auto bytes = fs.read(path);
    if (!bytes) {
        log::warn("character: texture {} not found", path);
        return std::nullopt;
    }
    auto blp = formats::BlpFile::parse(*bytes);
    if (!blp) {
        return std::nullopt;
    }
    auto image = formats::decodeImage(*blp);
    if (!image) {
        return std::nullopt;
    }
    return std::move(*image);
}

// Draws `src` scaled (bilinear) into the rectangle of `dst`, alpha-blended.
void blit(formats::Image& dst, const formats::Image& src, const BodyRect& r) {
    if (src.empty()) {
        return;
    }
    for (std::uint32_t y = 0; y < r.height; ++y) {
        const float sy = std::max(
            0.0f,
            ((static_cast<float>(y) + 0.5f) * static_cast<float>(src.height) / static_cast<float>(r.height)) - 0.5f);
        const auto y0 = std::min(static_cast<std::uint32_t>(sy), src.height - 1);
        const auto y1 = std::min(y0 + 1, src.height - 1);
        const float fy = sy - static_cast<float>(y0);
        for (std::uint32_t x = 0; x < r.width; ++x) {
            const float sx = std::max(
                0.0f,
                ((static_cast<float>(x) + 0.5f) * static_cast<float>(src.width) / static_cast<float>(r.width)) - 0.5f);
            const auto x0 = std::min(static_cast<std::uint32_t>(sx), src.width - 1);
            const auto x1 = std::min(x0 + 1, src.width - 1);
            const float fx = sx - static_cast<float>(x0);
            std::array<float, 4> c{};
            // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic) RGBA pixels from Image::pixel()
            for (int k = 0; k < 4; ++k) {
                const float top = (static_cast<float>(src.pixel(x0, y0)[k]) * (1 - fx)) +
                                  (static_cast<float>(src.pixel(x1, y0)[k]) * fx);
                const float bottom = (static_cast<float>(src.pixel(x0, y1)[k]) * (1 - fx)) +
                                     (static_cast<float>(src.pixel(x1, y1)[k]) * fx);
                c[k] = top * (1 - fy) + bottom * fy;
            }
            const auto d = dst.pixel(r.x + x, r.y + y);
            const float a = c[3] / 255.0f;
            for (int k = 0; k < 3; ++k) {
                d[k] = static_cast<std::uint8_t>(std::lround((c[k] * a) + (static_cast<float>(d[k]) * (1 - a))));
            }
            d[3] = static_cast<std::uint8_t>(std::lround(std::max<float>(d[3], c[3])));
            // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        }
    }
}

// A worn item's ItemDisplayInfo row: its geoset groups, body textures, helmet geoset visibility and models.
ItemDisplay itemDisplay(const db::RecordView& row) {
    using db::schema::ItemDisplayInfo;
    ItemDisplay item;
    for (std::size_t i = 0; i < 3; ++i) {
        item.geosetGroups[i] = row.getUInt32(ItemDisplayInfo::kGeosetGroup0 + i * 4);
    }
    item.flags = row.getUInt32(ItemDisplayInfo::kFlags);
    for (std::size_t r = 0; r < 8; ++r) {
        item.textures[r] = std::string(row.getString(ItemDisplayInfo::kTexture0 + r * 4));
    }
    for (std::size_t i = 0; i < 2; ++i) {
        item.helmetVis[i] = row.getUInt32(ItemDisplayInfo::kHelmetGeosetVis0 + i * 4);
        item.models[i] = std::string(row.getString(ItemDisplayInfo::kModelName0 + i * 4));
        item.modelTextures[i] = std::string(row.getString(ItemDisplayInfo::kModelTexture0 + i * 4));
    }
    return item;
}

// A held item's ItemDisplayInfo row (a weapon, a quiver): only its first model and texture (it hangs on a point, not
// on the body).
std::optional<ItemDisplay> heldDisplay(const db::DbcStore<db::schema::ItemDisplayInfo>& table, std::uint32_t id) {
    using db::schema::ItemDisplayInfo;
    const auto row = id != 0 ? table.find(id) : std::nullopt;
    if (!row) {
        return std::nullopt;
    }
    ItemDisplay item;
    item.models[0] = std::string(row->getString(ItemDisplayInfo::kModelName0));
    item.modelTextures[0] = std::string(row->getString(ItemDisplayInfo::kModelTexture0));
    return item;
}

// CreatureModelData flag 0x10: suppresses weapon attachments (orig: Player_RefreshWeaponSlot 0x0072DBC0).
constexpr std::uint32_t kModelNoWeapons = 0x10;

// The rows of what the character holds: the weapons in hand and the last bag with a model, the quiver (orig:
// 0x004E3CD0 hands every bag to component slot 11 in slot order). They own the rows HeldItems points into.
struct HeldDisplays {
    std::optional<ItemDisplay> mainHand, offHand, ranged, quiver;
    [[nodiscard]] HeldItems items(const Equipment& equipment, std::uint8_t sheathState) const {
        const auto pointer = [](const std::optional<ItemDisplay>& d) { return d ? &*d : nullptr; };
        const auto rangedType = equipment.inventoryType(EquipmentSlot::Ranged);
        return HeldItems{
            .mainHand = pointer(mainHand),
            .offHand = pointer(offHand),
            .offHandIsShield = equipment.inventoryType(EquipmentSlot::OffHand) == kInventoryTypeShield,
            .ranged = pointer(ranged),
            // orig: 0x0072B7F0 / 0x0072DBC0: inventory type 25 (thrown) or 26 (ranged right) -> FUN_004EACD0's
            // `ranged`.
            .rangedInMainHandBranch = rangedType == kInventoryTypeThrown || rangedType == kInventoryTypeRangedRight,
            .quiver = pointer(quiver),
            .sheathState = sheathState,
            .mainHandSheatheType = equipment.sheatheType(EquipmentSlot::MainHand),
            .offHandSheatheType = equipment.sheatheType(EquipmentSlot::OffHand),
            .rangedSheatheType = equipment.sheatheType(EquipmentSlot::Ranged),
            .unitFlags = equipment.unitFlags,
            .unitFlags2 = equipment.unitFlags2,
            .mainHandClass = equipment.itemClass(EquipmentSlot::MainHand),
            .mainHandSubclass = equipment.itemSubclass(EquipmentSlot::MainHand),
            .offHandClass = equipment.itemClass(EquipmentSlot::OffHand),
            .player = equipment.player,
        };
    }
};
HeldDisplays heldDisplays(const db::DbcStore<db::schema::ItemDisplayInfo>& table, const Equipment& equipment) {
    HeldDisplays held{
        .mainHand = heldDisplay(table, equipment.displayId(EquipmentSlot::MainHand)),
        .offHand = heldDisplay(table, equipment.displayId(EquipmentSlot::OffHand)),
        .ranged = heldDisplay(table, equipment.displayId(EquipmentSlot::Ranged)),
        .quiver = std::nullopt,
    };
    for (const auto id : equipment.bagDisplayIds) {
        if (auto bag = heldDisplay(table, id); bag && !bag->models[0].empty()) {
            held.quiver = std::move(bag);
        }
    }
    return held;
}

} // namespace

GeosetSelection GeosetSelection::naked() {
    GeosetSelection g;
    for (std::size_t group = 1; group < g.values.size(); ++group) {
        g.values[group] = 1;
    }
    g[GeosetGroup::Ears] = 2;
    g[GeosetGroup::FacialExtra1] = 0; // these two come from CharacterFacialHairStyles
    g[GeosetGroup::FacialExtra2] = 0;
    return g;
}

std::expected<CharacterLibrary, std::string> CharacterLibrary::load(const db::Database& db) {
    using namespace db::schema;
    auto t = db.tables<CharSections, CharHairGeosets, CharacterFacialHairStyles, ChrRaces, CreatureDisplayInfo,
                       CreatureDisplayInfoExtra, CreatureModelData, ItemDisplayInfo, HelmetGeosetVisData>();
    if (!t) {
        return std::unexpected(t.error());
    }
    return std::apply([](const auto&... tables) { return CharacterLibrary(tables...); }, *t);
}

std::expected<std::string, std::string> CharacterLibrary::raceModel(std::uint8_t race, std::uint8_t gender) const {
    const auto rec = m_races.find(race);
    if (!rec) {
        return std::unexpected(std::format("unknown race {}", race));
    }
    const std::string name(rec->getString(ChrRaces::kClientFileString));
    const char* sex = gender == 0 ? "Male" : "Female";
    return std::format(R"(Character\{}\{}\{}{}.m2)", name, sex, name, sex);
}

std::optional<CharacterLibrary::Section> CharacterLibrary::section(const CharacterAppearance& a, std::uint32_t type,
                                                                   std::uint32_t variation, std::uint32_t color) const {
    for (auto const rec : m_sections) {
        if (rec.getUInt32(CharSections::kRaceId) != a.race || rec.getUInt32(CharSections::kSexId) != a.gender ||
            rec.getUInt32(CharSections::kBaseSection) != type ||
            rec.getUInt32(CharSections::kVariationIndex) != variation ||
            rec.getUInt32(CharSections::kColorIndex) != color) {
            continue;
        }
        return Section{
            {
                std::string(rec.getString(CharSections::kTextureName0)),
                std::string(rec.getString(CharSections::kTextureName1)),
                std::string(rec.getString(CharSections::kTextureName2)),
            },
        };
    }
    return std::nullopt;
}

// The race's display: ChrRaces male/female display -> CreatureDisplayInfo -> CreatureModelData.
void CharacterLibrary::raceCollision(const CharacterAppearance& a, CharacterLook& look) const {
    const auto race = m_races.find(a.race);
    if (!race) {
        return;
    }
    const auto display = race->getUInt32(a.gender == 0 ? ChrRaces::kMaleDisplayId : ChrRaces::kFemaleDisplayId);
    if (const auto info = m_displayInfo.find(display)) {
        if (const auto modelData = m_modelData.find(info->getUInt32(CreatureDisplayInfo::kModelId))) {
            look.collision = collisionShape(*modelData, 1.0f);
        }
    }
}

std::expected<void, std::string> CharacterLibrary::bodyTextures(const CharacterAppearance& a,
                                                                CharacterLook& look) const {
    // Missing combinations fall back to style/colour 0.
    const auto find = [&](std::uint32_t type, std::uint32_t variation, std::uint32_t color) {
        auto s = section(a, type, variation, color);
        if (!s && (variation != 0 || color != 0)) {
            log::debug("character: no CharSections row for race {} sex {} section {} ({}, {}); using (0, 0)", a.race,
                       a.gender, type, variation, color);
            s = section(a, type, 0, 0);
        }
        return s;
    };
    const auto skin = find(kSkin, 0, a.skin);
    if (!skin || skin->textures[0].empty()) {
        return std::unexpected("no skin texture for this race/gender");
    }
    // Composite order: skin, underwear, face, facial hair, scalp (CCharacterComponent).
    look.body.push_back({.texture = skin->textures[0], .region = std::nullopt, .fallback = {}});
    look.skinExtra = skin->textures[1];
    const auto layer = [&](const std::string& tex, BodyRegion region) {
        if (!tex.empty()) {
            look.body.push_back({.texture = tex, .region = region, .fallback = {}});
        }
    };
    if (const auto underwear = find(kUnderwear, 0, a.skin)) {
        layer(underwear->textures[0], BodyRegion::LegUpper);
        layer(underwear->textures[1], BodyRegion::TorsoUpper);
    }
    if (const auto face = find(kFace, a.face, a.skin)) {
        layer(face->textures[0], BodyRegion::FaceLower);
        layer(face->textures[1], BodyRegion::FaceUpper);
    }
    if (const auto facial = find(kFacialHair, a.facialHair, a.hairColor)) {
        layer(facial->textures[0], BodyRegion::FaceLower);
        layer(facial->textures[1], BodyRegion::FaceUpper);
    }
    if (const auto hair = find(kHair, a.hairStyle, a.hairColor)) {
        look.hair = hair->textures[0];
        layer(hair->textures[1], BodyRegion::FaceLower);
        layer(hair->textures[2], BodyRegion::FaceUpper);
    }
    return {};
}

void CharacterLibrary::applyHairGeosets(GeosetSelection& geosets, const CharacterAppearance& a) const {
    for (auto const rec : m_hairGeosets) {
        if (rec.getUInt32(CharHairGeosets::kRaceId) == a.race && rec.getUInt32(CharHairGeosets::kSexId) == a.gender &&
            rec.getUInt32(CharHairGeosets::kVariationId) == a.hairStyle) {
            const auto g = rec.getUInt32(CharHairGeosets::kGeosetId);
            geosets.hair = static_cast<std::uint16_t>(g == 0 ? 1 : g); // bald: the scalp cap
            break;
        }
    }
    for (auto const rec : m_facialHair) {
        if (rec.getUInt32(CharacterFacialHairStyles::kRaceId) == a.race &&
            rec.getUInt32(CharacterFacialHairStyles::kSexId) == a.gender &&
            rec.getUInt32(CharacterFacialHairStyles::kVariationId) == a.facialHair) {
            using enum GeosetGroup;
            constexpr std::array kGroups{FacialHair1, FacialHair3, FacialHair2, FacialExtra1, FacialExtra2};
            for (std::size_t i = 0; i < kGroups.size(); ++i) {
                geosets[kGroups[i]] =
                    static_cast<std::uint16_t>(rec.getUInt32(CharacterFacialHairStyles::kGeoset0 + i * 4));
            }
            break;
        }
    }
}

// Worn items (equipment.hpp): textures over the skin, geosets, cape.
void CharacterLibrary::dress(const CharacterAppearance& a, const Equipment& equipment, std::uint8_t sheathState,
                             std::optional<std::uint8_t> offHandSheathState, std::optional<HandPose> pose, bool baked,
                             CharacterLook& look, GeosetSelection& geosets) const {
    std::array<std::optional<ItemDisplay>, kComponentSlots> items;
    Dressed dressed;
    dressed.baked = baked;
    for (std::size_t s = 0; s < kEquipmentSlots; ++s) {
        const auto component = componentSlot(static_cast<EquipmentSlot>(s));
        const auto row = equipment.displayIds[s] != 0 ? m_itemDisplay.find(equipment.displayIds[s]) : std::nullopt;
        if (!component || !row) {
            continue;
        }
        auto& stored = items[std::to_underlying(*component)];
        stored = itemDisplay(*row);
        dressed[*component] = &*stored;
    }
    // Weapons hang on the hands, the quiver on the back (no body component slot).
    const HeldDisplays held = heldDisplays(m_itemDisplay, equipment);
    HeldItems hands = held.items(equipment, sheathState);
    hands.offHandSheathState = offHandSheathState;
    hands.hands = pose;
    if (const auto race = m_races.find(a.race)) {
        look.attachments = equipmentModels(dressed, hands, race->getString(ChrRaces::kClientPrefix), a.gender);
        // orig: 0x004F24D0 sets component flag 0x10 from the race's flag 0x2 (Tauren, Troll, Draenei).
        dressed.bareFeet = (race->getUInt32(ChrRaces::kFlags) & kRaceBareFeet) != 0;
    }
    applyEquipmentGeosets(geosets, dressed);
    if (const ItemDisplay* helm = dressed[ComponentSlot::Head]) {
        if (const auto vis = m_helmetVis.find(helm->helmetVis[a.gender == 0 ? 0 : 1])) {
            std::array<std::uint32_t, 7> masks{};
            for (std::size_t i = 0; i < masks.size(); ++i) {
                masks[i] = vis->getUInt32(HelmetGeosetVisData::kHide0 + i * 4);
            }
            applyHelmGeosets(geosets, masks, a.race);
        }
    }
    if (!baked) {
        for (auto& item : equipmentBodyLayers(dressed, a.gender)) {
            look.body.push_back(std::move(item));
        }
    }
    look.cape = capeTexture(dressed);
}

std::expected<CharacterLook, std::string>
CharacterLibrary::buildCharacter(const CharacterAppearance& a, const Equipment& equipment, std::uint8_t sheathState,
                                 std::optional<std::uint8_t> offHandSheathState, std::optional<HandPose> hands,
                                 bool baked) const {
    auto model = raceModel(a.race, a.gender);
    if (!model) {
        return std::unexpected(model.error());
    }
    CharacterLook look;
    look.model = *model;
    raceCollision(a, look);
    if (auto body = bodyTextures(a, look); !body) {
        return std::unexpected(std::move(body.error()));
    }
    GeosetSelection geosets = GeosetSelection::naked();
    applyHairGeosets(geosets, a);
    dress(a, equipment, sheathState, offHandSheathState, hands, baked, look, geosets);

    look.geosets = geosets;
    return look;
}

std::expected<CharacterLook, std::string>
CharacterLibrary::character(const CharacterAppearance& a, const Equipment& equipment, std::uint8_t sheathState,
                            std::optional<std::uint8_t> offHandSheathState, std::optional<HandPose> hands) const {
    return buildCharacter(a, equipment, sheathState, offHandSheathState, hands, false);
}

std::expected<CharacterLook, std::string>
CharacterLibrary::creature(std::uint32_t displayId, const Equipment& virtualWeapons, std::uint8_t sheathState) const {
    const auto info = m_displayInfo.find(displayId);
    if (!info) {
        return std::unexpected(std::format("unknown creature display {}", displayId));
    }
    const auto modelData = m_modelData.find(info->getUInt32(CreatureDisplayInfo::kModelId));
    if (!modelData) {
        return std::unexpected(std::format("display {}: unknown model", displayId));
    }
    const bool allowWeapons = (modelData->getUInt32(CreatureModelData::kFlags) & kModelNoWeapons) == 0;

    CharacterLook look;
    if (const auto extraId = info->getUInt32(CreatureDisplayInfo::kExtendedDisplayId); extraId != 0) {
        const auto extra = m_displayExtra.find(extraId);
        if (!extra) {
            return std::unexpected(std::format("display {}: unknown extra {}", displayId, extraId));
        }
        const auto byte = [&](std::size_t off) { return static_cast<std::uint8_t>(extra->getUInt32(off)); };
        const CharacterAppearance a{
            .race = byte(CreatureDisplayInfoExtra::kDisplayRaceId),
            .gender = byte(CreatureDisplayInfoExtra::kDisplaySexId),
            .skin = byte(CreatureDisplayInfoExtra::kSkinId),
            .face = byte(CreatureDisplayInfoExtra::kFaceId),
            .hairStyle = byte(CreatureDisplayInfoExtra::kHairStyleId),
            .hairColor = byte(CreatureDisplayInfoExtra::kHairColorId),
            .facialHair = byte(CreatureDisplayInfoExtra::kFacialHairId),
        };
        // orig: CGUnit_C_ApplyCreatureDisplayItems (0x00730100, loop 0x00730207..0x00730232; identical loop in
        // 0x00730290 at 0x007303F6..0x00730422). Reads CreatureDisplayInfoExtra +0x20 + 4*i for i = 0..10 (head,
        // shoulder, shirt, chest, belt, legs, feet, wrist, hands, tabard, cape) and applies each nonzero id
        // through CCharacterComponent_SetItemByDisplay(i, id, 0) (0x004F2830 -> 0x004F2640).
        // The virtual weapons and unit flags come with the unit (0x0072DBC0 is skipped for CreatureModelData 0x10).
        Equipment npcEquipment = allowWeapons ? virtualWeapons : Equipment{};
        constexpr std::array kNpcSlots{
            EquipmentSlot::Head,  EquipmentSlot::Shoulders, EquipmentSlot::Shirt, EquipmentSlot::Chest,
            EquipmentSlot::Waist, EquipmentSlot::Legs,      EquipmentSlot::Feet,  EquipmentSlot::Wrists,
            EquipmentSlot::Hands, EquipmentSlot::Tabard,    EquipmentSlot::Back,
        };
        for (std::size_t i = 0; i < kNpcSlots.size(); ++i) {
            npcEquipment.displayIds[std::to_underlying(kNpcSlots[i])] =
                extra->getUInt32(CreatureDisplayInfoExtra::kNpcItemDisplay0 + (i * 4));
        }
        const auto bake = extra->getString(CreatureDisplayInfoExtra::kBakeName);
        const bool baked = !bake.empty();
        auto base = buildCharacter(a, npcEquipment, sheathState, std::nullopt, std::nullopt, baked);
        if (!base) {
            return std::unexpected(base.error());
        }
        look = std::move(*base);
        // Humanoid NPCs ship their body (skin + equipment) pre-composited.
        if (baked) {
            look.bakedBody = std::format("Textures\\BakedNpcTextures\\{}", bake);
            look.body.clear();
        }
    } else if (allowWeapons) {
        // orig: CGUnit_C_ApplyCreatureDisplayItems (0x00730100) calls Player_RefreshWeaponSlot(0..2)
        // even without a character component (unit +0xB4C == 0), attaching weapons onto CM2Model (0x0072DBC0).
        const HeldDisplays held = heldDisplays(m_itemDisplay, virtualWeapons);
        look.attachments = equipmentModels(Dressed(), held.items(virtualWeapons, sheathState), std::string_view(), 0);
    }
    look.model = formats::m2Path(modelData->getString(CreatureModelData::kModelName));
    const auto dir = directoryOf(look.model);
    constexpr std::array<std::size_t, 3> kVariations{
        CreatureDisplayInfo::kTextureVariation0,
        CreatureDisplayInfo::kTextureVariation1,
        CreatureDisplayInfo::kTextureVariation2,
    };
    for (std::size_t i = 0; i < 3; ++i) {
        if (const auto name = info->getString(kVariations[i]); !name.empty()) {
            look.monster[i] = std::format("{}{}.blp", dir, name);
        }
    }
    look.scale = info->getFloat(CreatureDisplayInfo::kCreatureModelScale);
    if (!(look.scale > 0.0f)) {
        look.scale = 1.0f;
    }
    look.collision = collisionShape(*modelData, look.scale);
    return look;
}

formats::Image compositeBody(const vfs::FileSystem& fs, std::span<const BodyLayer> layers) {
    auto out = formats::Image::create(kBodyTextureSize, kBodyTextureSize);
    out.fill(0, 0, 0, 255);
    for (const auto& layer : layers) {
        // An item texture is unisex or gendered (orig: 0x004E6FB0 tries the unisex file first), so
        // a missing first choice is normal when there is a fallback.
        const bool useFallback = !layer.fallback.empty() && !fs.exists(layer.texture);
        const auto image = loadImage(fs, useFallback ? layer.fallback : layer.texture);
        if (!image) {
            continue;
        }
        const BodyRect rect = layer.region
                                  ? kBodyRegions[static_cast<std::size_t>(*layer.region)]
                                  : BodyRect{.x = 0, .y = 0, .width = kBodyTextureSize, .height = kBodyTextureSize};
        blit(out, *image, rect);
    }
    return out;
}

std::string bodyCompositeKey(std::span<const BodyLayer> layers) {
    std::string key = "composite:";
    for (const auto& l : layers) {
        key += std::format("{}@{};", l.texture, l.region ? static_cast<int>(*l.region) : -1);
    }
    return key;
}

void prepareLook(const CharacterLook& look, AssetPreparer& prepare, TileAssets& out) {
    prepare.m2(look.model);
    if (!look.bakedBody.empty()) {
        prepare.texture(look.bakedBody);
    } else if (!look.body.empty()) {
        // TextureCache keeps a made texture under "generated:<key>" (TextureCache::acquire).
        if (auto key = bodyCompositeKey(look.body);
            !prepare.skip(out.images, key) && !prepare.loaded("generated:" + key)) {
            out.images.emplace(std::move(key), compositeBody(prepare.fileSystem(), look.body));
        }
    }
    for (const auto* path : {&look.hair, &look.cape, &look.skinExtra}) {
        prepare.texture(*path);
    }
    for (const auto& path : look.monster) {
        prepare.texture(path);
    }
    for (const auto& item : look.attachments) {
        prepare.m2(item.model);
        prepare.texture(item.texture);
    }
}

ModelAppearance realizeLook(const CharacterLook& look, const vfs::FileSystem& fs, TextureCache& textures,
                            gx::Uploader& uploader) {
    ModelAppearance out;
    out.geosets = look.geosets;
    const auto set = [&](TextureType type, TextureRef ref) {
        out.textures[static_cast<std::size_t>(type)] = ref.slot();
        out.held.push_back(std::move(ref));
    };
    if (!look.bakedBody.empty()) {
        set(TextureType::Body, textures.acquire(look.bakedBody, uploader));
    } else if (!look.body.empty()) {
        set(TextureType::Body,
            textures.acquire(bodyCompositeKey(look.body), [&] { return compositeBody(fs, look.body); }, uploader));
    }
    if (!look.hair.empty()) {
        set(TextureType::Hair, textures.acquire(look.hair, uploader));
    }
    if (!look.cape.empty()) {
        set(TextureType::ObjectSkin, textures.acquire(look.cape, uploader));
    }
    if (!look.skinExtra.empty()) {
        set(TextureType::SkinExtra, textures.acquire(look.skinExtra, uploader));
    }
    for (std::size_t i = 0; i < 3; ++i) {
        if (!look.monster[i].empty()) {
            set(static_cast<TextureType>(std::to_underlying(TextureType::Monster1) + i),
                textures.acquire(look.monster[i], uploader));
        }
    }
    return out;
}

} // namespace ow::world
