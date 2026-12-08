#pragma once

// What a unit, player or gameobject in the object manager looks like, read from its update fields:
// the inputs its model, textures and geosets are built from. Two equal Looks draw the same thing,
// so the presenter rebuilds a model only when the Look changes (online.hpp, ObjectPresenter).

#include "ow/core/function_ref.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"
#include "ow/world/character.hpp"
#include "ow/world/equipment.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>

namespace ow::db {
class Database;
}
namespace ow::net {
struct ItemStats;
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
    world::Equipment equipment;           // Character, and Creature virtual weapons (MainHand, OffHand, Ranged)
    // Character: the PLAYER_VISIBLE_ITEM_n_ENTRYID each equipment slot was read from (0 for a corpse's).
    std::array<std::uint32_t, world::kEquipmentSlots> itemEntries{};
    // UNIT_FIELD_BYTES_2 byte 0 (field block +0x1D0, copied into CGUnit_C +0x2D7 by 0x0073F660).
    // 0 sheathed, 1 melee drawn, 2 ranged drawn; the weapon attachment reads it (0x0072DBC0, 0x004EACD0).
    // In the world ObjectPresenter::applySheath replaces it with the unit's stored state (+0x2D7).
    std::uint8_t sheathState = 1;
    // Character: the off hand's state when its last refresh differed (world::HeldItems::offHandSheathState).
    std::optional<std::uint8_t> offHandSheathState = std::nullopt;
    // Character: what each hand shows during an animated sheath change (world::HeldItems::hands).
    std::optional<world::HandPose> hands = std::nullopt;
    std::uint32_t displayId = 0; // Creature, a gameobject's Model
    std::string model;           // Model

    bool operator==(const Look&) const = default;
};

// An item's record from the item cache by entry; a missing one is asked for (client::Session::itemStats), so null
// until the server answered.
using ItemLookup = core::FunctionRef<const net::ItemStats*(std::uint32_t)>;

class LookResolver;

// A DressUpModel's per-slot item change on the look copied from its unit (orig: 0x005980D0): no value keeps the
// slot as the unit has it, 0 removes it, another is the item entry to wear. Only the copy changes.
void applyDressItems(Look& look, std::span<const std::optional<std::uint32_t>> items, const LookResolver& looks,
                     ItemLookup itemStats);

class LookResolver {
public:
    // Resolves the tables it needs once; `db` must outlive the resolver. Missing tables are logged
    // and leave equipment (Item.dbc) or gameobjects (GameObjectDisplayInfo.dbc) undrawn.
    explicit LookResolver(const db::Database& db);

    // `items` reads a player's visible items from the item cache (else Item.dbc alone).
    [[nodiscard]] Look of(const object::Object& o) const { return lookOf(o, nullptr); }
    [[nodiscard]] Look of(const object::Object& o, ItemLookup items) const { return lookOf(o, &items); }

    // A player's visible equipment: PLAYER_VISIBLE_ITEM_n_ENTRYID holds item entries, whose display ids, inventory
    // types (a shield hangs on its own attachment point), item class and subclass come from the item cache's record,
    // else from Item.dbc's row (orig: 0x00758E50 display id, 0x00758DD0 inventory type, 0x00758D30 class,
    // 0x00758D80 subclass, 0x00758F50 sheathe type: DBCache<ItemStats> 0x0067CA30, which asks the server for a
    // missing record, then the Item.dbc row). An item in neither stays undrawn until the look is read again after
    // the answer came (the client's query callback, 0x005EEB70, does nothing; the slot is applied again on the next
    // change of its field, 0x006E1E10). The class and subclass choose a melee swing animation (T-0459); the sheathe
    // type and UNIT_FIELD_BYTES_2 byte 0 choose the weapon's attachment point (T-0076).
    [[nodiscard]] world::Equipment visibleEquipment(const object::Object& o, ItemLookup* items = nullptr) const;
    // A creature's virtual weapons: UNIT_VIRTUAL_ITEM_SLOT_ID[0..2] resolved from Item.dbc alone (0x0073F660,
    // 0x00725010), filtered by UNIT_FIELD_FLAGS/FLAGS_2 and the non-player two-hander rule (0x0072DBC0, 0x0071F440).
    [[nodiscard]] world::Equipment virtualEquipment(const object::Object& o) const;
    // The same display ids and inventory types from item entries in equipment-slot order (a DressUpModel's
    // overridden slots); 0 leaves the slot empty.
    [[nodiscard]] world::Equipment equipmentForItems(std::span<const std::uint32_t> entries,
                                                     ItemLookup* items = nullptr) const;
    // A corpse's equipment: CORPSE_FIELD_ITEM holds ItemDisplayInfo ids (low 24 bits) and the inventory
    // type (top byte), less the helm and cloak its flags hide and the ranged slot, which the client
    // does not hang on a corpse (CGCorpse_C_BuildModel, 0x00705B20).
    static world::Equipment corpseEquipment(const object::Object& o);

