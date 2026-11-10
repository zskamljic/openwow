/// @file inventory_api.cpp
/// The container, inventory and cursor functions the bag frames, the character frame and the action bars call
/// (T-0332), over the objects (inventory.hpp) and FrameScript::Environment::cursor. docs/re/ui.md "Bags".

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/merchant_frame.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <string>

namespace ow::ui {

namespace {

namespace uf = net::uf;
using lua::owner;

GameWorld* worldOf(lua_State* L) { return owner(L).environment.world; }

int intArg(lua_State* L, int index, const char* usage) {
    if (lua_isnumber(L, index) == 0) {
        lua::raise(L, "{}", usage);
    }
    return static_cast<int>(std::lround(lua_tonumber(L, index)));
}

/// (bag, slot) of a container function, the slot made 0-based; nullopt for no such slot.
std::optional<ItemPlace> containerArgs(lua_State* L, const char* usage) {
    const int bag = intArg(L, 1, usage);
    const int slot = intArg(L, 2, usage) - 1;
    const GameWorld* world = worldOf(L);
    return world != nullptr ? containerPlace(*world, bag, slot) : std::nullopt;
}

/// The inventory functions' (unit, slot): the player's own slot (0-based); nullopt for another unit (its equipment
/// is the inspect frame's, not kept yet) or a slot past the inventory.
std::optional<ItemPlace> inventoryArgs(lua_State* L, const char* usage) {
    if (lua_isstring(L, 1) == 0) {
        lua::raise(L, "{}", usage);
    }
    const int slot = intArg(L, 2, usage) - 1;
    const GameWorld* world = worldOf(L);
    if (world == nullptr || slot < 0 || slot >= invslot::kCount) {
        return std::nullopt;
    }
    const UnitToken unit = resolveUnit(*world, lua_tostring(L, 1));
    if (!unit.valid || unit.guid != world->player()) {
        return std::nullopt;
    }
    return ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)};
}

/// The item at `place` and its cache record (asked for the first time).
struct Held {
    const object::Object* item = nullptr;
    const net::ItemStats* stats = nullptr;
};
Held held(lua_State* L, std::optional<ItemPlace> place) {
    const GameWorld* world = worldOf(L);
    if (world == nullptr || !place) {
        return {};
    }
    Held h{.item = itemAt(*world, *place)};
    if (h.item != nullptr) {
        h.stats = world->item(h.item->u32(uf::OBJECT_FIELD_ENTRY));
    }
    return h;
}

std::string iconOf(lua_State* L, const Held& h) {
    const std::string icon = h.stats != nullptr ? worldOf(L)->itemIcon(h.stats->displayId) : std::string();
    return std::format("Interface\\Icons\\{}", icon);
}

