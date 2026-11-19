/// @file equipment_api.cpp
/// The equipment manager's functions (T-0434): what Blizzard_... PaperDollFrame's GearManagerDialog and
/// EquipmentManager.lua ask, over ui::GameWorld's sets (client::Session keeps them). The client's table: 0x00ACFB78,
/// EquipmentManager.cpp. docs/re/equipment-sets.md.

#include "lua_helpers.hpp"

#include "ow/core/utf8.hpp"
#include "ow/net/equipment_set.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

namespace {

namespace uf = net::uf;

using lua::owner;

constexpr std::size_t kSlots = net::kEquipmentSetSlots;
using Items = std::array<std::uint64_t, kSlots>;

// GetEquipmentSetLocations' values (EquipmentManager.lua's ITEM_INVENTORY_LOCATION_*): a set slot left empty 0,
// ignored 1, an item not found -1; else these bits with the bag << 8 and the 1-based slot.
constexpr int kLocationPlayer = 0x100000;
constexpr int kLocationBags = 0x200000;
constexpr int kItemMissing = -1;

const object::Object* playerOf(const GameWorld& world) { return world.objects().find(world.player()); }

/// The set by its position in the list (orig: 0x005AE580), by its index 0..9 (0x005AE5C0), by its name (0x005AE600:
/// SStrNCmp, the case counts; none for an empty name).
const net::EquipmentSetRecord* setAt(const GameWorld& world, int position) {
    const auto sets = world.equipmentSets();
    return position >= 0 && std::cmp_less(position, sets.size()) ? &sets[static_cast<std::size_t>(position)] : nullptr;
}
const net::EquipmentSetRecord* setWithIndex(const GameWorld& world, std::uint32_t index) {
    const auto sets = world.equipmentSets();
    const auto it = std::ranges::find(sets, index, &net::EquipmentSetRecord::index);
    return it != sets.end() ? &*it : nullptr;
}
const net::EquipmentSetRecord* setNamed(const GameWorld& world, std::string_view name) {
    if (name.empty()) {
        return nullptr;
    }
    const auto sets = world.equipmentSets();
    const auto it = std::ranges::find(sets, name, &net::EquipmentSetRecord::name);
    return it != sets.end() ? &*it : nullptr;
}

/// The set the string argument `arg` names, else `usage` is raised for a non-string.
const net::EquipmentSetRecord* setArg(lua_State* L, int arg, const char* usage) {
    const char* name = lua::checkString(L, arg, usage);
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr && name != nullptr ? setNamed(*world, name) : nullptr;
}

/// A set name as the client cleans it (orig: 0x007E1830 with 0x20 characters, a 0x80 buffer and flag 1): the '|'s
/// dropped (0x007E17F0), and nullopt for text that is not UTF-8 (0x007E0EC0: our decoder's U+FFFD where the bytes are
/// not one), that has a line break or a "\n" (0x007E1640), or that has 32 characters or more.
std::optional<std::string> cleanSetName(std::string_view text) {
    constexpr std::size_t kBuffer = 0x80;
    constexpr std::size_t kMaxCharacters = 0x20;
    bool valid = true;
    for (std::size_t at = 0; at < text.size();) {
        const auto cp = core::decodeUtf8(text, at);
        if (cp.value == core::kReplacementCharacter && text.substr(at, cp.length) != "\xEF\xBF\xBD") {
            valid = false;
        }
        at += cp.length;
    }
    std::string out;
    for (const char c : text) {
        if (out.size() + 1 >= kBuffer) {
            break;
        }
        if (c != '|') {
            out.push_back(c);
        }
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (((out[i] == '\\' || out[i] == '|') && i + 1 < out.size() && out[i + 1] == 'n') || out[i] == '\r' ||
            out[i] == '\n') {
            return std::nullopt;
        }
    }
    std::size_t characters = 0;
    for (const char c : out) {
        if (!core::isUtf8Continuation(c) && ++characters == kMaxCharacters) {
            return std::nullopt;
        }
    }
    return valid ? std::optional(std::move(out)) : std::nullopt;
}

/// The item guid in one of the player's inventory slots, 0 for none.
std::uint64_t itemGuid(const GameWorld& world, ItemPlace place) {
    const auto* item = itemAt(world, place);
    return item != nullptr ? item->guid() : 0;
}

/// What a save takes from our equipment (orig: 0x005ADE50): an ignored slot 1, an empty one 0, else the item's guid.
Items equippedItems(const GameWorld& world, const std::array<bool, kSlots>& ignored) {
    Items items{};
    for (std::size_t i = 0; i < kSlots; ++i) {
        items[i] = ignored[i] ? net::kIgnoredSlot
                              : itemGuid(world, {.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(i)});
    }
    return items;
}

/// The equipmentManager CVar (orig: 0x00767440("equipmentManager") +0x30, its integer value).
bool managerOn(lua_State* L) {
    const auto* cvars = owner(L).environment().cvars;
    const core::CVar* cvar = cvars != nullptr ? cvars->find("equipmentManager") : nullptr;
    return cvar != nullptr && cvar->getInt() != 0;
}

/// orig: 0x005AD6B0: no use pending and the manager on.
bool canUse(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr && !world->equipmentSetUsePending() && managerOn(L);
}

void showError(lua_State* L, std::string key, std::string arg = {}) {
    ChatLineView line = uiErrorLine(std::move(key));
    line.noticeArg = std::move(arg);
    lua::worldOf(L)->postChatLine(line);
}

/// The set's action slots changed their look (orig: 0x005AAA00 on a saved set: ACTIONBAR_SLOT_CHANGED for each).
void setSlotsChanged(lua_State* L, std::uint32_t index) {
    const GameWorld* world = lua::worldOf(L);
    for (std::size_t slot = 0; slot < net::kActionButtons; ++slot) {
        const std::uint32_t action = world->action(slot);
        if (action != 0 && net::isEquipmentSetAction(action) && net::equipmentSetIndex(action) == index) {
            owner(L).fireEvent("ACTIONBAR_SLOT_CHANGED", std::array{EventArg(static_cast<double>(slot + 1))});
        }
    }
}

/// After a save (orig: 0x005ADE50 when it sends): the slots of a set the server knows, then EQUIPMENT_SETS_CHANGED.
void saved(lua_State* L, EquipmentSetSave save, std::optional<std::uint32_t> knownIndex) {
    if (save != EquipmentSetSave::Sent) {
        return;
    }
    if (knownIndex) {
        setSlotsChanged(L, *knownIndex);
    }
    lua::fireEvent(L, "EQUIPMENT_SETS_CHANGED");
}

/// The index of a set the server has given a guid (0x005ADE50 tests +8), for saved().
std::optional<std::uint32_t> knownIndex(const net::EquipmentSetRecord* set) {
    return set != nullptr && set->guid != 0 ? std::optional(set->index) : std::nullopt;
}

/// The set on the cursor (orig: 0x00520DC0: cursor type 0xD, the index at 0x00AC80A0); nothing for an index no set has.
void pickUp(lua_State* L, std::uint32_t index) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr || setWithIndex(*world, index) == nullptr) {
        return;
    }
    auto& cursor = owner(L).environment().cursor;
    cursor.item.reset();
    cursor.action = net::equipmentSetAction(index);
    lua::fireEvent(L, "CURSOR_UPDATE");
}

