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

// CORPSE_FIELD_FLAGS, as CGCorpse_C_BuildModel (0x00705B20) tests them.
constexpr std::uint32_t kCorpseBones = 0x01, kCorpseHideHelm = 0x08, kCorpseHideCloak = 0x10;
// CreatureModelData flag 4: a character model, dressed from race/skin/face/hair instead of the
// display's own textures.
constexpr std::uint32_t kModelCharacter = 0x04;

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
      m_gameObjectDisplays(tableOrNull<db::schema::GameObjectDisplayInfo>(db)),
      m_creatureDisplays(tableOrNull<db::schema::CreatureDisplayInfo>(db)),
      m_creatureModels(tableOrNull<db::schema::CreatureModelData>(db)) {}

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

world::Equipment LookResolver::corpseEquipment(const object::Object& o) {
    using world::EquipmentSlot;
    world::Equipment equipment;
    const auto flags = o.u32(uf::CORPSE_FIELD_FLAGS);
    for (std::size_t slot = 0; slot < equipment.displayIds.size(); ++slot) {
        const auto s = static_cast<EquipmentSlot>(slot);
        if (s == EquipmentSlot::Ranged) continue;
        if (s == EquipmentSlot::Head && (flags & kCorpseHideHelm) != 0) continue;
        if (s == EquipmentSlot::Back && (flags & kCorpseHideCloak) != 0) continue;
        const auto item = o.u32(static_cast<std::uint16_t>(uf::CORPSE_FIELD_ITEM + slot));
        equipment.displayIds[slot] = item & 0xFFFFFF;
        equipment.inventoryTypes[slot] = static_cast<std::uint8_t>(item >> 24);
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
        // orig: CGCorpse_C_BuildModel @ 0x00705B20 (Corpse_C.cpp). A corpse is its owner's model lying where they fell:
        // CORPSE_FIELD_DISPLAY_ID is the owner's native display. When that display's model is a
        // character model (CreatureModelData flag 4), the client dresses it as the character was:
        // race, gender and skin from CORPSE_FIELD_BYTES_1 bytes 1..3, face, hair style, hair colour and
        // facial hair from CORPSE_FIELD_BYTES_2, and the gear in CORPSE_FIELD_ITEM. A display of any
        // other model is drawn as a creature. Bones (flag 1) skip both; their model is T-0163.
        if ((o.u32(uf::CORPSE_FIELD_FLAGS) & kCorpseBones) != 0) return look;
        const auto display = o.u32(uf::CORPSE_FIELD_DISPLAY_ID);
        if (display == 0) return look;
        const auto info = m_creatureDisplays ? m_creatureDisplays->find(display) : std::nullopt;
        const auto model = info && m_creatureModels
                               ? m_creatureModels->find(info->getUInt32(db::schema::CreatureDisplayInfo::kModelId))
                               : std::nullopt;
        if (model && (model->getUInt32(db::schema::CreatureModelData::kFlags) & kModelCharacter) != 0) {
            look.kind = Look::Kind::Character;
            look.character = {o.byte(uf::CORPSE_FIELD_BYTES_1, 1), o.byte(uf::CORPSE_FIELD_BYTES_1, 2),
                              o.byte(uf::CORPSE_FIELD_BYTES_1, 3), o.byte(uf::CORPSE_FIELD_BYTES_2, 0),
                              o.byte(uf::CORPSE_FIELD_BYTES_2, 1), o.byte(uf::CORPSE_FIELD_BYTES_2, 2),
                              o.byte(uf::CORPSE_FIELD_BYTES_2, 3)};
            look.equipment = corpseEquipment(o);
            return look;
        }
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