int pushLink(lua_State* L, const Held& h) {
    if (h.item == nullptr || h.stats == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    std::uint32_t level = 0;
    if (const auto* self = worldOf(L)->objects().find(worldOf(L)->player())) {
        level = self->u32(uf::UNIT_FIELD_LEVEL);
    }
    const std::string link =
        itemLink(*h.stats, h.item->u32(uf::OBJECT_FIELD_ENTRY), h.item->u32(uf::ITEM_FIELD_ENCHANTMENT_1_1),
                 static_cast<std::int32_t>(h.item->u32(uf::ITEM_FIELD_RANDOM_PROPERTIES_ID)),
                 static_cast<std::int32_t>(h.item->u32(uf::ITEM_FIELD_PROPERTY_SEED)), level);
    lua_pushlstring(L, link.data(), link.size());
    return 1;
}

/// Locked: on the cursor (the client's item +0x394 bit 0, set while it is picked up or moving).
bool locked(lua_State* L, std::optional<ItemPlace> place) {
    const auto& cursor = owner(L).environment.cursor.item;
    return place && cursor && *cursor == *place;
}

void fire(lua_State* L, const char* event) { owner(L).fireEvent(event); }

// --- containers --------------------------------------------------------------------------------------

// GetContainerNumSlots(bag) (orig: 0x005D74A0).
int getContainerNumSlots(lua_State* L) {
    const int bag = intArg(L, 1, "Usage: GetContainerNumSlots(index)");
    const GameWorld* world = worldOf(L);
    lua_pushnumber(L, world != nullptr ? containerSize(*world, bag) : 0);
    return 1;
}

// GetContainerItemInfo(bag, slot) (orig: 0x005D7A90): texture, count, locked, quality (-1 while the cache lacks
// it), readable, lootable, link; nothing for an empty slot. Readable is ITEM_FIELD_FLAGS 0x200 (the client also asks
// the item's page text); lootable the cache's flag 0x4 (the client asks a virtual we read as that, not confirmed).
int getContainerItemInfo(lua_State* L) {
    const auto place = containerArgs(L, "Usage: GetContainerItemInfo(index, slot)");
    const Held h = held(L, place);
    if (h.item == nullptr) {
        return 0;
    }
    lua_pushstring(L, iconOf(L, h).c_str());
    lua_pushnumber(L, h.item->u32(uf::ITEM_FIELD_STACK_COUNT));
    lua::pushFlag(L, locked(L, place));
    lua_pushnumber(L, h.stats != nullptr ? static_cast<double>(h.stats->quality) : -1.0);
    lua::pushFlag(L, (h.item->u32(uf::ITEM_FIELD_FLAGS) & 0x200) != 0);
    lua::pushFlag(L, h.stats != nullptr && (h.stats->flags & 0x4) != 0);
    pushLink(L, h);
    return 7;
}

// GetContainerItemLink(bag, slot) (orig: 0x005D7C80) and GetContainerItemID(bag, slot) (orig: 0x005D7D00).
int getContainerItemLink(lua_State* L) {
    return pushLink(L, held(L, containerArgs(L, "Usage: GetContainerItemLink(index, slot)")));
}
int getContainerItemID(lua_State* L) {
    const Held h = held(L, containerArgs(L, "Usage: GetContainerItemID(index, slot)"));
    if (h.item == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, h.item->u32(uf::OBJECT_FIELD_ENTRY));
    }
    return 1;
}

// GetContainerNumFreeSlots(bag) (orig: 0x005D7590): the empty slots and the bag's family (0: anything goes).
int getContainerNumFreeSlots(lua_State* L) {
    const int bag = intArg(L, 1, "Usage: GetContainerFreeSlots(index)");
    const GameWorld* world = worldOf(L);
    int free = 0;
    const int size = world != nullptr ? containerSize(*world, bag) : 0;
    for (int slot = 0; slot < size; ++slot) {
        const auto place = containerPlace(*world, bag, slot);
        free += place && itemAt(*world, *place) == nullptr ? 1 : 0;
    }
    lua_pushnumber(L, free);
    lua_pushnumber(L, 0);
    return 2;
}

// GetContainerItemQuestInfo(bag, slot) (orig: 0x005D9400): a quest item (bonding 4), the quest it starts (or nil),
// and whether that quest is in the log - there is no quest log yet (T-0335), so never.
int getContainerItemQuestInfo(lua_State* L) {
    const Held h = held(L, containerArgs(L, "Usage: GetContainerItemQuestInfo(index, slot)"));
    if (h.stats == nullptr) {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnil(L);
        return 3;
    }
    lua_pushboolean(L, h.stats->bonding == 4 ? 1 : 0);
    if (h.stats->startQuest != 0) {
        lua_pushnumber(L, h.stats->startQuest);
        lua_pushboolean(L, 0);
    } else {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    return 3;
}
// GetContainerItemCooldown(bag, slot) (orig: 0x005D7D90): start, duration, enable. Item cooldowns are not kept yet:
// none running.
int getContainerItemCooldown(lua_State* L) {
    containerArgs(L, "Usage: GetContainerItemCooldown(index, slot)");
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 1);
    return 3;
}

