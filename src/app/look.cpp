#include "ow/app/look.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/net/query.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"

#include <format>

namespace ow::app {

namespace {

namespace uf = net::uf;

// CORPSE_FIELD_FLAGS, as CGCorpse_C_BuildModel (0x00705B20) tests them.
constexpr std::uint32_t kCorpseBones = 0x01, kCorpseHideHelm = 0x08, kCorpseHideCloak = 0x10;
// CreatureModelData flag 4: a character model, dressed from race/skin/face/hair instead of the
// display's own textures.
constexpr std::uint32_t kModelCharacter = 0x04;
// PLAYER_VISIBLE_ITEM_n_ENTRYID of equipment slot `slot`.
std::uint16_t visibleItemField(std::size_t slot) {
    constexpr std::size_t kStride = uf::PLAYER_VISIBLE_ITEM_2_ENTRYID - uf::PLAYER_VISIBLE_ITEM_1_ENTRYID;
    return static_cast<std::uint16_t>(uf::PLAYER_VISIBLE_ITEM_1_ENTRYID + (slot * kStride));
}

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
      m_creatureModels(tableOrNull<db::schema::CreatureModelData>(db)), m_races(tableOrNull<db::schema::ChrRaces>(db)) {
}

world::Equipment LookResolver::equipmentForItems(std::span<const std::uint32_t> entries, ItemLookup* items) const {
    world::Equipment equipment;
    for (std::size_t slot = 0; slot < equipment.displayIds.size() && slot < entries.size(); ++slot) {
        const auto entry = entries[slot];
        if (entry == 0) {
            continue;
        }
        if (const net::ItemStats* stats = (items != nullptr) ? (*items)(entry) : nullptr) {
            equipment.displayIds[slot] = stats->displayId;
            equipment.inventoryTypes[slot] = static_cast<std::uint8_t>(stats->inventoryType);
            equipment.itemClasses[slot] = static_cast<std::uint8_t>(stats->itemClass);
            equipment.itemSubclasses[slot] = static_cast<std::uint8_t>(stats->subClass);
            equipment.sheatheTypes[slot] = static_cast<std::uint8_t>(stats->sheath);
        } else if (const auto row = (m_items != nullptr) ? m_items->find(entry) : std::nullopt) {
            equipment.displayIds[slot] = row->getUInt32(db::schema::Item::kDisplayInfoId);
            equipment.inventoryTypes[slot] =
                static_cast<std::uint8_t>(row->getUInt32(db::schema::Item::kInventoryType));
            equipment.itemClasses[slot] = static_cast<std::uint8_t>(row->getUInt32(db::schema::Item::kClass));
            equipment.itemSubclasses[slot] = static_cast<std::uint8_t>(row->getUInt32(db::schema::Item::kSubclass));
            equipment.sheatheTypes[slot] = static_cast<std::uint8_t>(row->getUInt32(db::schema::Item::kSheatheType));
        }
    }
    return equipment;
}

world::Equipment LookResolver::visibleEquipment(const object::Object& o, ItemLookup* items) const {
    std::array<std::uint32_t, world::kEquipmentSlots> entries{};
    for (std::size_t slot = 0; slot < entries.size(); ++slot) {
        entries[slot] = o.u32(visibleItemField(slot));
    }
    return equipmentForItems(entries, items);
}

world::Equipment LookResolver::virtualEquipment(const object::Object& o) const {
    using world::EquipmentSlot;
    std::array<std::uint32_t, world::kEquipmentSlots> entries{};
    constexpr std::array kSlots{EquipmentSlot::MainHand, EquipmentSlot::OffHand, EquipmentSlot::Ranged};
    for (std::size_t i = 0; i < kSlots.size(); ++i) {
        entries[std::to_underlying(kSlots[i])] = o.u32(static_cast<std::uint16_t>(uf::UNIT_VIRTUAL_ITEM_SLOT_ID + i));
    }
    // orig: CGUnit_C_Ctor (0x0073F660) and 0x00725010 read Item.dbc only, never the item cache.
    world::Equipment eq = equipmentForItems(entries, nullptr);
    // The disarm and two-hander checks of 0x0072DBC0 run in equipmentModels from these flags.
    eq.unitFlags = o.u32(uf::UNIT_FIELD_FLAGS);
    eq.unitFlags2 = o.u32(uf::UNIT_FIELD_FLAGS_2);
    // orig: the creature's record getter 0x0071F440 (CGUnit_C vtable +0x12C) returns no ranged record while
    // UNIT_FIELD_FLAGS_2 0x400 is set, so 0x0072DBC0 draws nothing for slot 2.
    if ((eq.unitFlags2 & net::unit_flag2::DisarmRanged) != 0) {
        const auto s = std::to_underlying(EquipmentSlot::Ranged);
        eq.displayIds[s] = 0;
        eq.inventoryTypes[s] = 0;
        eq.itemClasses[s] = 0;
        eq.itemSubclasses[s] = 0;
        eq.sheatheTypes[s] = 0;
    }
    return eq;
}

// orig: a DressUpModel's item override on the model copy (Script_TryOn 0x00598830 -> 0x005980D0; Undress
// 0x00597BA0 clears the component slots and both hand weapons; Dress 0x00597ED0 rebuilds from the unit).
// The looked-up entries replace only this look's equipment, never the unit's fields or our own worn items.
void applyDressItems(Look& look, std::span<const std::optional<std::uint32_t>> items, const LookResolver& looks,
                     ItemLookup itemStats) {
    std::array<std::uint32_t, world::kEquipmentSlots> entries{};
    for (std::size_t slot = 0; slot < entries.size() && slot < items.size(); ++slot) {
        if (const auto entry = items[slot]) {
            entries[slot] = *entry;
        }
    }
    const world::Equipment equipment = looks.equipmentForItems(entries, &itemStats);
    for (std::size_t slot = 0; slot < look.itemEntries.size() && slot < items.size(); ++slot) {
        const auto entry = items[slot];
        if (!entry) {
            continue;
        }
        look.equipment.displayIds[slot] = equipment.displayIds[slot];
        look.equipment.inventoryTypes[slot] = equipment.inventoryTypes[slot];
        look.equipment.itemClasses[slot] = equipment.itemClasses[slot];
        look.equipment.itemSubclasses[slot] = equipment.itemSubclasses[slot];
        look.equipment.sheatheTypes[slot] = equipment.sheatheTypes[slot];
        look.itemEntries[slot] = *entry;
    }
}

void LookResolver::keepAppliedItems(Look& look, const Look& applied) {
    if (look.kind != Look::Kind::Character || applied.kind != Look::Kind::Character) {
        return;
    }
    for (std::size_t slot = 0; slot < look.itemEntries.size(); ++slot) {
        if (look.itemEntries[slot] == applied.itemEntries[slot]) {
            look.equipment.displayIds[slot] = applied.equipment.displayIds[slot];
            look.equipment.inventoryTypes[slot] = applied.equipment.inventoryTypes[slot];
            look.equipment.itemClasses[slot] = applied.equipment.itemClasses[slot];
            look.equipment.itemSubclasses[slot] = applied.equipment.itemSubclasses[slot];
            look.equipment.sheatheTypes[slot] = applied.equipment.sheatheTypes[slot];
        }
    }
}

world::Equipment LookResolver::corpseEquipment(const object::Object& o) {
    using world::EquipmentSlot;
    world::Equipment equipment;
    const auto flags = o.u32(uf::CORPSE_FIELD_FLAGS);
    for (std::size_t slot = 0; slot < equipment.displayIds.size(); ++slot) {
        const auto s = static_cast<EquipmentSlot>(slot);
        if (s == EquipmentSlot::Ranged) {
            continue;
        }
        if (s == EquipmentSlot::Head && (flags & kCorpseHideHelm) != 0) {
            continue;
        }
        if (s == EquipmentSlot::Back && (flags & kCorpseHideCloak) != 0) {
            continue;
        }
        const auto item = o.u32(static_cast<std::uint16_t>(uf::CORPSE_FIELD_ITEM + slot));
        equipment.displayIds[slot] = item & 0xFFFFFF;
        equipment.inventoryTypes[slot] = static_cast<std::uint8_t>(item >> 24);
    }
    return equipment;
}

Look LookResolver::unitLook(const object::Object& o, ItemLookup* items) const {
    Look look;
    const auto display = o.u32(uf::UNIT_FIELD_DISPLAYID);
    if (display == 0) {
        return look;
    }
    if (o.type() == net::ObjectTypeId::Player && display == o.u32(uf::UNIT_FIELD_NATIVEDISPLAYID)) {
        look.kind = Look::Kind::Character;
        look.character = {
            .race = o.byte(uf::UNIT_FIELD_BYTES_0, 0),
            .gender = o.byte(uf::UNIT_FIELD_BYTES_0, 2),
            .skin = o.byte(uf::PLAYER_BYTES, 0),
            .face = o.byte(uf::PLAYER_BYTES, 1),
            .hairStyle = o.byte(uf::PLAYER_BYTES, 2),
            .hairColor = o.byte(uf::PLAYER_BYTES, 3),
            .facialHair = o.byte(uf::PLAYER_BYTES_2, 0),
        };
        look.equipment = visibleEquipment(o, items);
        // orig: Player_RefreshWeaponSlot 0x0072DBC0 reads UNIT_FIELD_FLAGS/FLAGS_2 for disarm and
        // the unit +8 bit 4 for Titan's Grip (T-0602); carrying them here lets a flags change rebuild the look.
        look.equipment.unitFlags = o.u32(uf::UNIT_FIELD_FLAGS);
        look.equipment.unitFlags2 = o.u32(uf::UNIT_FIELD_FLAGS_2);
        // orig: 0x0072DBC0 skips the two-hander check when OBJECT_FIELD_TYPE has TYPEMASK_PLAYER (T-0551).
        look.equipment.player = true;
        for (std::size_t slot = 0; slot < look.itemEntries.size(); ++slot) {
            look.itemEntries[slot] = o.u32(visibleItemField(slot));
        }
        // orig: 0x0073F660 copies UNIT_FIELD_BYTES_2 byte 0 (unit field block +0x1D0) into CGUnit_C +0x2D7;
        // the callback 0x00737AA0 -> 0x00736D30 applies it to the weapons (0x0072DBC0).
        look.sheathState = o.byte(uf::UNIT_FIELD_BYTES_2, 0);
    } else {
        look.kind = Look::Kind::Creature;
        look.displayId = display;
        look.sheathState = o.byte(uf::UNIT_FIELD_BYTES_2, 0);
        look.equipment = virtualEquipment(o); // CreatureModelData flag 0x10 is checked in CharacterLibrary::creature
    }
    return look;
}

Look LookResolver::gameObjectLook(const object::Object& o) const {
    Look look;
    if (m_gameObjectDisplays == nullptr) {
        return look;
    }
    const auto display = o.u32(uf::GAMEOBJECT_DISPLAYID);
    const auto row = m_gameObjectDisplays->find(display);
    if (!row) {
        return look;
    }
    std::string model(row->getString(db::schema::GameObjectDisplayInfo::kModel));
    if (model.empty()) {
        return look;
    }
    if (core::iendsWith(model, ".wmo")) {
        look.kind = Look::Kind::Wmo;
        look.displayId = display;
        look.model = std::move(model);
        return look;
    }
    look.kind = Look::Kind::Model;
    look.displayId = display;
    look.model = std::move(model);
    return look;
}

Look LookResolver::corpseLook(const object::Object& o) const {
    Look look;
    // orig: CGCorpse_C_BuildModel @ 0x00705B20 (Corpse_C.cpp). A corpse is its owner's model lying where they fell:
    // CORPSE_FIELD_DISPLAY_ID is the owner's native display. When that display's model is a
    // character model (CreatureModelData flag 4), the client dresses it as the character was:
    // race, gender and skin from CORPSE_FIELD_BYTES_1 bytes 1..3, face, hair style, hair colour and
    // facial hair from CORPSE_FIELD_BYTES_2, and the gear in CORPSE_FIELD_ITEM. A display of any
    // other model is drawn as a creature. Bones (flag 1) are neither: see bonesModel().
    if ((o.u32(uf::CORPSE_FIELD_FLAGS) & kCorpseBones) != 0) {
        if (auto model = bonesModel(o.byte(uf::CORPSE_FIELD_BYTES_1, 1), o.byte(uf::CORPSE_FIELD_BYTES_1, 2))) {
            look.kind = Look::Kind::Model;
            look.model = std::move(*model);
        }
        return look;
    }
    const auto display = o.u32(uf::CORPSE_FIELD_DISPLAY_ID);
    if (display == 0) {
        return look;
    }
    const auto info = (m_creatureDisplays != nullptr) ? m_creatureDisplays->find(display) : std::nullopt;
    const auto model = info && (m_creatureModels != nullptr)
                           ? m_creatureModels->find(info->getUInt32(db::schema::CreatureDisplayInfo::kModelId))
                           : std::nullopt;
    if (model && (model->getUInt32(db::schema::CreatureModelData::kFlags) & kModelCharacter) != 0) {
        look.kind = Look::Kind::Character;
        look.character = {
            .race = o.byte(uf::CORPSE_FIELD_BYTES_1, 1),
            .gender = o.byte(uf::CORPSE_FIELD_BYTES_1, 2),
            .skin = o.byte(uf::CORPSE_FIELD_BYTES_1, 3),
            .face = o.byte(uf::CORPSE_FIELD_BYTES_2, 0),
            .hairStyle = o.byte(uf::CORPSE_FIELD_BYTES_2, 1),
            .hairColor = o.byte(uf::CORPSE_FIELD_BYTES_2, 2),
            .facialHair = o.byte(uf::CORPSE_FIELD_BYTES_2, 3),
        };
        look.equipment = corpseEquipment(o);
        return look;
    }
    look.kind = Look::Kind::Creature;
    look.displayId = display;
    return look;
}

std::uint32_t LookResolver::modelFlags(std::uint32_t displayId) const {
    if (m_creatureDisplays == nullptr || m_creatureModels == nullptr) {
        return 0;
    }
    const auto display = m_creatureDisplays->find(displayId);
    if (!display) {
        return 0;
    }
    const auto model = m_creatureModels->find(display->getUInt32(db::schema::CreatureDisplayInfo::kModelId));
    return model ? model->getUInt32(db::schema::CreatureModelData::kFlags) : 0;
}

Look LookResolver::lookOf(const object::Object& o, ItemLookup* items) const {
    switch (o.type()) {
    case net::ObjectTypeId::Player:
    case net::ObjectTypeId::Unit: return unitLook(o, items);
    case net::ObjectTypeId::GameObject: return gameObjectLook(o);
    case net::ObjectTypeId::Corpse: return corpseLook(o);
    default: return {};
    }
}

// orig: CGCorpse_C_GetModelPath @ 0x00705670. Bones are a skeleton lying on the ground, one model per race
// and gender: ChrRaces' clientFileString ("Human", "Scourge", ...) and "Male"/"Female" (the table at
// 0x00AD6628) in World\Generic\PassiveDoodads\DeathSkeletons\. A race ChrRaces lacks gets nothing.
std::optional<std::string> LookResolver::bonesModel(std::uint8_t race, std::uint8_t gender) const {
    const auto row = (m_races != nullptr) ? m_races->find(race) : std::nullopt;
    if (!row) {
        return std::nullopt;
    }
    const auto name = row->getString(db::schema::ChrRaces::kClientFileString);
    if (name.empty()) {
        return std::nullopt;
    }
    return std::format(R"(World\Generic\PassiveDoodads\DeathSkeletons\{}{}DeathSkeleton.mdx)", name,
                       gender == 0 ? "Male" : "Female");
}

std::expected<world::CharacterLook, std::string> LookResolver::resolve(const Look& look,
                                                                       const world::CharacterLibrary& library) {
    switch (look.kind) {
    case Look::Kind::Character:
        return library.character(look.character, look.equipment, look.sheathState, look.offHandSheathState, look.hands);
    case Look::Kind::Creature: return library.creature(look.displayId, look.equipment, look.sheathState);
    case Look::Kind::Model: { // its textures come with the model
        world::CharacterLook model;
        model.model = look.model;
        return model;
    }
    case Look::Kind::Wmo: return std::unexpected("a WMO (World::addMovableWmo)");
    case Look::Kind::None: break;
    }
    return std::unexpected("nothing to draw");
}

} // namespace ow::app
