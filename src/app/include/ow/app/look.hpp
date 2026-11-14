#pragma once

// What a unit, player or gameobject in the object manager looks like, read from its update fields:
// the inputs its model, textures and geosets are built from. Two equal Looks draw the same thing,
// so the presenter rebuilds a model only when the Look changes (online.hpp, ObjectPresenter).

#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"
#include "ow/world/character.hpp"
#include "ow/world/equipment.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace ow::db {
class Database;
}
namespace ow::object {
class Object;
}

namespace ow::app {

struct Look {
    enum class Kind : std::uint8_t {
        None,      // nothing to draw (no display id yet)
        Character, // a player in its own form: race, customisation and what it wears
        Creature,  // CreatureDisplayInfo id (also players shapeshifted or morphed)
        Model,     // an M2 with its own textures: a gameobject (GameObjectDisplayInfo) or bones
        Wmo,       // a WMO gameobject (transports, moving WMOs)
    };
    Kind kind = Kind::None;
    world::CharacterAppearance character; // Character
    world::Equipment equipment;           // Character
    std::uint32_t displayId = 0;          // Creature, a gameobject's Model
    std::string model;                    // Model

    bool operator==(const Look&) const = default;
};

class LookResolver {
public:
    // Resolves the tables it needs once; `db` must outlive the resolver. Missing tables are logged
    // and leave equipment (Item.dbc) or gameobjects (GameObjectDisplayInfo.dbc) undrawn.
    explicit LookResolver(const db::Database& db);

    [[nodiscard]] Look of(const object::Object& o) const;

    // A player's visible equipment: PLAYER_VISIBLE_ITEM_n_ENTRYID holds item entries; Item.dbc gives
    // their display ids and inventory types (a shield hangs on its own attachment point). Items the
    // client's Item.dbc lacks need an item query (T-0078).
    [[nodiscard]] world::Equipment visibleEquipment(const object::Object& o) const;
    // A corpse's equipment: CORPSE_FIELD_ITEM holds ItemDisplayInfo ids (low 24 bits) and the inventory
    // type (top byte), less the helm and cloak its flags hide and the ranged slot, which the client
    // does not hang on a corpse (CGCorpse_C_BuildModel, 0x00705B20).
    static world::Equipment corpseEquipment(const object::Object& o);

    // The skeleton the client draws for bones of this race and gender (CORPSE_FIELD_BYTES_1 bytes 1, 2);
    // nullopt for a race ChrRaces.dbc does not have.
    [[nodiscard]] std::optional<std::string> bonesModel(std::uint8_t race, std::uint8_t gender) const;

    // The model, textures and geosets to draw for a look (not for Kind::None).
    static std::expected<world::CharacterLook, std::string> resolve(const Look& look,
                                                                    const world::CharacterLibrary& library);

private:
    // of()'s parts by object type.
    [[nodiscard]] Look unitLook(const object::Object& o) const;
    [[nodiscard]] Look gameObjectLook(const object::Object& o) const;
    [[nodiscard]] Look corpseLook(const object::Object& o) const;
    const db::DbcStore<db::schema::Item>* m_items = nullptr;
    const db::DbcStore<db::schema::GameObjectDisplayInfo>* m_gameObjectDisplays = nullptr;
    const db::DbcStore<db::schema::CreatureDisplayInfo>* m_creatureDisplays = nullptr;
    const db::DbcStore<db::schema::CreatureModelData>* m_creatureModels = nullptr;
    const db::DbcStore<db::schema::ChrRaces>* m_races = nullptr;
};

} // namespace ow::app
