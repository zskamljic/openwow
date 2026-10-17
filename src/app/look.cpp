#include "ow/app/look.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"

namespace ow::app {

namespace {

namespace uf = net::uf;

// GAMEOBJECT_BYTES_1 byte 1: the gameobject type.
constexpr std::uint8_t kGoTypeMoTransport = 15;

template <typename Schema> const db::DbcStore<Schema>* tableOrNull(const db::Database& db) {
    const auto table = db.table<Schema>();
    if (!table) {
        log::error("look: {}", table.error());
        return nullptr;
    }
    return &table->get();
}

} // namespace

LookResolver::LookResolver(const db::Database& db)
    : m_items(tableOrNull<db::schema::Item>(db)),
      m_gameObjectDisplays(tableOrNull<db::schema::GameObjectDisplayInfo>(db)) {}

world::Equipment LookResolver::visibleEquipment(const object::Object& o) const {
    world::Equipment equipment;
    if (!m_items) return equipment;
    constexpr std::uint16_t kStride = uf::PLAYER_VISIBLE_ITEM_2_ENTRYID - uf::PLAYER_VISIBLE_ITEM_1_ENTRYID;
    for (std::size_t slot = 0; slot < equipment.displayIds.size(); ++slot) {
        const auto entry = o.u32(static_cast<std::uint16_t>(uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + slot * kStride));
        if (entry == 0) continue;
        if (const auto row = m_items->find(entry)) {
            equipment.displayIds[slot] = row->getUInt32(db::schema::Item::kDisplayInfoId);
            equipment.inventoryTypes[slot] =
                static_cast<std::uint8_t>(row->getUInt32(db::schema::Item::kInventoryType));
        }
    }
    return equipment;
}

Look LookResolver::of(const object::Object& o) const {
    Look look;
    switch (o.type()) {
    case net::ObjectTypeId::Player:
    case net::ObjectTypeId::Unit: {
        const auto display = o.u32(uf::UNIT_FIELD_DISPLAYID);
        if (display == 0) return look;
        if (o.type() == net::ObjectTypeId::Player && display == o.u32(uf::UNIT_FIELD_NATIVEDISPLAYID)) {
            look.kind = Look::Kind::Character;
            look.character = {o.byte(uf::UNIT_FIELD_BYTES_0, 0), o.byte(uf::UNIT_FIELD_BYTES_0, 2),
                              o.byte(uf::PLAYER_BYTES, 0),       o.byte(uf::PLAYER_BYTES, 1),
                              o.byte(uf::PLAYER_BYTES, 2),       o.byte(uf::PLAYER_BYTES, 3),
                              o.byte(uf::PLAYER_BYTES_2, 0)};
            look.equipment = visibleEquipment(o);
        } else {
            look.kind = Look::Kind::Creature;
            look.displayId = display;
        }
        return look;
    }
    case net::ObjectTypeId::GameObject: {
        if (!m_gameObjectDisplays) return look;
        if (o.byte(uf::GAMEOBJECT_BYTES_1, 1) == kGoTypeMoTransport) return look; // moving WMOs: T-0061
        const auto display = o.u32(uf::GAMEOBJECT_DISPLAYID);
        const auto row = m_gameObjectDisplays->find(display);
        if (!row) return look;
        std::string model(row->getString(db::schema::GameObjectDisplayInfo::kModel));
        if (model.empty() || core::iendsWith(model, ".wmo")) return look; // WMO gameobjects: only transports seen
        look.kind = Look::Kind::GameObject;
        look.displayId = display;
        look.model = std::move(model);
        return look;
    }
    case net::ObjectTypeId::Corpse: {
        // A corpse is a creature model lying where its owner fell: CORPSE_FIELD_DISPLAY_ID is the
        // owner's CreatureDisplayInfo, which for a player is their native display (so the character
        // model itself, drawn in the death pose).
        const auto display = o.u32(uf::CORPSE_FIELD_DISPLAY_ID);
        if (display == 0) return look;
        look.kind = Look::Kind::Creature;
        look.displayId = display;
        return look;
    }
    default: return look;
    }
}

std::expected<world::CharacterLook, std::string> LookResolver::resolve(const Look& look,
                                                                       const world::CharacterLibrary& library) {
    switch (look.kind) {
    case Look::Kind::Character: return library.character(look.character, look.equipment);
    case Look::Kind::Creature: return library.creature(look.displayId);
    case Look::Kind::GameObject: { // its textures come with the model
        world::CharacterLook model;
        model.model = look.model;
        return model;
    }
    case Look::Kind::None: break;
    }
    return std::unexpected("nothing to draw");
}

} // namespace ow::app