// --- the sets --------------------------------------------------------------------------------------------

// CanUseEquipmentSets() (orig: 0x005AD880): 1 or 0, a number.
int canUseEquipmentSets(lua_State* L) {
    lua_pushnumber(L, canUse(L) ? 1.0 : 0.0);
    return 1;
}

// GetNumEquipmentSets() (orig: 0x005AF0D0).
int getNumEquipmentSets(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? static_cast<double>(world->equipmentSets().size()) : 0.0);
    return 1;
}

// GetEquipmentSetInfo(position) (orig: 0x005AF120): the set's name, "Interface\Icons\" + its icon and its index (0..9:
// what the client keys it by); nothing past the list. A position outside 1..10 is an error.
int getEquipmentSetInfo(lua_State* L) {
    const int position = lua::truncatedArg(L, 1, "Usage: GetEquipmentSetInfo(setIndex)");
    if (position < 1 || std::cmp_greater(position, net::kMaxEquipmentSets)) {
        return lua::raise(L, "Usage: GetEquipmentSetInfo(setIndex)");
    }
    const GameWorld* world = lua::worldOf(L);
    const auto* set = world != nullptr ? setAt(*world, position - 1) : nullptr;
    if (set == nullptr) {
        return 0;
    }
    lua::pushString(L, set->name);
    lua::pushString(L, "Interface\\Icons\\" + set->icon);
    lua_pushnumber(L, set->index);
    return 3;
}