    // A player's look read again: each equipment slot whose item entry did not change keeps what `applied` drew for
    // it. The client applies a slot only when its field changes (0x006E1E10: the same entry only re-sheathes) or the
    // whole model is built (0x006E09E0), so an item record that came after the slot was applied shows from the
    // slot's next change.
    static void keepAppliedItems(Look& look, const Look& applied);
    // Whether `look` draws what `built` (our unit as the scene made it from the character list, Scene::builtLook) does:
    // the list carries no item entries and no sheath state, so those are not compared here (ObjectPresenter::syncSelf;
    // later field changes are compared with the full Look, including both).
    // Whether `a` and `b` differ at most in the stored sheath state or the unit flags the held items read (a unit
    // entering combat, a disarm): such a change only moves the held items (Player_RefreshWeaponSlot 0x0072DBC0), it
    // does not rebuild the model.
    [[nodiscard]] static bool sameButSheath(const Look& a, Look b) {
        b.sheathState = a.sheathState;
        b.offHandSheathState = a.offHandSheathState;
        b.hands = a.hands;
        b.equipment.unitFlags = a.equipment.unitFlags;
        b.equipment.unitFlags2 = a.equipment.unitFlags2;
        return a == b;
    }
    [[nodiscard]] static bool drawsAsBuilt(const Look& look, const Look& built) {
        return look.kind == built.kind && look.character == built.character && look.equipment == built.equipment &&
               look.displayId == built.displayId && look.model == built.model;
    }

    // CreatureModelData's flags for a creature display (orig: 0x00717A20's row); 0 when either row is missing.
    [[nodiscard]] std::uint32_t modelFlags(std::uint32_t displayId) const;

    // The skeleton the client draws for bones of this race and gender (CORPSE_FIELD_BYTES_1 bytes 1, 2);
    // nullopt for a race ChrRaces.dbc does not have.
    [[nodiscard]] std::optional<std::string> bonesModel(std::uint8_t race, std::uint8_t gender) const;

    // The model, textures and geosets to draw for a look (not for Kind::None).
    static std::expected<world::CharacterLook, std::string> resolve(const Look& look,
                                                                    const world::CharacterLibrary& library);

private:
    [[nodiscard]] Look lookOf(const object::Object& o, ItemLookup* items) const;
    // of()'s parts by object type.
    [[nodiscard]] Look unitLook(const object::Object& o, ItemLookup* items) const;
    [[nodiscard]] Look gameObjectLook(const object::Object& o) const;
    [[nodiscard]] Look corpseLook(const object::Object& o) const;
    const db::DbcStore<db::schema::Item>* m_items = nullptr;
    const db::DbcStore<db::schema::GameObjectDisplayInfo>* m_gameObjectDisplays = nullptr;
    const db::DbcStore<db::schema::CreatureDisplayInfo>* m_creatureDisplays = nullptr;
    const db::DbcStore<db::schema::CreatureModelData>* m_creatureModels = nullptr;
    const db::DbcStore<db::schema::ChrRaces>* m_races = nullptr;
};

} // namespace ow::app