// GetBagName(bag) (orig: 0x005D8C70): the backpack's BACKPACK_TOOLTIP (a global string), a bag item's cached name;
// nil otherwise (or while the cache has not answered).
int getBagName(lua_State* L) {
    const int bag = intArg(L, 1, "Usage: GetBagName(index)");
    const GameWorld* world = worldOf(L);
    if (world == nullptr || world->objects().find(world->player()) == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    if (bag == 0) {
        lua_getglobal(L, "BACKPACK_TOOLTIP");
        return 1;
    }
    const auto* item = world->objects().find(bagItem(*world, bag));
    const auto* stats = item != nullptr ? world->item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
    if (stats == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushstring(L, stats->name.c_str());
    }
    return 1;
}

// SetBagPortraitTexture(texture, bag) (orig: 0x005D7180): the bag item's icon on `texture`, made round there
// (0x00619330, SetPortraitToTexture's - not round here yet); the backpack (0) is left alone, an empty bag slot clears
// it.
int setBagPortraitTexture(lua_State* L) {
    const int bag = intArg(L, 2, "Usage: SetBagPortraitTexture(texture, slot)");
    if (bag < 1) {
        return 0;
    }
    if (bag > 11) {
        return lua::raise(L, "Invalid slot in SetBagPortraitTexture");
    }
    auto* region = dynamic_cast<Region*>(FrameScript::toObject(L, 1));
    const GameWorld* world = worldOf(L);
    if (region == nullptr || world == nullptr) {
        return 0;
    }
    region->solidColor.reset();
    owner(L).setTexture(*region, "");
    const auto* item = world->objects().find(bagItem(*world, bag));
    const auto* stats = item != nullptr ? world->item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
    if (stats != nullptr) {
        owner(L).setTexture(*region, std::format("Interface\\Icons\\{}", world->itemIcon(stats->displayId)));
    }
    return 0;
}

// ContainerIDToInventoryID(bag) (orig: 0x005D6F60): bags 1..4 are inventory 20..23, 5..11 are 68..74.
int containerIDToInventoryID(lua_State* L) {
    const int bag = intArg(L, 1, "Usage: ContainerIDToInventoryID(containerID)");
    if (bag < 1 || bag > 11) {
        return lua::raise(L, "ContainerIDToInventoryID(): invalid container ID");
    }
    lua_pushnumber(L, bag <= 4 ? bag + 19 : bag + 63);
    return 1;
}

// GetContainerItemDurability(bag, slot) (orig: 0x005D7EF0) and GetInventoryItemDurability(slot) (orig: 0x005EA170):
// current and maximum; nil, nil for an item without durability.
int pushDurability(lua_State* L, const Held& h) {
    if (h.item == nullptr || h.item->u32(uf::ITEM_FIELD_MAXDURABILITY) == 0) {
        lua_pushnil(L);
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, h.item->u32(uf::ITEM_FIELD_DURABILITY));
        lua_pushnumber(L, h.item->u32(uf::ITEM_FIELD_MAXDURABILITY));
    }
    return 2;
}
int getContainerItemDurability(lua_State* L) {
    return pushDurability(L, held(L, containerArgs(L, "Usage: GetContainerItemDurability(index, slot)")));
}

// --- the player's inventory ---------------------------------------------------------------------------