// GetEquipmentSetInfoByName("name") (orig: 0x005AF1D0): the bare icon and the index; nothing for no such set.
int getEquipmentSetInfoByName(lua_State* L) {
    const auto* set = setArg(L, 1, R"(Usage: GetEquipmentSetInfoByName("setName"))");
    if (set == nullptr) {
        return 0;
    }
    lua::pushString(L, set->icon);
    lua_pushnumber(L, set->index);
    return 2;
}

/// The table GetEquipmentSetItemIDs and GetEquipmentSetLocations fill: the caller's second argument when it is a
/// table, else a new one (orig: lua_pushvalue(2) / lua_createtable).
void pushResultTable(lua_State* L) {
    if (lua_type(L, 2) == LUA_TTABLE) {
        lua_pushvalue(L, 2);
    } else {
        lua_createtable(L, 0, 0);
    }
}

void setSlot(lua_State* L, std::size_t slot, double value) {
    lua_pushnumber(L, static_cast<double>(slot + 1));
    lua_pushnumber(L, value);
    lua_settable(L, -3);
}

// GetEquipmentSetItemIDs("name"[, table]) (orig: 0x005AEF90): for each slot 1..19 the item's entry, 0 for empty, 1 for
// ignored, -1 for an item we have no object for.
int getEquipmentSetItemIds(lua_State* L) {
    const auto* set = setArg(L, 1, R"(Usage: GetEquipmentSetItemIDs("setName" [, returnTable]))");
    if (set == nullptr) {
        return 0;
    }
    const GameWorld* world = lua::worldOf(L);
    pushResultTable(L);
    for (std::size_t i = 0; i < kSlots; ++i) {
        const std::uint64_t guid = set->items[i];
        auto value = static_cast<double>(guid); // 0 or 1
        if (guid > net::kIgnoredSlot) {
            const auto* item = world->objects().find(guid);
            value = item != nullptr ? static_cast<double>(item->u32(uf::OBJECT_FIELD_ENTRY)) : kItemMissing;
        }
        setSlot(L, i, value);
    }
    return 1;
}

/// GetEquipmentSetLocations' search (orig: 0x005AE860): each item the set still looks for, matched against a place's
/// item; the first set slot that wants it takes the place's location.
struct LocationSearch {
    const net::EquipmentSetRecord& set;
    std::vector<std::size_t> pending; ///< the set slots not found yet, in slot order
    lua_State* state;

    void offer(std::uint64_t guid, int location) {
        if (guid == 0) {
            return;
        }
        const auto it = std::ranges::find_if(pending, [&](std::size_t s) { return set.items[s] == guid; });
        if (it != pending.end()) {
            setSlot(state, *it, location);
            pending.erase(it);
        }
    }
};

