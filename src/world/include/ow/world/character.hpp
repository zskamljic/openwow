#pragma once

// Character and creature looks: which model, which textures and which geosets, resolved from
// CharSections / CharHairGeosets / CharacterFacialHairStyles / ChrRaces and CreatureDisplayInfo /
// CreatureModelData / CreatureDisplayInfoExtra. Original counterpart: CCharacterComponent.
// docs/re/character.md.

#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"
#include "ow/formats/image.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/appearance.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/equipment.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ow::vfs {
class FileSystem;
}
namespace ow::db {
class Database;
}

namespace ow::world {

class TextureCache;
class AssetPreparer;
struct TileAssets;

// The customisation bytes of a character (PLAYER_BYTES / PLAYER_BYTES_2, CreatureDisplayInfoExtra).
struct CharacterAppearance {
    std::uint8_t race = 1;   // ChrRaces id
    std::uint8_t gender = 0; // 0 male, 1 female
    std::uint8_t skin = 0, face = 0, hairStyle = 0, hairColor = 0, facialHair = 0;

    bool operator==(const CharacterAppearance&) const = default;
};

// Regions of the 512x512 composited body texture (orig: table initialised at 0x9C8F30).
enum class BodyRegion : std::uint8_t {
    ArmUpper,
    ArmLower,
    Hand,
    TorsoUpper,
    TorsoLower,
    LegUpper,
    LegLower,
    Foot,
    FaceUpper,
    FaceLower,
};
struct BodyRect {
    std::uint32_t x, y, width, height;
};
inline constexpr std::uint32_t kBodyTextureSize = 512;
inline constexpr std::array<BodyRect, 10> kBodyRegions{
    {
        {.x = 0, .y = 0, .width = 256, .height = 128},     // ArmUpper
        {.x = 0, .y = 128, .width = 256, .height = 128},   // ArmLower
        {.x = 0, .y = 256, .width = 256, .height = 64},    // Hand
        {.x = 256, .y = 0, .width = 256, .height = 128},   // TorsoUpper
        {.x = 256, .y = 128, .width = 256, .height = 64},  // TorsoLower
        {.x = 256, .y = 192, .width = 256, .height = 128}, // LegUpper
        {.x = 256, .y = 320, .width = 256, .height = 128}, // LegLower
        {.x = 256, .y = 448, .width = 256, .height = 64},  // Foot
        {.x = 0, .y = 320, .width = 256, .height = 64},    // FaceUpper
        {.x = 0, .y = 384, .width = 256, .height = 128},   // FaceLower
    },
};

// One image drawn into the body texture: the whole texture (no region) or one region, scaled to fit.
struct BodyLayer {
    std::string texture;
    std::optional<BodyRegion> region;
    std::string fallback; // used when `texture` doesn't exist (item textures: unisex, then gendered)
};

struct CharacterLook {
    std::string model;                  // .m2 path
    std::vector<BodyLayer> body;        // texture type 1, composited in order
    std::string hair;                   // texture type 6
    std::string cape;                   // texture type 2
    std::vector<ItemModel> attachments; // helm, shoulders, weapons
    std::string skinExtra;              // texture type 8
    std::string bakedBody;              // NPCs: a pre-composited body texture instead of `body`
    std::array<std::string, 3> monster; // texture types 11..13 (creatures)
    std::optional<GeosetSelection> geosets;
    float scale = 1.0f;
    UnitShape collision; // from CreatureModelData, scaled (PlayerController::setShape)
    // A game object: placed as a map entity (orig: 0x00783500 -> CMapEntity_PlaceModel), so a small one loses the
    // zfill prepass (M2Renderer::addUnit, docs/re/m2-scene.md "The depth prepass").
    bool mapEntity = false;
};

class CharacterLibrary {
public:
    // The tables come from (and must not outlive) `db`.
    static std::expected<CharacterLibrary, std::string> load(const db::Database& db);