// GetInventoryItemTexture(unit, slot) (orig: 0x005E9BC0): nil for an empty slot.
int getInventoryItemTexture(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemTexture("unit", slotID))"));
    if (h.item == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushstring(L, iconOf(L, h).c_str());
    }
    return 1;
}
// GetInventoryItemCount(unit, slot) (orig: 0x005E9E40): the stack's count (1 for an empty slot, as the client).
int getInventoryItemCount(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemCount("unit", slotID))"));
    lua_pushnumber(L, h.item != nullptr ? h.item->u32(uf::ITEM_FIELD_STACK_COUNT) : 1);
    return 1;
}
int getInventoryItemLink(lua_State* L) {
    return pushLink(L, held(L, inventoryArgs(L, R"(Usage: GetInventoryItemLink("unit", slotID))")));
}
int getInventoryItemID(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemID("unit", slotID))"));
    if (h.item == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, h.item->u32(uf::OBJECT_FIELD_ENTRY));
    }
    return 1;
}
// GetInventoryItemQuality(unit, slot) (orig: 0x005EA040): nil for an empty slot or an item not cached.
int getInventoryItemQuality(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemQuality("unit", slotID))"));
    if (h.stats == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, h.stats->quality);
    }
    return 1;
}
// GetInventoryItemBroken(unit, slot) (orig: 0x005E9D80): 1 at no durability left.
int getInventoryItemBroken(lua_State* L) {
    const Held h = held(L, inventoryArgs(L, R"(Usage: GetInventoryItemBroken("unit", slotID))"));
    lua::pushFlag(L, h.item != nullptr && h.item->u32(uf::ITEM_FIELD_MAXDURABILITY) != 0 &&
                         h.item->u32(uf::ITEM_FIELD_DURABILITY) == 0);
    return 1;
}
int getInventoryItemDurability(lua_State* L) {
    const int slot = intArg(L, 1, "Usage: GetInventoryItemDurability(slot)") - 1;
    if (slot < 0 || slot >= invslot::kCount) {
        return pushDurability(L, {});
    }
    return pushDurability(L, held(L, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)}));
}
// GetInventoryItemCooldown(unit, slot) (orig: 0x005E7E60): start, duration, enable; item cooldowns are not kept
// yet: none running.
int getInventoryItemCooldown(lua_State* L) {
    inventoryArgs(L, R"(Usage: GetInventoryItemCooldown("unit", slotID))");
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 1);
    return 3;
}
// IsInventoryItemLocked(slot) (orig: 0x005EA6E0).
int isInventoryItemLocked(lua_State* L) {
    const int slot = intArg(L, 1, "Usage: IsInventoryItemLocked(slot)") - 1;
    lua::pushFlag(L, slot >= 0 && slot < invslot::kCount &&
                         locked(L, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)}));
    return 1;
}

// GetMoney() (orig: 0x0060FBA0): PLAYER_FIELD_COINAGE; 0 without the player.
int getMoney(lua_State* L) {
    const GameWorld* world = worldOf(L);
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    lua_pushnumber(L, self != nullptr ? self->u32(uf::PLAYER_FIELD_COINAGE) : 0);
    return 1;
}

// --- the cursor ------------------------------------------------------------------------------------------

/// GetCursorInfo for an action (orig: 0x00515200, cases 3 and 8): "spell", book index + 1, "spell"; "macro" and the
/// macro's id (the client: its index + 1, 0x00564AB0; the UI has no macro list yet).
int pushCursorAction(lua_State* L, std::uint32_t action) {
    if ((action & 0xF0000000) == 0x40000000) {
        lua_pushstring(L, "macro");
        lua_pushnumber(L, action & 0x0FFFFFFF);
        return 2;
    }
    std::size_t index = 0;
    if (const GameWorld* world = worldOf(L); world != nullptr && world->spellBook() != nullptr) {
        const auto& spells = world->spellBook()->spells;
        const auto it = std::ranges::find(spells, action);
        index = it == spells.end() ? 0 : static_cast<std::size_t>(it - spells.begin()) + 1;
    }
    lua_pushstring(L, "spell");
    lua_pushnumber(L, static_cast<double>(index));
    lua_pushstring(L, "spell");
    return 3;
}

// CursorHasItem() (orig: 0x00515100) and GetCursorInfo() (orig: 0x00515200: "item", id, link).
int cursorHasItem(lua_State* L) {
    lua::pushFlag(L, owner(L).environment.cursor.item.has_value());
    return 1;
}
int getCursorInfo(lua_State* L) {
    if (const std::uint32_t action = owner(L).environment.cursor.action; action != 0) {
        return pushCursorAction(L, action);
    }
    const auto& cursor = owner(L).environment.cursor.item;
    const Held h = held(L, cursor);
    if (h.item == nullptr) {
        return 0;
    }
    lua_pushstring(L, "item");
    lua_pushnumber(L, h.item->u32(uf::OBJECT_FIELD_ENTRY));
    pushLink(L, h);
    return 3;
}
// ClearCursor() (orig: 0x0051A3B0): the item goes back where it was; an action picked up is dropped.
int clearCursor(lua_State* L) {
    auto& cursor = owner(L).environment.cursor;
    if (cursor.item.has_value() || cursor.action != 0) {
        cursor.item.reset();
        cursor.action = 0;
        fire(L, "CURSOR_UPDATE");
    }
    return 0;
}