// GetEquipmentSetLocations("name"[, table]) (orig: 0x005AE860): for each slot 1..19 where its item is: 0 empty, 1
// ignored, else ITEM_INVENTORY_LOCATION_PLAYER | slot + 1 for a worn item, PLAYER | BAGS | bag << 8 | slot + 1 in the
// backpack (bag 0) and the bags (1..4), -1 not found. The bank and its bags are searched only while a banker is open
// (0x00BEB9A0): never here, as no bank is kept yet.
int getEquipmentSetLocations(lua_State* L) {
    constexpr const char* kUsage = R"(Usage: GetEquipmentSetLocations("setName" [, returnTable]))";
    const int second = lua_type(L, 2);
    if (lua_isstring(L, 1) == 0 || (second > 0 && second != LUA_TTABLE)) {
        return lua::raise(L, "{}", kUsage);
    }
    const auto* set = setArg(L, 1, kUsage);
    const GameWorld* world = lua::worldOf(L);
    if (set == nullptr || playerOf(*world) == nullptr) {
        return 0;
    }
    pushResultTable(L);
    LocationSearch search{.set = *set, .pending = {}, .state = L};
    for (std::size_t i = 0; i < kSlots; ++i) {
        if (set->items[i] <= net::kIgnoredSlot) {
            setSlot(L, i, static_cast<double>(set->items[i]));
        } else {
            search.pending.push_back(i);
        }
    }
    const auto player = [&](int slot) {
        return itemGuid(*world, {.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)});
    };
    for (int slot = 0; slot < invslot::kEquipEnd && !search.pending.empty(); ++slot) {
        search.offer(player(slot), kLocationPlayer | (slot + 1));
    }
    for (int slot = invslot::kPackStart; slot < invslot::kBankStart && !search.pending.empty(); ++slot) {
        search.offer(player(slot), kLocationPlayer | kLocationBags | (slot - invslot::kPackStart + 1));
    }
    for (int bag = 1; bag <= 4 && !search.pending.empty(); ++bag) {
        const int size = containerSize(*world, bag);
        for (int slot = 0; slot < size && !search.pending.empty(); ++slot) {
            if (const auto place = containerPlace(*world, bag, slot)) {
                search.offer(itemGuid(*world, *place), kLocationPlayer | kLocationBags | (bag << 8) | (slot + 1));
            }
        }
    }
    for (const std::size_t s : search.pending) {
        setSlot(L, s, kItemMissing);
    }
    return 1;
}

// PickupEquipmentSet(position) (orig: 0x005AF2C0) and PickupEquipmentSetByName("name") (orig: 0x005AF250). Not done:
// the cursor sound (INTERFACESOUND_CURSORGRABOBJECT) and the taint check (Script_CheckProtected).
int pickupEquipmentSet(lua_State* L) {
    const int position = lua::truncatedArg(L, 1, "Usage: PickupEquipmentSet(setIndex)");
    const GameWorld* world = lua::worldOf(L);
    if (const auto* set = world != nullptr ? setAt(*world, position - 1) : nullptr) {
        pickUp(L, set->index);
    }
    return 0;
}
int pickupEquipmentSetByName(lua_State* L) {
    if (const auto* set = setArg(L, 1, R"(Usage: PickupEquipmentSetByName("setName"))")) {
        pickUp(L, set->index);
    }
    return 0;
}

// EquipmentSetContainsLockedItems("name") (orig: 0x005AF320 -> 0x005AD940: an item of the set that is locked, +0x394
// bit 0, and not in the buyback slots): the item lock is not kept (T-0368), so never.
int equipmentSetContainsLockedItems(lua_State* L) {
    setArg(L, 1, R"(Usage: EquipmentSetContainsLockedItems("setName"))");
    return 0;
}

