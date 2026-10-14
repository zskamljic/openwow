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
        None,       // nothing to draw (no display id yet, a transport, a WMO)
        Character,  // a player in its own form: race, customisation and what it wears
        Creature,   // CreatureDisplayInfo id (also players shapeshifted or morphed)
        GameObject, // an M2 from GameObjectDisplayInfo
    };
    Kind kind = Kind::None;
    world::CharacterAppearance character; // Character
    world::Equipment equipment;           // Character
    std::uint32_t displayId = 0;          // Creature, GameObject
    std::string model;                    // GameObject

    bool operator==(const Look&) const = default;
};

class LookResolver {
public:
    // Resolves the tables it needs once; `db` must outlive the resolver. Missing tables are logged
    // and leave equipment (Item.dbc) or gameobjects (GameObjectDisplayInfo.dbc) undrawn.
    explicit LookResolver(const db::Database& db);

    Look of(const object::Object& o) const;

    // A player's visible equipment: PLAYER_VISIBLE_ITEM_n_ENTRYID holds item entries; Item.dbc gives
    // their display ids and inventory types (a shield hangs on its own attachment point). Items the
    // client's Item.dbc lacks need an item query (T-0078).
    world::Equipment visibleEquipment(const object::Object& o) const;

    // The model, textures and geosets to draw for a look (not for Kind::None).
    static std::expected<world::CharacterLook, std::string> resolve(const Look& look,
                                                                    const world::CharacterLibrary& library);

private:
    const db::DbcStore<db::schema::Item>* m_items = nullptr;
    const db::DbcStore<db::schema::GameObjectDisplayInfo>* m_gameObjectDisplays = nullptr;
};

} // namespace ow::app