/// Puts the cursor's item down at `to` (orig: 0x006DF890): between two of the player's own slots
/// CMSG_SWAP_INV_ITEM, else CMSG_SWAP_ITEM. The server moves it; the cursor is empty at once. A bind-on-equip
/// item put on (EQUIP_BIND_CONFIRM) is not asked about yet.
void drop(lua_State* L, ItemPlace to) {
    auto& cursor = owner(L).environment.cursor.item;
    GameWorld* world = worldOf(L);
    if (!cursor || world == nullptr) {
        return;
    }
    const ItemPlace from = *cursor;
    cursor.reset();
    if (from != to) {
        if (from.bag == net::kPlayerBag && to.bag == net::kPlayerBag) {
            world->swapInvItem(to.slot, from.slot);
        } else {
            world->swapItem(to.bag, to.slot, from.bag, from.slot);
        }
    }
    fire(L, "CURSOR_UPDATE");
}

/// The repair cursor's click on an item (orig: in UseContainerItem 0x005D8650 and PickupContainerItem 0x005D7FF0):
/// at a vendor that repairs, CMSG_REPAIR_ITEM for it, or game error 0x28 when its cost is more than our money. False
/// when the cursor is not the repair cursor or the vendor does not repair (the click goes on as usual).
bool repairClick(lua_State* L, const object::Object& item) {
    GameWorld* world = worldOf(L);
    const std::uint64_t vendor = owner(L).environment.merchant.vendor();
    if (!owner(L).environment.cursor.repair || !canRepair(*world, vendor)) {
        return false;
    }
    const auto* self = world->objects().find(world->player());
    if (self == nullptr || self->u32(uf::PLAYER_FIELD_COINAGE) < repairCost(*world, vendor, item)) {
        ChatLineView line;
        line.origin = ChatLineView::Origin::ChatError;
        line.notice = "ERR_NOT_ENOUGH_MONEY";
        line.noticeArgs.emplace_back();
        line.errorInChat = false;
        world->postChatLine(line);
        return true;
    }
    world->repairItem(vendor, item.guid(), false); // the ITEM_REPAIR sound is not played (no sounds yet)
    return true;
}

/// A click on a slot with the cursor (orig: PickupContainerItem 0x005D7FF0, PickupInventoryItem 0x005EA5F0): an
/// empty cursor takes the slot's item (or repairs it, with the repair cursor), a full one is put down there. The
/// bank's slots need an open bank (none yet).
void pickup(lua_State* L, std::optional<ItemPlace> place) {
    if (!place || worldOf(L) == nullptr) {
        return;
    }
    const bool bank =
        place->bag == net::kPlayerBag && place->slot >= invslot::kBankStart && place->slot < invslot::kBankBags + 7;
    if (bank) {
        return; // orig: refused while no banker is open (0x00BEB9A0)
    }
    auto& cursor = owner(L).environment.cursor.item;
    if (cursor) {
        drop(L, *place);
        return;
    }
    if (const auto* item = itemAt(*worldOf(L), *place); item != nullptr) {
        if (repairClick(L, *item)) {
            return;
        }
        cursor = place;
        fire(L, "CURSOR_UPDATE");
    }
}