/// Where the player keeps `guid` (orig: 0x006D6820 over the player's 150 slots, then each bag 19..22): the place, or
/// slot 0xFF and bag 0 when not found, as the use packet then carries them.
struct Found {
    bool found = false;
    net::EquipmentSetUseSlot slot;
};
Found findForUse(const GameWorld& world, std::uint64_t guid) {
    constexpr int kBuybackStart = 74;
    constexpr int kBuybackEnd = 86;
    Found out;
    out.slot.slot = 0xFF;
    for (int slot = 0; slot < invslot::kCount; ++slot) {
        if (itemGuid(world, {.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)}) != guid) {
            continue;
        }
        // orig: a buyback slot, or the bank's without a banker (never open here), is not taken.
        if ((slot >= kBuybackStart && slot < kBuybackEnd) ||
            (slot >= invslot::kBankStart && slot < invslot::kBankBags)) {
            out.slot.slot = 0;
            return out;
        }
        out = {.found = true, .slot = {.item = guid, .bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)}};
        return out;
    }
    for (int bag = 1; bag <= 4; ++bag) {
        const int size = containerSize(world, bag);
        if (size == 0) {
            continue;
        }
        for (int slot = 0; slot < size; ++slot) {
            const auto place = containerPlace(world, bag, slot);
            if (place && itemGuid(world, *place) == guid) {
                return {.found = true, .slot = {.item = guid, .bag = place->bag, .slot = place->slot}};
            }
        }
        out.slot.slot = 0xFF; // the bag's search came back without it
    }
    return out;
}

/// One slot of the use packet outside combat's limits: ignored and empty as they are, else the item where we keep it;
/// not found (no object, or nowhere 0x006D6820 takes it): sent as ignored, with the bag and slot the search left.
Found useSlot(const GameWorld& world, std::uint64_t guid) {
    if (guid <= net::kIgnoredSlot) {
        return {.found = true, .slot = {.item = guid, .bag = 0, .slot = 0}};
    }
    Found found;
    if (world.objects().find(guid) != nullptr) {
        found = findForUse(world, guid);
    }
    if (!found.found) {
        found.slot.item = net::kIgnoredSlot;
    }
    return found;
}

// UseEquipmentSet("name") (orig: 0x005AF380 -> 0x005ADA20): true once CMSG_EQUIPMENT_SET_USE is sent, else nil.
// Refused: the manager off (EQUIPMENT_MANAGER_IS_DISABLED), a use pending (silently), an item on the cursor
// (SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW). In combat only the weapon slots (15..17) are sent, the others as ignored (a
// different item there: EQUIPMENT_MANAGER_COMBAT_SWAP, once); an item not found is sent as ignored
// (EQUIPMENT_MANAGER_MISSING_ITEM, once). Then EQUIPMENT_SWAP_PENDING.
int useEquipmentSet(lua_State* L) {
    constexpr std::uint32_t kInCombat = net::unit_flag::InCombat; // UNIT_FIELD_FLAGS 0x80000
    constexpr std::size_t kMainHand = 15;
    constexpr std::size_t kRanged = 17;
    const auto* set = setArg(L, 1, R"(Usage: UseEquipmentSet("setName"))");
    GameWorld* world = lua::worldOf(L);
    const auto* player = world != nullptr ? playerOf(*world) : nullptr;
    if (set == nullptr || player == nullptr) {
        return 0;
    }
    if (!canUse(L)) {
        if (!managerOn(L)) {
            showError(L, "EQUIPMENT_MANAGER_IS_DISABLED");
        }
        return lua::returnNil(L);
    }
    if (owner(L).environment().cursor.item) {
        showError(L, "SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW");
        return lua::returnNil(L);
    }
    const bool combat = (player->u32(uf::UNIT_FIELD_FLAGS) & kInCombat) != 0;
    std::array<net::EquipmentSetUseSlot, kSlots> slots{};
    bool missingShown = false;
    bool combatShown = false;
    for (std::size_t i = 0; i < kSlots; ++i) {
        const std::uint64_t guid = set->items[i];
        if (combat && (i < kMainHand || i > kRanged)) {
            const std::uint64_t worn = itemGuid(*world, {.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(i)});
            if (!combatShown && guid != net::kIgnoredSlot && worn != guid) {
                showError(L, "EQUIPMENT_MANAGER_COMBAT_SWAP", set->name);
                combatShown = true;
            }
            continue;
        }
        const Found found = useSlot(*world, guid);
        slots[i] = found.slot;
        if (!found.found && !missingShown) {
            showError(L, "EQUIPMENT_MANAGER_MISSING_ITEM", set->name);
            missingShown = true;
        }
    }
    world->useEquipmentSet(set->index, slots);
    lua::fireEvent(L, "EQUIPMENT_SWAP_PENDING");
    lua::pushBoolean(L, true);
    return 1;
}

