#include "ow/world/equipment.hpp"

#include "ow/world/character.hpp"

#include <algorithm>
#include <format>
#include <optional>

namespace ow::world {

namespace {

// orig: the table at 0x009F6A00 - the layer each component slot's texture takes in each body region
// (ArmUpper .. Foot; the two face regions are never used by items), -1 = none. Higher layers are
// composited later (FUN_004ED6D0). Head and shoulders have no textures; the cape is its own texture.
constexpr std::array<std::array<int, 8>, 10> kLayers{
    {
        {-1, -1, -1, -1, -1, -1, -1, -1}, // head
        {-1, -1, -1, -1, -1, -1, -1, -1}, // shoulder
        {0, 0, -1, 0, 0, -1, -1, -1},     // shirt
        {1, 1, -1, 1, 1, 1, 1, -1},       // chest
        {-1, -1, -1, -1, 5, 2, -1, -1},   // belt
        {-1, -1, -1, -1, -1, 0, 0, -1},   // legs
        {-1, -1, -1, -1, -1, -1, 2, 0},   // feet
        {-1, 2, -1, -1, -1, -1, -1, -1},  // wrist
        {-1, 3, 0, -1, -1, -1, -1, -1},   // hands
        {-1, -1, -1, 4, 4, -1, -1, -1},   // tabard
    },
};
static_assert(kLayers.size() == kComponentSlots - 1, "one row per component slot but the cape");

// Item textures cover the eight body regions ArmUpper .. Foot.
constexpr std::size_t kItemRegions = 8;

// Region directory names (0x00AC4680) and gender letters (0x00AC46A0: M, F; unisex U first).
constexpr std::array<const char*, kItemRegions> kRegionDirs{
    "ArmUpperTexture",   "ArmLowerTexture", "HandTexture",     "TorsoUpperTexture",
    "TorsoLowerTexture", "LegUpperTexture", "LegLowerTexture", "FootTexture",
};

std::uint16_t value(std::uint32_t group) { return static_cast<std::uint16_t>(1 + group); }

void applyLowerBodyGeosets(GeosetSelection& g, const Dressed& d) {
    using enum GeosetGroup;
    const auto group = [&](ComponentSlot s, std::size_t i) -> std::uint32_t {
        const ItemDisplay* item = d[s];
        return item ? item->geosetGroups[i] : 0;
    };
    // A robe (chest, else legs) replaces boots, kneepads and trousers. A robe from the legs also keeps
    // component flag 0x40's extra geoset (1202) away in the client; that flag is never set (equipment.hpp).
    // A chest with kItemDisplayHidesLegs (component flag 0x20) leaves out the legs' robe, kneepads and trousers.
    const ItemDisplay* chest = d[ComponentSlot::Chest];
    const bool legsHidden = chest != nullptr && (chest->flags & kItemDisplayHidesLegs) != 0;
    const auto legs = [&](std::size_t i) { return legsHidden ? 0u : group(ComponentSlot::Legs, i); };
    bool chestRobe = false;
    bool tabard = false;
    const auto robe = [&](std::uint32_t v) {
        g[Boots] = g[Kneepads] = g[Pants] = 0;
        g[Robe] = value(v);
    };
    if (group(ComponentSlot::Chest, 2) != 0) {
        robe(group(ComponentSlot::Chest, 2));
        chestRobe = true;
    } else if (legs(2) != 0) {
        robe(legs(2));
    } else {
        if (group(ComponentSlot::Feet, 0) != 0) { // boots, and the plain kneepads
            g[Boots] = value(group(ComponentSlot::Feet, 0));
            g[Kneepads] = 1;
        } else {
            g[Kneepads] = value(legs(1)); // kneepads from the legs (1 = plain)
        }
        if (group(ComponentSlot::Tabard, 0) != 0) {
            g[Tabard] = value(group(ComponentSlot::Tabard, 0));
            tabard = true;
        }
    }
    if (!chestRobe) {
        if (!tabard && group(ComponentSlot::Shirt, 1) != 0) {
            g[Undershirt] = value(group(ComponentSlot::Shirt, 1));
        }
        if (const auto pants = legs(0); pants != 0 && (pants >= 3 || !tabard)) {
            if (pants >= 3) {
                g[Robe] = 0;
            }
            g[Pants] = value(pants);
        }
    }
}

// orig: FUN_004EFFA0 - where the layer table is overridden.
int layerFor(const Dressed& d, ComponentSlot s, BodyRegion region) {
    int layer = kLayers[std::to_underlying(s)][std::to_underlying(region)];
    const ItemDisplay* item = d[s];
    if (region == BodyRegion::ArmLower && item->geosetGroups[0] != 0) { // sleeves/gloves with a geoset on top
        if (s == ComponentSlot::Chest) {
            layer = 5;
        } else if (s == ComponentSlot::Hands) {
            layer = 6;
        }
    } else if (region == BodyRegion::LegLower) { // robes and boots with a geoset
        const ItemDisplay* chest = d[ComponentSlot::Chest];
        if (s == ComponentSlot::Chest && item->geosetGroups[2] != 0) {
            layer = 4;
        } else if (s == ComponentSlot::Legs && item->geosetGroups[2] != 0) {
            layer = ((chest != nullptr) && chest->geosetGroups[2] != 0) ? 3 : 4;
        } else if (s == ComponentSlot::Feet && item->geosetGroups[0] != 0) {
            layer = 3;
        }
    }
    return layer;
}

} // namespace

std::optional<ComponentSlot> componentSlot(EquipmentSlot slot) {
    switch (slot) {
    case EquipmentSlot::Head: return ComponentSlot::Head;
    case EquipmentSlot::Shoulders: return ComponentSlot::Shoulder;
    case EquipmentSlot::Shirt: return ComponentSlot::Shirt;
    case EquipmentSlot::Chest: return ComponentSlot::Chest;
    case EquipmentSlot::Waist: return ComponentSlot::Belt;
    case EquipmentSlot::Legs: return ComponentSlot::Legs;
    case EquipmentSlot::Feet: return ComponentSlot::Feet;
    case EquipmentSlot::Wrists: return ComponentSlot::Wrist;
    case EquipmentSlot::Hands: return ComponentSlot::Hands;
    case EquipmentSlot::Back: return ComponentSlot::Cape;
    case EquipmentSlot::Tabard: return ComponentSlot::Tabard;
    default: return std::nullopt;
    }
}

void applyEquipmentGeosets(GeosetSelection& g, const Dressed& d) {
    using enum GeosetGroup;
    const auto group = [&](ComponentSlot s, std::size_t i) -> std::uint32_t {
        const ItemDisplay* item = d[s];
        return item ? item->geosetGroups[i] : 0;
    };
    // Gloves, else the chest's sleeves.
    if (group(ComponentSlot::Hands, 0) != 0) {
        g[Gloves] = value(group(ComponentSlot::Hands, 0));
    } else if (group(ComponentSlot::Chest, 0) != 0) {
        g[Sleeves] = value(group(ComponentSlot::Chest, 0));
    }
    // The shirt's sleeves only when no other item textures the lower arm (orig: region 1, layers 1..6;
    // when baked, 0x004F2640 skips g_itemRegionHandlers so region 1's layer mask stays 0 in 0x004ED900).
    const bool armCovered =
        !d.baked &&
        std::ranges::any_of(
            std::array{ComponentSlot::Chest, ComponentSlot::Wrist, ComponentSlot::Hands},
            [&](ComponentSlot s) { return d[s] && !d[s]->textures[std::to_underlying(BodyRegion::ArmLower)].empty(); });
    if (!armCovered && group(ComponentSlot::Shirt, 0) != 0) {
        g[Sleeves] = value(group(ComponentSlot::Shirt, 0));
    }

    applyLowerBodyGeosets(g, d);
    if (group(ComponentSlot::Cape, 0) != 0) {
        g[Cape] = value(group(ComponentSlot::Cape, 0));
    }
    if (group(ComponentSlot::Belt, 0) != 0) {
        g[Belt] = value(group(ComponentSlot::Belt, 0));
    }
}

void applyHelmGeosets(GeosetSelection& g, const std::array<std::uint32_t, 7>& masks, std::uint8_t race) {
    const auto hides = [&](std::size_t i) { return race < 32 && (masks[i] & (1u << race)) != 0; };
    if (hides(0)) {
        g.hair = 1; // the bald scalp cap
    }
    using enum GeosetGroup;
    constexpr std::array kGroups{FacialHair1, FacialHair2, FacialHair3, Ears, FacialExtra1, FacialExtra2};
    for (std::size_t i = 0; i < kGroups.size(); ++i) {
        if (hides(i + 1)) {
            g[kGroups[i]] = 1;
        }
    }
}

std::vector<BodyLayer> equipmentBodyLayers(const Dressed& d, std::uint8_t gender) {
    struct Entry {
        int layer;
        std::size_t region;
        std::string unisex, gendered;
    };
    std::vector<Entry> entries;
    for (std::size_t s = 0; s < kLayers.size(); ++s) {
        const auto slot = static_cast<ComponentSlot>(s);
        if (d[slot] == nullptr) {
            continue;
        }
        for (std::size_t region = 0; region < kItemRegions; ++region) {
            const auto& name = d[slot]->textures[region];
            const int layer = layerFor(d, slot, static_cast<BodyRegion>(region));
            // orig: FUN_004EFFA0 drops the Foot texture under component flag 0x10.
            const bool bare = d.bareFeet && static_cast<BodyRegion>(region) == BodyRegion::Foot;
            if (name.empty() || layer < 0 || bare) {
                continue;
            }
            const auto path = [&](char suffix) {
                return std::format(R"(Item\TextureComponents\{}\{}_{}.blp)", kRegionDirs[region], name, suffix);
            };
            entries.push_back(
                {.layer = layer, .region = region, .unisex = path('U'), .gendered = path(gender == 0 ? 'M' : 'F')});
        }
    }
    // Per region the layers are drawn from low to high; regions don't overlap, so one stable sort
    // by layer gives the client's result.
    std::ranges::stable_sort(entries, {}, &Entry::layer);
    std::vector<BodyLayer> layers;
    layers.reserve(entries.size());
    for (auto& e : entries) {
        layers.push_back({
            .texture = std::move(e.unisex),
            .region = static_cast<BodyRegion>(e.region),
            .fallback = std::move(e.gendered),
        });
    }
    return layers;
}

std::string capeTexture(const Dressed& d) {
    // orig: FUN_004F21E0 - "Item\ObjectComponents\Cape\" + the record's model texture.
    const ItemDisplay* cape = d[ComponentSlot::Cape];
    if ((cape == nullptr) || cape->modelTextures[0].empty()) {
        return {};
    }
    return R"(Item\ObjectComponents\Cape\)" + cape->modelTextures[0] + ".blp";
}

namespace {

// orig: FUN_004EACD0's sheathe type switch (FUN_004EB070 0x004EB070 repeats it): the main-hand branch (slot 15, or a
// slot-17 thrown/gun) and the off-hand branch (16, 17) differ for types 1..3; any other type is -1.
std::optional<AttachmentPoint> sheathedPoint(bool mainHandBranch, std::uint8_t sheatheType) {
    switch (sheatheType) {
    case 1: return mainHandBranch ? AttachmentPoint::SheathMainHand : AttachmentPoint::SheathOffHand;
    case 2: return mainHandBranch ? AttachmentPoint::LargeWeaponLeft : AttachmentPoint::LargeWeaponRight;
    case 3: return mainHandBranch ? AttachmentPoint::HipWeaponLeft : AttachmentPoint::HipWeaponRight;
    case 4: return AttachmentPoint::SheathShield;
    default: return std::nullopt;
    }
}

// orig: FUN_004EACD0: in hand point 1 (main-hand branch), 2 (off-hand branch) or 0 (a shield), else the sheathed point.
std::optional<AttachmentPoint> weaponPoint(bool sheathed, bool mainHandBranch, std::uint8_t sheatheType, bool shield) {
    if (sheathed) {
        return sheathedPoint(mainHandBranch, sheatheType);
    }
    if (shield) {
        return AttachmentPoint::Shield;
    }
    return mainHandBranch ? AttachmentPoint::HandRight : AttachmentPoint::HandLeft;
}

template <typename Add>
void addWeapon(const Add& add, const ItemDisplay& item, bool sheathed, bool mainHandBranch, std::uint8_t sheatheType,
               bool shield) {
    // No point: FUN_008273D0(-1) fails and nothing is attached.
    if (const auto point = weaponPoint(sheathed, mainHandBranch, sheatheType, shield)) {
        add(*point, shield ? "Shield" : "Weapon", item.models[0], item.modelTextures[0]);
    }
}

bool isTwoHandedWeapon(const HeldItems& held) {
    if (held.mainHandClass != 2) {
        return false;
    }
    // orig: Player_RefreshWeaponSlot 0x0072DBC0 checks these subclass bytes (including 12).
    switch (held.mainHandSubclass) {
    case 1:  // 2H axe
    case 5:  // 2H mace
    case 6:  // polearm
    case 8:  // 2H sword
    case 10: // staff
    case 12: // exotic 2H
    case 17: // spear
    case 20: // fishing pole
        return true;
    default: return false;
    }
}

bool hidesMainHand(const HeldItems& held) {
    constexpr std::uint32_t kDisarmed = 0x00200000;
    return (held.unitFlags & kDisarmed) != 0 && held.mainHandClass == 2;
}

bool hidesOffHand(const HeldItems& held) {
    constexpr std::uint32_t kDisarmed = 0x00200000;
    constexpr std::uint32_t kDisarmOffhand = 0x00000080;
    // orig: Unit_IsDisarmed(0) is false when the main slot is not a weapon; in that branch the
    // off-hand weapon is also suppressed while UNIT_FLAG_DISARMED is set.
    const bool disarmedOffHand = (held.unitFlags & kDisarmed) != 0 && held.mainHandClass != 2 && held.offHandClass == 2;
    return (held.unitFlags2 & kDisarmOffhand) != 0 || disarmedOffHand || (!held.player && isTwoHandedWeapon(held));
}

// What the hands show without an animated change (held.hands): the stored state's pose.
HandPose storedHands(const HeldItems& held) {
    return {
        .mainDrawn = held.sheathState != 0 && held.sheathState != 2,
        .offDrawn = held.sheathState != 2 && held.offHandSheathState.value_or(held.sheathState) != 0,
        .ranged = held.sheathState == 2 ? HandPose::Ranged::Drawn : HandPose::Ranged::Hidden,
    };
}

} // namespace

std::vector<ItemModel> equipmentModels(const Dressed& d, const HeldItems& held, std::string_view racePrefix,
                                       std::uint8_t gender) {
    std::vector<ItemModel> out;
    const auto add = [&](AttachmentPoint attachment, std::string_view dir, const std::string& model,
                         const std::string& texture) {
        if (model.empty()) {
            return;
        }
        out.push_back({
            .attachment = attachment,
            .model = std::format(R"(Item\ObjectComponents\{}\{})", dir, model),
            .texture =
                texture.empty() ? std::string() : std::format(R"(Item\ObjectComponents\{}\{}.blp)", dir, texture),
        });
    };
    if (const ItemDisplay* head = d[ComponentSlot::Head]; (head != nullptr) && !head->models[0].empty()) {
        // "<name without extension>_<race prefix><M|F>.mdx" (FUN_004E7800)
        std::string_view name = head->models[0];
        if (const auto dot = name.rfind('.'); dot != std::string_view::npos) {
            name = name.substr(0, dot);
        }
        add(AttachmentPoint::Helm, "Head", std::format("{}_{}{}.mdx", name, racePrefix, gender == 0 ? 'M' : 'F'),
            head->modelTextures[0]);
    }
    if (const ItemDisplay* shoulder = d[ComponentSlot::Shoulder]) {
        add(AttachmentPoint::ShoulderLeft, "Shoulder", shoulder->models[0], shoulder->modelTextures[0]);
        add(AttachmentPoint::ShoulderRight, "Shoulder", shoulder->models[1], shoulder->modelTextures[1]);
    }
    // orig: Player_RefreshWeaponSlot 0x0072DBC0. For slots 0/1 "sheathed" is state == 0, or true at state 2 (the
    // ranged weapon drawn); below state 2 the off hand reads its own state (0x00721ED0 -> 0x00715D00,
    // HeldItems::offHandSheathState). Not modelled: the ranged weapon left on its sheath point after a 2 -> 1 change
    // (0x00731F40), which a fresh refresh at state 1 removes (T-0550).
    const HandPose hands = held.hands.value_or(storedHands(held));
    const bool meleeSheathed = !hands.mainDrawn;
    const bool offHandSheathed = !hands.offDrawn;
    if (held.mainHand != nullptr && !hidesMainHand(held)) {
        addWeapon(add, *held.mainHand, meleeSheathed, true, held.mainHandSheatheType, false);
    }
    if (held.quiver != nullptr) {
        add(AttachmentPoint::Quiver, "Quiver", held.quiver->models[0], held.quiver->modelTextures[0]);
    }
    if (held.offHand != nullptr && !hidesOffHand(held)) {
        addWeapon(add, *held.offHand, offHandSheathed, false, held.offHandSheatheType, held.offHandIsShield);
    }
    // orig: 0x0072DBC0(2) only clears hand point 2 (FUN_004EB070) unless the state is 2; then
    // Player_RefreshRangedWeapon 0x0072B7F0 draws it, never sheathed and never a shield, in the hand of its branch.
    const auto ranged = hands.ranged;
    if (held.ranged != nullptr && ranged == HandPose::Ranged::Drawn) {
        add(held.rangedInMainHandBranch ? AttachmentPoint::HandRight : AttachmentPoint::HandLeft, "Weapon",
            held.ranged->models[0], held.ranged->modelTextures[0]);
    } else if (held.ranged != nullptr && ranged == HandPose::Ranged::Sheathed) {
        // orig: 0x0072B7F0 -> 0x004EACD0(slot 0x11, its sheathe type, sheathed 1, no shield, its branch)
        addWeapon(add, *held.ranged, true, held.rangedInMainHandBranch, held.rangedSheatheType, false);
    }
    return out;
}

bool isUnarmedCombatBehavior(std::uint32_t behavior) {
    // orig: 0x0071D450. AnimationData.dbc: 16 AttackUnarmed, 20 ParryUnarmed, 25 ReadyUnarmed, 117 AttackUnarmedOff,
    // 118 SpecialUnarmed.
    switch (behavior) {
    case 16:
    case 20:
    case 25:
    case 117:
    case 118: return true;
    default: return false;
    }
}

bool isCombatBehavior(std::uint32_t behavior) {
    switch (behavior) { // orig: 0x0071D590
    case 10:
    case 16:
    case 17:
    case 18:
    case 19:
    case 20:
    case 21:
    case 22:
    case 23:
    case 24:
    case 30:
    case 36:
    case 57:
    case 58:
    case 59:
    case 85:
    case 86:
    case 87:
    case 88:
    case 95:
    case 117:
    case 118:
    case 170:
    case 171:
    case 172:
    case 173:
    case 174:
    case 175:
    case 176:
    case 177:
    case 178:
    case 179:
    case 212: return true;
    default: return false;
    }
}

bool sheathAnimOverride(std::uint32_t behavior, bool hasMainHand) {
    // orig: 0x00721ED0
    return isUnarmedCombatBehavior(behavior) || (isCombatBehavior(behavior) && !hasMainHand);
}

std::uint8_t adjustSheathForAnimation(std::uint8_t state, const Equipment& equipment) {
    // orig: 0x00715D00. A slot with an item record has an inventory type (Equipment::itemClasses: 0 is none).
    constexpr std::uint8_t kItemClassWeapon = 2;
    constexpr std::uint8_t kInventoryTypeHoldable = 23;
    const bool mainHand = equipment.inventoryType(EquipmentSlot::MainHand) != 0;
    const bool offHand = equipment.inventoryType(EquipmentSlot::OffHand) != 0;
    const bool mainWeapon = mainHand && equipment.itemClass(EquipmentSlot::MainHand) == kItemClassWeapon;
    const bool offWeapon = offHand && equipment.itemClass(EquipmentSlot::OffHand) == kItemClassWeapon;
    const auto offType = equipment.inventoryType(EquipmentSlot::OffHand);
    if (state == 1 && !mainHand && (!offHand || offType == kInventoryTypeHoldable)) {
        return 0;
    }
    if (state == 0 && ((offHand && offType == kInventoryTypeShield) || mainWeapon || offWeapon)) {
        return 1;
    }
    return state;
}

bool isRangedBehavior(std::uint32_t behavior) {
    switch (behavior) { // orig: 0x0071D2E0
    case 46:
    case 49:
    case 105:
    case 106:
    case 107:
    case 108:
    case 109:
    case 110:
    case 111:
    case 112: return true;
    default: return false;
    }
}

std::optional<std::uint8_t> animationSheathState(const AnimationSheath& a) {
    // orig: FUN_00738180
    constexpr std::uint32_t kSheatheAlways = 0x4;
    constexpr std::uint32_t kSheathe = 0x10;
    constexpr std::uint32_t kDraw = 0x20;
    constexpr std::uint32_t kDoNotSheath = 0x40000; // SPELL_ATTR0_DO_NOT_SHEATH
    const auto flags = a.weaponFlags;
    if (flags && (*flags & kSheatheAlways) != 0 && !a.keepWeapons) {
        return 0;
    }
    if (a.stored == 2) {
        // Another unit's SetSheathState(2) here changes nothing (it is 2 already).
        if (a.animation == 0x69 || a.animation == 0x6A || a.animation == 0x70 || isRangedBehavior(a.behavior) ||
            !flags) {
            return std::nullopt;
        }
        if ((*flags & kSheathe) != 0) {
            return 0; // not tested against keepWeapons on this path
        }
        if ((*flags & kDraw) != 0) {
            return 1;
        }
        return std::nullopt;
    }
    if (a.casting) {
        if (a.castAttributes && (*a.castAttributes & kDoNotSheath) == 0) {
            return 0;
        }
        return std::nullopt;
    }
    if (a.meleeTarget && isCombatBehavior(a.behavior)) {
        return 1;
    }
    if (flags) {
        if ((*flags & kSheathe) != 0 && !a.keepWeapons) {
            return 0;
        }
        if ((*flags & kDraw) != 0) {
            return 1;
        }
    }
    if (a.meleeTarget) {
        return 1;
    }
    if (!a.activePlayer && a.stored != a.field) {
        return a.field;
    }
    return std::nullopt;
}

std::optional<bool> animationAuraStateKits(const AnimationSheath& a) {
    // orig: FUN_00738180, the same paths as animationSheathState
    const auto flags = a.weaponFlags;
    if (flags && (*flags & 0x4) != 0 && !a.keepWeapons) {
        return false;
    }
    if (a.stored == 2) {
        return std::nullopt;
    }
    if (a.casting || (a.meleeTarget && isCombatBehavior(a.behavior))) {
        return false;
    }
    if (flags && (((*flags & 0x10) != 0 && !a.keepWeapons) || (*flags & 0x20) != 0)) {
        return std::nullopt;
    }
    if (a.meleeTarget || (!a.activePlayer && a.stored != a.field)) {
        return std::nullopt;
    }
    return true;
}

} // namespace ow::world