int pickupContainerItem(lua_State* L) {
    pickup(L, containerArgs(L, "Usage: PickupContainerItem(index, slot)"));
    return 0;
}
int pickupInventoryItem(lua_State* L) {
    const int slot = intArg(L, 1, "Usage: PickupInventoryItem(slot)") - 1;
    if (slot >= 0 && slot < invslot::kCount) {
        pickup(L, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)});
    }
    return 0;
}
// EquipCursorItem(slot) (orig: 0x0051A3D0): the cursor's item put down in equipment slot `slot`.
int equipCursorItem(lua_State* L) {
    const int slot = intArg(L, 1, "Usage: EquipCursorItem(slot)") - 1;
    if (slot >= 0 && slot < invslot::kEquipEnd) {
        drop(L, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)});
    }
    return 0;
}
// AutoEquipCursorItem() (orig: 0x0051A680): CMSG_AUTOEQUIP_ITEM for where the cursor's item came from.
int autoEquipCursorItem(lua_State* L) {
    auto& cursor = owner(L).environment.cursor.item;
    if (cursor && worldOf(L) != nullptr) {
        worldOf(L)->autoEquipItem(cursor->bag, cursor->slot);
        cursor.reset();
        fire(L, "CURSOR_UPDATE");
    }
    return 0;
}
// UseContainerItem(bag, slot) (orig: 0x005D8650): with the repair cursor the item is repaired; with a vendor open it
// is sold (CMSG_SELL_ITEM, the whole stack; the client also locks it until the answer); an item that goes in an
// equipment slot (or bag slot) is put on (CMSG_AUTOEQUIP_ITEM). Using one (its spell, CMSG_USE_ITEM), the bank, the
// trade window and the rest are not done yet.
int useContainerItem(lua_State* L) {
    const auto place = containerArgs(L, "Usage: UseContainerItem(index, slot)");
    const Held h = held(L, place);
    if (h.item != nullptr && repairClick(L, *h.item)) {
        return 0;
    }
    if (const std::uint64_t vendor = owner(L).environment.merchant.vendor(); h.item != nullptr && vendor != 0) {
        worldOf(L)->sellItem(vendor, h.item->guid(), 0);
        return 0;
    }
    if (h.item == nullptr || h.stats == nullptr) {
        return 0;
    }
    if (h.stats->inventoryType != 0 && place.has_value()) {
        worldOf(L)->autoEquipItem(place->bag, place->slot);
    } else {
        log::info("ui: UseContainerItem: using item {} is not wired yet", h.item->u32(uf::OBJECT_FIELD_ENTRY));
    }
    return 0;
}

/// The cursor's item stored in a bag (orig: 0x006DBAE0, CMSG_AUTOSTORE_BAG_ITEM).
void store(lua_State* L, std::uint8_t dstBag) {
    auto& cursor = owner(L).environment.cursor.item;
    if (!cursor.has_value()) {
        return;
    }
    const ItemPlace from = *cursor;
    cursor.reset();
    worldOf(L)->autoStoreBagItem(from.bag, from.slot, dstBag);
    fire(L, "CURSOR_UPDATE");
}

// PutItemInBackpack() (orig: 0x005EA7F0 -> 0x005E8D30 with the player): the cursor's item into the backpack's first
// free slot, 1; nil with nothing on the cursor (the backpack button then opens the backpack).
int putItemInBackpack(lua_State* L) {
    if (!owner(L).environment.cursor.item || worldOf(L) == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    store(L, net::kPlayerBag);
    lua_pushnumber(L, 1);
    return 1;
}
// PutItemInBag(inventoryId) (orig: 0x005EA780 -> 0x005E8D30): the cursor's item into the bag in that slot, or, the
// slot being empty, put down there (a bag going on). Nothing with an empty cursor.
int putItemInBag(lua_State* L) {
    const int slot = intArg(L, 1, "Usage: PutItemInBag(slot)") - 1;
    const GameWorld* world = worldOf(L);
    if (!owner(L).environment.cursor.item || world == nullptr || slot < invslot::kBagsStart ||
        slot >= invslot::kPackStart) {
        return 0;
    }
    const ItemPlace bag{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)};
    if (itemAt(*world, bag) != nullptr) {
        store(L, bag.slot);
    } else {
        drop(L, bag);
    }
    return 0;
}