// SaveEquipmentSet("name", iconIndex) (orig: 0x005AF9C0): only once the server's list has come (else nothing). The
// icon: a negative index the item worn in slot -index (its inventory icon), a positive one the macro icon list's (not
// built yet: none), INV_Misc_QuestionMark without one. A name taken saves that set again; else a new set, an error past
// ten.
int saveEquipmentSet(lua_State* L) {
    constexpr const char* kUsage = R"(Usage: SaveEquipmentSet("setName", iconIndex))";
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr || !world->equipmentSetsReceived()) {
        return 0;
    }
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "{}", kUsage);
    }
    const int iconIndex = lua::truncatedArg(L, 2, kUsage);
    const auto name = cleanSetName(lua_tostring(L, 1));
    if (!name) {
        return lua::raise(L, "Invalid string for setName");
    }
    std::string icon;
    if (iconIndex < 0) {
        // orig: abs(index) - 1, the worn item's ItemDisplay_InventoryIcon. Not done: the pending-swap copy 0x006DE330
        // and the item flag +0xBC 0x10000 the client checks first.
        const int slot = -iconIndex - 1;
        if (std::cmp_less(slot, kSlots)) {
            if (const auto* item = itemAt(*world, {.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)})) {
                const std::uint32_t display = itemKind(*world, item->u32(uf::OBJECT_FIELD_ENTRY)).displayId;
                icon = display != 0 ? world->itemIcon(display) : std::string();
            }
        }
    }
    if (icon.empty()) {
        icon = "INV_Misc_QuestionMark";
    }
    const auto* existing = setNamed(*world, *name);
    const auto known = knownIndex(existing);
    const auto items = equippedItems(*world, owner(L).environment().ignoredForSave);
    const EquipmentSetSave save = world->saveEquipmentSet(*name, icon, items);
    if (existing == nullptr && save == EquipmentSetSave::Refused) {
        return lua::raise(L, "Too many sets! You can only have {} sets", net::kMaxEquipmentSets);
    }
    saved(L, save, known);
    return 0;
}

// RenameEquipmentSet("old", "new") (orig: 0x005AF910 -> 0x005AF400): a new name no set has renames the set and saves
// it again with what we wear (0x005ADE50), then EQUIPMENT_SETS_CHANGED once more.
int renameEquipmentSet(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: RenameEquipmentSet("oldName", "newName"))");
    }
    const std::string oldName = lua_tostring(L, 1);
    const auto newName = cleanSetName(lua_tostring(L, 2));
    if (!newName) {
        return lua::raise(L, "Invalid string for setName");
    }
    GameWorld* world = lua::worldOf(L);
    const auto* set = world != nullptr ? setNamed(*world, oldName) : nullptr;
    if (set == nullptr) {
        return 0;
    }
    const auto known = knownIndex(set);
    const auto items = equippedItems(*world, owner(L).environment().ignoredForSave);
    if (const auto save = world->renameEquipmentSet(oldName, *newName, items)) {
        saved(L, *save, known);
        lua::fireEvent(L, "EQUIPMENT_SETS_CHANGED");
    }
    return 0;
}

// DeleteEquipmentSet("name") (orig: 0x005AE800 -> 0x005AE260): the set's action slots cleared, the set dropped,
// CMSG_DELETEEQUIPMENT_SET, EQUIPMENT_SETS_CHANGED.
int deleteEquipmentSet(lua_State* L) {
    const char* name = lua::checkString(L, 1, R"(Usage: DeleteEquipmentSet("setName"))");
    GameWorld* world = lua::worldOf(L);
    if (world != nullptr && name != nullptr && setNamed(*world, name) != nullptr && world->deleteEquipmentSet(name)) {
        lua::fireEvent(L, "EQUIPMENT_SETS_CHANGED");
    }
    return 0;
}

