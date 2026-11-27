#pragma once
/// @file inventory.hpp
/// The player's bags and equipment as the container and inventory Lua functions see them (T-0332; docs/re/ui.md
/// "Bags"). Everything is read from the objects: the player's inventory fields (PLAYER_FIELD_INV_SLOT_HEAD + 2 * slot,
/// the client's CGPlayer+0x18F4 array) and the bag items' CONTAINER_FIELD_SLOT_1. Plus what the UI keeps itself:
/// the item on the cursor, and the inventory events (BAG_UPDATE, PLAYER_EQUIPMENT_CHANGED, PLAYER_MONEY, ...).

#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ow::ui {

/// The player's inventory slots (0-based; Lua's inventory ids are one more).
namespace invslot {
inline constexpr int kEquipEnd = 19;  ///< 0..18 equipment
inline constexpr int kBagsStart = 19; ///< 19..22 the four bags
inline constexpr int kPackStart = 23; ///< 23..38 the backpack's 16
inline constexpr int kBankStart = 39; ///< 39..66 the bank's 28
inline constexpr int kBankBags = 67;  ///< 67..73 the bank's 7 bags
inline constexpr int kKeyring = 86;   ///< 86..117 the keyring's 32
inline constexpr int kCount = 150;    ///< through the currency tokens (118..149)
} // namespace invslot

/// Where an item lives: in the player's own slots (`bag` net::kPlayerBag, `slot` its inventory slot) or in a bag
/// (`bag` the bag item's inventory slot, `slot` inside it) - the two numbers the move packets carry.
struct ItemPlace {
    std::uint8_t bag = 255;
    std::uint8_t slot = 0;
    friend bool operator==(const ItemPlace&, const ItemPlace&) = default;
};

/// The Lua container ids (orig: 0x005D7380): 0 the backpack (16), -1 the bank (28), -2 the keyring (32), 1..4 the
/// bags in slots 19..22, 5..11 the bank's bags (67..73). `slot` is 0-based. nullopt past the container's size or
/// for a bag that is not there.
[[nodiscard]] std::optional<ItemPlace> containerPlace(const GameWorld& world, int bag, int slot);
/// GetContainerNumSlots (orig: 0x005D74A0): 16, 28, 32 for the fixed ones, the bag's CONTAINER_FIELD_NUM_SLOTS, else 0.
[[nodiscard]] int containerSize(const GameWorld& world, int bag);
/// The item an item function's text names (orig: 0x00709DE0): the number after an "item:" anywhere in it (a link),
/// else an item by its name, compared without case. The client's name table (0x00CA1168) holds the names of the
/// item objects it has made (0x0070AA40, with their random suffix) and keeps them after the objects go; ours looks
/// at the item objects there are now, by their cached names (without a suffix). 0 for none.
[[nodiscard]] std::uint32_t itemByName(const GameWorld& world, std::string_view text);
/// A copy of `entry` the player carries: worn or in a bag slot, then the backpack, the bags and the keyring; nullptr
/// for none (orig: Inventory_FindByEntry 0x00754A20 without group bits, which also walks the currency tokens).
[[nodiscard]] const object::Object* carriedItem(const GameWorld& world, std::uint32_t entry);
/// The item object at `place` (null for an empty slot or one we have no object for).
[[nodiscard]] const object::Object* itemAt(const GameWorld& world, ItemPlace place);
/// The bag item of container 1..11 (orig: the list 0x00C23540); 0 for none.
[[nodiscard]] std::uint64_t bagItem(const GameWorld& world, int bag);
/// The client's arguments for an item-lock event (0x0060BFE0): a worn slot as one number, a bag item as the
/// Lua bag id and its 1-based slot. Empty when the item is not in an inventory or bag slot we can name.
[[nodiscard]] std::vector<EventArg> itemEventArgs(const GameWorld& world, std::uint64_t guid);