// HasKey() (orig: 0x0051AE80 -> 0x00754AC0(0x100, 0x4F)): an item of the key family (the cache's bag family 0x100)
// anywhere the player carries things - the keyring button shows then. The search's scope mask 0x4F is not fully
// read: the equipment, the bags, the backpack and the keyring are searched here.
int hasKey(lua_State* L) {
    GameWorld* world = worldOf(L);
    if (world == nullptr || world->objects().find(world->player()) == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const auto isKey = [&](ItemPlace place) {
        const auto* item = itemAt(*world, place);
        const auto* stats = item != nullptr ? world->item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
        return stats != nullptr && (stats->bagFamily & 0x100) != 0;
    };
    bool found = false;
    for (const auto& [first, last] :
         {std::pair{0, invslot::kBankStart}, std::pair{invslot::kKeyring, invslot::kKeyring + 32}}) {
        for (int slot = first; slot < last && !found; ++slot) {
            found = isKey(ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)});
        }
    }
    for (int bag = 1; bag <= 4 && !found; ++bag) {
        for (int slot = 0; slot < containerSize(*world, bag) && !found; ++slot) {
            const auto place = containerPlace(*world, bag, slot);
            found = place.has_value() && isKey(*place);
        }
    }
    lua::pushFlag(L, found);
    return 1;
}

// SpellCanTargetItem() (orig: 0x007FDD10): a cast waits for an item (g_spellPendingCast with target bits 0x4010).
// Our casts never wait for an item yet (the targeting cursor takes places and units): nil.
int spellCanTargetItem(lua_State* L) {
    lua_pushnil(L);
    return 1;
}

constexpr auto kInventoryGlobals = std::to_array<luaL_Reg>({
    {.name = "GetContainerNumSlots", .func = getContainerNumSlots},
    {.name = "GetContainerItemInfo", .func = getContainerItemInfo},
    {.name = "GetContainerItemLink", .func = getContainerItemLink},
    {.name = "GetContainerItemID", .func = getContainerItemID},
    {.name = "GetContainerNumFreeSlots", .func = getContainerNumFreeSlots},
    {.name = "GetContainerItemDurability", .func = getContainerItemDurability},
    {.name = "ContainerIDToInventoryID", .func = containerIDToInventoryID},
    {.name = "GetBagName", .func = getBagName},
    {.name = "GetContainerItemQuestInfo", .func = getContainerItemQuestInfo},
    {.name = "GetContainerItemCooldown", .func = getContainerItemCooldown},
    {.name = "SetBagPortraitTexture", .func = setBagPortraitTexture},
    {.name = "GetInventoryItemTexture", .func = getInventoryItemTexture},
    {.name = "GetInventoryItemCount", .func = getInventoryItemCount},
    {.name = "GetInventoryItemLink", .func = getInventoryItemLink},
    {.name = "GetInventoryItemID", .func = getInventoryItemID},
    {.name = "GetInventoryItemQuality", .func = getInventoryItemQuality},
    {.name = "GetInventoryItemBroken", .func = getInventoryItemBroken},
    {.name = "GetInventoryItemDurability", .func = getInventoryItemDurability},
    {.name = "IsInventoryItemLocked", .func = isInventoryItemLocked},
    {.name = "GetInventoryItemCooldown", .func = getInventoryItemCooldown},
    {.name = "GetMoney", .func = getMoney},
    {.name = "CursorHasItem", .func = cursorHasItem},
    {.name = "GetCursorInfo", .func = getCursorInfo},
    {.name = "ClearCursor", .func = clearCursor},
    {.name = "PickupContainerItem", .func = pickupContainerItem},
    {.name = "PickupInventoryItem", .func = pickupInventoryItem},
    {.name = "EquipCursorItem", .func = equipCursorItem},
    {.name = "AutoEquipCursorItem", .func = autoEquipCursorItem},
    {.name = "UseContainerItem", .func = useContainerItem},
    {.name = "PutItemInBackpack", .func = putItemInBackpack},
    {.name = "PutItemInBag", .func = putItemInBag},
    {.name = "SpellCanTargetItem", .func = spellCanTargetItem},
    {.name = "HasKey", .func = hasKey},
});

} // namespace

void FrameScript::registerInventoryApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kInventoryGlobals); }

} // namespace ow::ui