// --- the slots a save leaves out (orig: 0x00C1E908) -----------------------------------------------------------

/// The 0-based equipment slot of argument 1 (1..19), else `usage` is raised.
std::size_t ignoreSlotArg(lua_State* L, const char* usage) {
    const int slot = lua::truncatedArg(L, 1, usage);
    if (slot < 1 || std::cmp_greater(slot, kSlots)) {
        lua::raise(L, "{}", usage);
    }
    return static_cast<std::size_t>(slot - 1);
}

// EquipmentManagerIgnoreSlotForSave(slot) (orig: 0x005AD770), EquipmentManagerUnignoreSlotForSave(slot) (0x005AD830,
// whose usage text names UpdatePendingEquipmentSetSlot), EquipmentManagerIsSlotIgnoredForSave(slot) (0x005AD7C0: a
// boolean; its usage text says EquipmentSetIsSlotIgnoredForSave) and EquipmentManagerClearIgnoredSlotsForSave()
// (0x005AD820 -> 0x005AD700).
int ignoreSlotForSave(lua_State* L) {
    owner(L).environment().ignoredForSave[ignoreSlotArg(L, "Usage: EquipmentManagerIgnoreSlotForSave(slot)")] = true;
    return 0;
}
int unignoreSlotForSave(lua_State* L) {
    owner(L).environment().ignoredForSave[ignoreSlotArg(L, "Usage: UpdatePendingEquipmentSetSlot(slot)")] = false;
    return 0;
}
int isSlotIgnoredForSave(lua_State* L) {
    const std::size_t slot = ignoreSlotArg(L, "Usage: EquipmentSetIsSlotIgnoredForSave(slot)");
    lua::pushBoolean(L, owner(L).environment().ignoredForSave[slot]);
    return 1;
}
int clearIgnoredSlotsForSave(lua_State* L) {
    owner(L).environment().ignoredForSave.fill(false);
    return 0;
}

constexpr auto kEquipmentSetGlobals = std::to_array<luaL_Reg>({
    {.name = "CanUseEquipmentSets", .func = canUseEquipmentSets},
    {.name = "GetNumEquipmentSets", .func = getNumEquipmentSets},
    {.name = "GetEquipmentSetInfo", .func = getEquipmentSetInfo},
    {.name = "GetEquipmentSetInfoByName", .func = getEquipmentSetInfoByName},
    {.name = "GetEquipmentSetItemIDs", .func = getEquipmentSetItemIds},
    {.name = "GetEquipmentSetLocations", .func = getEquipmentSetLocations},
    {.name = "PickupEquipmentSet", .func = pickupEquipmentSet},
    {.name = "PickupEquipmentSetByName", .func = pickupEquipmentSetByName},
    {.name = "EquipmentSetContainsLockedItems", .func = equipmentSetContainsLockedItems},
    {.name = "UseEquipmentSet", .func = useEquipmentSet},
    {.name = "SaveEquipmentSet", .func = saveEquipmentSet},
    {.name = "RenameEquipmentSet", .func = renameEquipmentSet},
    {.name = "DeleteEquipmentSet", .func = deleteEquipmentSet},
    {.name = "EquipmentManagerIgnoreSlotForSave", .func = ignoreSlotForSave},
    {.name = "EquipmentManagerUnignoreSlotForSave", .func = unignoreSlotForSave},
    {.name = "EquipmentManagerIsSlotIgnoredForSave", .func = isSlotIgnoredForSave},
    {.name = "EquipmentManagerClearIgnoredSlotsForSave", .func = clearIgnoredSlotsForSave},
});

} // namespace

void FrameScript::registerEquipmentSetApi() {
    lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kEquipmentSetGlobals);
}

} // namespace ow::ui