/// The item on the cursor (orig: 0x00513680 and friends): where it was picked up from. The client locks it there
/// (item +0x394 bit 0) until it is put down.
struct Cursor {
    std::optional<ItemPlace> item;
    /// An action picked up off a bar or out of the spellbook, as a slot holds it (a spell's id, a macro's
    /// 0x40000000 | id; orig: the cursor's spell 0x005136C0, macro 0x00BD07E8); 0 for none (T-0328).
    std::uint32_t action = 0;
    /// The repair cursor (cursor mode 0x11: ShowRepairCursor 0x00584A60, InRepairMode 0x005843B0): a click on an item
    /// repairs it at the open vendor.
    bool repair = false;
};

/// An equip waiting for the bind-on-equip dialog's answer (orig: the table 0x00C9EB6C, 0x20 each, a free entry
/// found by 0x006DF850): the item's place and, for one dragged (EQUIP_BIND_CONFIRM), where it was dropped; none
/// for a right click's (AUTOEQUIP_BIND_CONFIRM). The events carry the entry's index; EquipPendingItem and
/// CancelPendingEquip free it.
struct PendingEquip {
    std::optional<ItemPlace> from; ///< nullopt: a free entry
    std::optional<ItemPlace> to;
};

/// Item.dbc's class, subclass, display and inventory type for an item entry (orig: 0x00707220, 0x00707250,
/// 0x0070AA00, 0x00707280), which is what the client decides "worn or used", "ammunition" and a weapon's icon by;
/// the item cache's values without the table, zeros when neither knows.
struct ItemKind {
    std::uint32_t itemClass = 0, subClass = 0, displayId = 0, inventoryType = 0;
};
[[nodiscard]] ItemKind itemKind(const GameWorld& world, std::uint32_t entry);

/// Whether the player may use or wear `item` (orig: 0x006DC3F0): the game error's GlobalStrings name, empty when
/// they may. ERR_CANT_USE_ITEM for a level under the item's, a class or race it does not allow, a needed skill
/// missing or under its rank (unless the item's flags 0x20040000 waive it) or a needed spell not known;
/// ERR_PROFICIENCY_NEEDED for a subclass outside the class's proficiency mask. Not checked: the honor rank, the
/// city rank and the reputation (the client's +0x48, +0x4C, +0x50).
[[nodiscard]] std::string_view itemUseError(const GameWorld& world, const net::ItemStats& item);

/// Soulbound (orig: 0x00708520), the client's full check: ITEM_FIELD_FLAGS bit 0, or an enchantment whose
/// SpellItemEnchantment flags have bit 0 (0x007073E0), except for a charter. The item cache and the enchantment
/// table come from `world`; the app's spell bar uses the same check (object::isSoulbound).
[[nodiscard]] bool soulbound(const GameWorld& world, const object::Object& item);

/// The inventory events, from the player's and the bags' fields once a frame (as UnitEventWatch does for units):
/// BAG_UPDATE (0x005D7070: 0, -2 and -4 for the player's own slots, n for bag n), PLAYER_EQUIPMENT_CHANGED (slot + 1,
/// and 1 when it holds an item; 0x006DEDD0), PLAYERBANKSLOTS_CHANGED (bank slot + 1), PLAYER_MONEY (0x006DA070).
/// A stack's count changing updates its container too.
class InventoryWatch {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    std::vector<Event> poll(const GameWorld& world);

private:
    struct Snapshot {
        std::array<std::uint64_t, invslot::kCount> slots{};          ///< the player's inventory guids
        std::array<std::vector<std::uint64_t>, 11> bags{};           ///< bags 1..11: their slots' guids
        std::array<std::uint64_t, 11> bagItems{};                    ///< bags 1..11: the bag item
        std::vector<std::pair<std::uint64_t, std::uint32_t>> counts; ///< item guid -> stack count, sorted
        std::uint32_t money = 0;
    };
    static Snapshot snapshot(const GameWorld& world, const object::Object& player);
    [[nodiscard]] bool countChanged(const Snapshot& now, std::uint64_t guid) const;
    /// The player's own slots: PLAYER_EQUIPMENT_CHANGED, PLAYERBANKSLOTS_CHANGED, BAG_UPDATE 0/-2/-4.
    void slotEvents(const Snapshot& now, std::vector<Event>& events) const;

    Snapshot m_last; ///< as last seen
    bool m_started = false;
};

} // namespace ow::ui