    // Player-style character. Unknown style/colour values fall back to 0 (as the client does
    // for invalid customisations) and are logged.
    // `equipment` adds worn items: textures, geosets and the cape (equipment.hpp). `sheathState` is
    // the unit's stored state (CGUnit_C +0x2D7, from UNIT_FIELD_BYTES_2 byte 0: 0 sheathed, 1 melee drawn, 2 ranged
    // drawn); `offHandSheathState` the off hand's when it differs (HeldItems::offHandSheathState); `hands` what each
    // hand shows during an animated change (HeldItems::hands). The character screen keeps the default of 1, so its
    // weapons stay in hand.
    std::expected<CharacterLook, std::string> character(const CharacterAppearance& a, const Equipment& equipment,
                                                        std::uint8_t sheathState,
                                                        std::optional<std::uint8_t> offHandSheathState,
                                                        std::optional<HandPose> hands = std::nullopt) const;
    std::expected<CharacterLook, std::string> character(const CharacterAppearance& a,
                                                        const Equipment& equipment = {}) const {
        return character(a, equipment, 1, std::nullopt);
    }
    // Creature by CreatureDisplayInfo id (humanoid NPCs via CreatureDisplayInfoExtra).
    // `virtualWeapons` carries UNIT_VIRTUAL_ITEM_SLOT_ID[0..2] (MainHand, OffHand, Ranged) from Item.dbc;
    // `sheathState` is UNIT_FIELD_BYTES_2 byte 0 (0 sheathed, 1 melee drawn, 2 ranged drawn).
    // CreatureModelData.flags & 0x10 suppresses weapon attachments (0x0072DBC0).
    std::expected<CharacterLook, std::string> creature(std::uint32_t displayId, const Equipment& virtualWeapons,
                                                       std::uint8_t sheathState) const;
    std::expected<CharacterLook, std::string> creature(std::uint32_t displayId) const {
        return creature(displayId, Equipment(), 1);
    }
    // Model of a race/gender: "Character\<ClientFileString>\<Male|Female>\<..>.m2".
    std::expected<std::string, std::string> raceModel(std::uint8_t race, std::uint8_t gender) const;

private:
    struct Section {
        std::array<std::string, 3> textures;
    };
    [[nodiscard]] std::optional<Section> section(const CharacterAppearance& a, std::uint32_t type,
                                                 std::uint32_t variation, std::uint32_t color) const;
    // Hair and facial-hair geoset groups for the appearance (from CharHairGeosets and
    // CharacterFacialHairStyles); bald is the scalp cap (geoset 1).
    void applyHairGeosets(GeosetSelection& geosets, const CharacterAppearance& a) const;
    // character()'s parts: the race's collision shape, the CharSections body textures (an error without a skin),
    // and the worn items' textures, attachments, geosets and cape.
    void raceCollision(const CharacterAppearance& a, CharacterLook& look) const;
    std::expected<void, std::string> bodyTextures(const CharacterAppearance& a, CharacterLook& look) const;
    void dress(const CharacterAppearance& a, const Equipment& equipment, std::uint8_t sheathState,
               std::optional<std::uint8_t> offHandSheathState, std::optional<HandPose> pose, bool baked,
               CharacterLook& look, GeosetSelection& geosets) const;
    std::expected<CharacterLook, std::string> buildCharacter(const CharacterAppearance& a, const Equipment& equipment,
                                                             std::uint8_t sheathState,
                                                             std::optional<std::uint8_t> offHandSheathState,
                                                             std::optional<HandPose> hands, bool baked) const;

    using CharSectionsTable = db::DbcStore<db::schema::CharSections>;
    using HairGeosetsTable = db::DbcStore<db::schema::CharHairGeosets>;
    using FacialHairTable = db::DbcStore<db::schema::CharacterFacialHairStyles>;
    using RacesTable = db::DbcStore<db::schema::ChrRaces>;
    using DisplayInfoTable = db::DbcStore<db::schema::CreatureDisplayInfo>;
    using DisplayExtraTable = db::DbcStore<db::schema::CreatureDisplayInfoExtra>;
    using ModelDataTable = db::DbcStore<db::schema::CreatureModelData>;
    using ItemDisplayTable = db::DbcStore<db::schema::ItemDisplayInfo>;
    using HelmetVisTable = db::DbcStore<db::schema::HelmetGeosetVisData>;
    CharacterLibrary(const CharSectionsTable& sections, const HairGeosetsTable& hairGeosets,
                     const FacialHairTable& facialHair, const RacesTable& races, const DisplayInfoTable& displayInfo,
                     const DisplayExtraTable& displayExtra, const ModelDataTable& modelData,
                     const ItemDisplayTable& itemDisplay, const HelmetVisTable& helmetVis)
        : m_sections(sections), m_hairGeosets(hairGeosets), m_facialHair(facialHair), m_races(races),
          m_displayInfo(displayInfo), m_displayExtra(displayExtra), m_modelData(modelData), m_itemDisplay(itemDisplay),
          m_helmetVis(helmetVis) {}

    // Shared tables owned by db::Database.
    const CharSectionsTable& m_sections;
    const HairGeosetsTable& m_hairGeosets;
    const FacialHairTable& m_facialHair; // iterated: no id column
    const RacesTable& m_races;
    const DisplayInfoTable& m_displayInfo;
    const DisplayExtraTable& m_displayExtra;
    const ModelDataTable& m_modelData;
    const ItemDisplayTable& m_itemDisplay;
    const HelmetVisTable& m_helmetVis;
};

// Composites `layers` (CPU) into a 512x512 RGBA image; layers that fail to load are skipped.
formats::Image compositeBody(const vfs::FileSystem& fs, std::span<const BodyLayer> layers);

// The TextureCache key of the body composited from `layers` (realizeLook).
std::string bodyCompositeKey(std::span<const BodyLayer> layers);
// Prepares on any thread what realizeLook and M2Renderer::addUnit/attachUnit load for `look`: its model and
// attachments, their textures and the composited body (World::requestUnit, T-0398).
void prepareLook(const CharacterLook& look, AssetPreparer& prepare, TileAssets& out);

// Loads/composites the textures of `look` into `textures` and returns the instance appearance.
ModelAppearance realizeLook(const CharacterLook& look, const vfs::FileSystem& fs, TextureCache& textures,
                            gx::Uploader& uploader);

} // namespace ow::world
