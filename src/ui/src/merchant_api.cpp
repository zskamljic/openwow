/// @file merchant_api.cpp
/// The vendor functions MerchantFrame calls (T-0336; the registration table 0x00ACED00), over
/// FrameScript::Environment::merchant (merchant_frame.hpp). docs/re/merchant.md.

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/merchant_frame.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>

namespace ow::ui {

namespace {

using lua::owner;
namespace uf = net::uf;
namespace schema = db::schema;

MerchantFrame& merchantOf(lua_State* L) { return owner(L).environment.merchant; }
GameWorld* worldOf(lua_State* L) { return owner(L).environment.world; }

const object::Object* playerOf(lua_State* L) {
    const GameWorld* world = worldOf(L);
    return world != nullptr ? world->objects().find(world->player()) : nullptr;
}

void fire(lua_State* L, const std::vector<MerchantFrame::Event>& events) {
    auto& script = owner(L);
    for (const auto& e : events) {
        script.fireEvent(e.name, std::span<const EventArg>(e.args));
    }
}

void pushString(lua_State* L, const std::string& s) { lua_pushlstring(L, s.data(), s.size()); }

std::string iconPath(const GameWorld& world, std::uint32_t displayId) {
    return std::format("Interface\\Icons\\{}", world.itemIcon(displayId));
}

/// The ItemExtendedCost row of `id` (the client's 0x00AD3E10 bounds and null rows: none).
std::optional<db::RecordView> extendedCost(const GameWorld& world, std::uint32_t id) {
    const db::Database* db = world.database();
    const auto costs = db != nullptr ? db->table<schema::ItemExtendedCost>() : std::unexpected(std::string());
    return costs ? costs->get().find(id) : std::nullopt;
}

/// The row's arena rating requirement holds (GetMerchantItemInfo's test; 0x005A37B0 compares the team's rating for
/// the bracket, and openwow has no arena teams yet: a requirement is never met).
bool ratingMet(const std::optional<db::RecordView>& cost) {
    return !cost || cost->getUInt32(schema::ItemExtendedCost::kArenaRating) == 0;
}

std::string linkOf(lua_State* L, const net::ItemStats& stats, std::uint32_t entry) {
    const auto* self = playerOf(L);
    return itemLink(stats, entry, 0, 0, 0, self != nullptr ? self->u32(uf::UNIT_FIELD_LEVEL) : 0);
}

// GetMerchantNumItems() (orig: 0x005841D0).
int getMerchantNumItems(lua_State* L) {
    lua_pushnumber(L, merchantOf(L).itemCount());
    return 1;
}

// GetMerchantItemInfo(index) (orig: 0x00584E10): name, texture, price, quantity, numAvailable (-1: no limit),
// isUsable, extendedCost. A row with no item: nil, nil, 0, 1, 0, 1, nil.
int getMerchantItemInfo(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetMerchantItemInfo(index)") - 1;
    auto& merchant = merchantOf(L);
    const auto* row = merchant.item(index);
    const GameWorld* world = worldOf(L);
    if (row == nullptr || world == nullptr) {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 1);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 1);
        lua_pushnil(L);
        return 7;
    }
    const auto* stats = merchant.lookup(*world, row->item);
    if (stats != nullptr) {
        pushString(L, stats->name);
    } else {
        lua_pushnil(L);
    }
    pushString(L, iconPath(*world, row->displayId));
    lua_pushnumber(L, row->price);
    lua_pushnumber(L, row->buyCount);
    lua_pushnumber(L, static_cast<std::int32_t>(row->stock));
    // isUsable: the arena rating, and the item's own rules (0x006DC3F0; openwow has none yet: every item is).
    const auto cost = extendedCost(*world, row->extendedCost);
    lua::pushFlag(L, ratingMet(cost));
    lua::pushFlag(L, cost.has_value());
    return 7;
}

// GetMerchantItemCostInfo(index) (orig: 0x005846E0): honor, arena points, how many items it costs.
int getMerchantItemCostInfo(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetMerchantItemCostInfo(index)") - 1;
    const auto* row = merchantOf(L).item(index);
    const GameWorld* world = worldOf(L);
    const auto cost = row != nullptr && world != nullptr ? extendedCost(*world, row->extendedCost) : std::nullopt;
    if (!cost) {
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        return 3;
    }
    lua_pushnumber(L, cost->getInt32(schema::ItemExtendedCost::kHonor));
    lua_pushnumber(L, cost->getInt32(schema::ItemExtendedCost::kArenaPoints));
    int items = 0;
    for (std::uint32_t i = 0; i < 5; ++i) {
        items += cost->getUInt32(schema::ItemExtendedCost::kItem0 + (4 * i)) != 0 ? 1 : 0;
    }
    lua_pushnumber(L, items);
    return 3;
}

// GetMerchantItemCostItem(index, itemIndex) (orig: 0x00584820): texture, count, link of the itemIndex-th item the
// row costs; nil, count while the item is not cached; nil, 0 for none.
int getMerchantItemCostItem(lua_State* L) {
    constexpr const char* kUsage = "Usage: GetMerchantItemCostItem(index, itemIndex)";
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "{}", kUsage);
    }
    const int index = lua::truncatedArg(L, 1, kUsage) - 1;
    const int wanted = lua::truncatedArg(L, 2, kUsage) - 1;
    const auto* row = merchantOf(L).item(index);
    const GameWorld* world = worldOf(L);
    const auto cost = row != nullptr && world != nullptr ? extendedCost(*world, row->extendedCost) : std::nullopt;
    int seen = 0;
    for (std::uint32_t i = 0; cost && i < 5; ++i) {
        const std::uint32_t entry = cost->getUInt32(schema::ItemExtendedCost::kItem0 + (4 * i));
        if (entry == 0) {
            continue;
        }
        if (seen++ != wanted) {
            continue;
        }
        const auto count = cost->getInt32(schema::ItemExtendedCost::kItemCount0 + (4 * i));
        const auto* stats = world->item(entry);
        if (stats == nullptr) {
            lua_pushnil(L);
            lua_pushnumber(L, count);
            return 2;
        }
        pushString(L, iconPath(*world, stats->displayId));
        lua_pushnumber(L, count);
        pushString(L, linkOf(L, *stats, entry));
        return 3;
    }
    lua_pushnil(L);
    lua_pushnumber(L, 0);
    return 2;
}

// GetMerchantItemLink(index) (orig: 0x00584200): nothing without the item cached.
int getMerchantItemLink(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetMerchantItemLink(index)") - 1;
    const auto* row = merchantOf(L).item(index);
    const auto* stats = row != nullptr && worldOf(L) != nullptr ? worldOf(L)->item(row->item) : nullptr;
    if (stats == nullptr) {
        return 0;
    }
    pushString(L, linkOf(L, *stats, row->item));
    return 1;
}

// GetMerchantItemMaxStack(index) (orig: 0x005842D0): the item's stack size for a row sold one at a time, else 1.
int getMerchantItemMaxStack(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetMerchantItemMaxStack(index)") - 1;
    const auto* row = merchantOf(L).item(index);
    const auto* stats = row != nullptr && static_cast<std::int32_t>(row->buyCount) < 2 && worldOf(L) != nullptr
                            ? worldOf(L)->item(row->item)
                            : nullptr;
    lua_pushnumber(L, stats != nullptr ? stats->stackable : 1);
    return 1;
}

/// The buyback slot (1-based) as an inventory slot, 0 for none (0x00BF90F8).
int buybackSlot(lua_State* L, int slot) {
    const auto& list = merchantOf(L).buyback();
    const auto i = static_cast<std::size_t>(slot - 1);
    return slot >= 1 && i < list.size() ? list[i] : 0;
}

const object::Object* buybackItem(lua_State* L, int inventorySlot) {
    const GameWorld* world = worldOf(L);
    if (world == nullptr || inventorySlot == 0) {
        return nullptr;
    }
    return itemAt(*world, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(inventorySlot)});
}

// GetBuybackItemInfo(slot) (orig: 0x00585070): name, texture, price, quantity, numAvailable (0), isUsable.
int getBuybackItemInfo(lua_State* L) {
    const int slot = buybackSlot(L, lua::truncatedArg(L, 1, "Usage: GetBuybackItemInfo(slot)"));
    const auto* item = buybackItem(L, slot);
    const auto* stats = item != nullptr ? worldOf(L)->item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
    const auto* self = playerOf(L);
    if (stats == nullptr || self == nullptr) {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 1);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 1);
        return 6;
    }
    pushString(L, stats->name);
    pushString(L, iconPath(*worldOf(L), stats->displayId));
    const auto price = self->u32(
        static_cast<std::uint16_t>(uf::PLAYER_FIELD_BUYBACK_PRICE_1 + slot - MerchantFrame::kFirstBuybackSlot));
    lua_pushnumber(L, price);
    lua_pushnumber(L, item->u32(uf::ITEM_FIELD_STACK_COUNT));
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 1); // isUsable (0x006DC3F0; every item is, see GetMerchantItemInfo)
    return 6;
}

// GetBuybackItemLink(slot) (orig: 0x005852C0).
int getBuybackItemLink(lua_State* L) {
    const int slot = buybackSlot(L, lua::truncatedArg(L, 1, "Usage: GetBuybackItemLink(slot)"));
    const auto* item = buybackItem(L, slot);
    const auto* stats = item != nullptr ? worldOf(L)->item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
    if (stats == nullptr) {
        return 0;
    }
    pushString(L, linkOf(L, *stats, item->u32(uf::OBJECT_FIELD_ENTRY)));
    return 1;
}

// GetNumBuybackItems() (orig: 0x005843F0): 0 with no vendor.
int getNumBuybackItems(lua_State* L) {
    const auto& merchant = merchantOf(L);
    lua_pushnumber(L, merchant.vendor() != 0 ? static_cast<double>(merchant.buyback().size()) : 0.0);
    return 1;
}

// BuyMerchantItem(index[, quantity]) (orig: 0x005854C0): CMSG_BUY_ITEM for that many purchases (1..255).
int buyMerchantItem(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: BuyMerchantItem(index)") - 1;
    if (playerOf(L) == nullptr) {
        return 0;
    }
    owner(L).environment.cursor.item.reset(); // 0x00519280(1, 1): the cursor is cleared first
    int count = 1;
    if (lua_isnumber(L, 2) != 0 && static_cast<int>(lua_tonumber(L, 2)) > 0) {
        count = std::min(static_cast<int>(lua_tonumber(L, 2)), 255);
    }
    const auto& merchant = merchantOf(L);
    if (const auto* row = merchant.item(index); row != nullptr) {
        worldOf(L)->buyItem(merchant.vendor(), row->item, row->slot, static_cast<std::uint32_t>(count));
    }
    return 0;
}

// BuybackItem(slot) (orig: 0x005855C0): CMSG_BUYBACK_ITEM with the inventory slot.
int buybackItemLua(lua_State* L) {
    const int arg = lua::truncatedArg(L, 1, "Usage: BuybackItem(slot)");
    const std::uint64_t vendor = merchantOf(L).vendor();
    const int slot = buybackSlot(L, arg);
    if (vendor != 0 && playerOf(L) != nullptr && buybackItem(L, slot) != nullptr) {
        worldOf(L)->buybackItem(vendor, static_cast<std::uint32_t>(slot));
    }
    return 0;
}

// PickupMerchantItem(index) (orig: 0x005853A0): with an item on the cursor, it is sold (CMSG_SELL_ITEM, the whole
// stack) and the cursor cleared. An empty cursor would take the vendor's item (cursor type 5, bought where it is
// put down): not done yet.
int pickupMerchantItem(lua_State* L) {
    auto& cursor = owner(L).environment.cursor;
    GameWorld* world = worldOf(L);
    if (world == nullptr || playerOf(L) == nullptr) {
        return 0;
    }
    if (!cursor.item) {
        log::info("ui: PickupMerchantItem: a vendor's item on the cursor is not done yet");
        return 0;
    }
    if (const auto* item = itemAt(*world, *cursor.item); item != nullptr) {
        world->sellItem(merchantOf(L).vendor(), item->guid(), 0);
    }
    cursor.item.reset();
    owner(L).fireEvent("CURSOR_UPDATE");
    return 0;
}

// CloseMerchant() (orig: 0x005846D0 -> 0x00584600).
int closeMerchant(lua_State* L) {
    if (GameWorld* world = worldOf(L); world != nullptr) {
        fire(L, merchantOf(L).close(*world));
    }
    return 0;
}

// CanMerchantRepair() (orig: 0x005849F0).
int canMerchantRepair(lua_State* L) {
    lua::pushFlag(L, worldOf(L) != nullptr && canRepair(*worldOf(L), merchantOf(L).vendor()));
    return 1;
}

/// The items GetRepairAllCost and RepairAllItems walk (0x00585990): the equipment (0..18), the backpack (23..38)
/// and the four bags' contents.
template <class F> void forEachCarried(const GameWorld& world, const F& f) {
    for (int slot = 0; slot < invslot::kPackStart + 16; ++slot) {
        if (slot >= invslot::kEquipEnd && slot < invslot::kPackStart) {
            continue;
        }
        if (const auto* item = itemAt(world, {.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)})) {
            f(*item);
        }
    }
    for (int bag = 1; bag <= 4; ++bag) {
        const int size = containerSize(world, bag);
        for (int slot = 0; slot < size; ++slot) {
            if (const auto place = containerPlace(world, bag, slot)) {
                if (const auto* item = itemAt(world, *place)) {
                    f(*item);
                }
            }
        }
    }
}

// GetRepairAllCost() (orig: 0x00585990): the cost and whether anything needs a repair.
int getRepairAllCost(lua_State* L) {
    const GameWorld* world = worldOf(L);
    const std::uint64_t vendor = merchantOf(L).vendor();
    if (world == nullptr || !canRepair(*world, vendor) || playerOf(L) == nullptr) {
        lua_pushnumber(L, 0); // the client pushes one value here
        return 1;
    }
    std::uint32_t cost = 0;
    bool needed = false;
    forEachCarried(*world, [&](const object::Object& item) {
        if (repairable(item)) {
            cost += repairCost(*world, vendor, item);
            needed = needed || item.u32(uf::ITEM_FIELD_DURABILITY) < item.u32(uf::ITEM_FIELD_MAXDURABILITY);
        }
    });
    lua_pushnumber(L, cost);
    lua::pushFlag(L, needed);
    return 2;
}

// RepairAllItems([guildBank]) (orig: 0x00585C90): CMSG_REPAIR_ITEM with item 0; paying ourselves, not enough money
// is game error 0x28 and nothing is sent.
int repairAllItems(lua_State* L) {
    GameWorld* world = worldOf(L);
    const std::uint64_t vendor = merchantOf(L).vendor();
    const auto* self = playerOf(L);
    if (world == nullptr || self == nullptr || !canRepair(*world, vendor)) {
        return 0;
    }
    const bool guildBank = lua_toboolean(L, 1) != 0;
    std::uint32_t cost = 0;
    forEachCarried(*world, [&](const object::Object& item) {
        if (repairable(item)) {
            cost += repairCost(*world, vendor, item);
        }
    });
    if (!guildBank && self->u32(uf::PLAYER_FIELD_COINAGE) < cost) {
        ChatLineView line;
        line.origin = ChatLineView::Origin::ChatError;
        line.notice = "ERR_NOT_ENOUGH_MONEY";
        line.noticeArgs.emplace_back();
        line.errorInChat = false;
        world->postChatLine(line);
        return 0;
    }
    world->repairItem(vendor, 0, guildBank);
    return 0;
}

// ShowRepairCursor() (orig: 0x00584A60): at a vendor that repairs, the cursor is cleared and turns into the repair
// cursor (mode 0x11). HideRepairCursor() (orig: 0x00584390) turns it back. InRepairMode() (orig: 0x005843B0).
int showRepairCursor(lua_State* L) {
    auto& cursor = owner(L).environment.cursor;
    if (worldOf(L) != nullptr && canRepair(*worldOf(L), merchantOf(L).vendor())) {
        cursor.item.reset();
        cursor.action = 0;
        cursor.repair = true;
    }
    return 0;
}

int hideRepairCursor(lua_State* L) {
    owner(L).environment.cursor.repair = false;
    return 0;
}

int inRepairMode(lua_State* L) {
    lua::pushFlag(L, owner(L).environment.cursor.repair);
    return 1;
}

constexpr auto kMerchantGlobals = std::to_array<luaL_Reg>({
    {.name = "GetMerchantNumItems", .func = getMerchantNumItems},
    {.name = "GetMerchantItemInfo", .func = getMerchantItemInfo},
    {.name = "GetMerchantItemCostInfo", .func = getMerchantItemCostInfo},
    {.name = "GetMerchantItemCostItem", .func = getMerchantItemCostItem},
    {.name = "GetMerchantItemLink", .func = getMerchantItemLink},
    {.name = "GetMerchantItemMaxStack", .func = getMerchantItemMaxStack},
    {.name = "GetBuybackItemInfo", .func = getBuybackItemInfo},
    {.name = "GetBuybackItemLink", .func = getBuybackItemLink},
    {.name = "GetNumBuybackItems", .func = getNumBuybackItems},
    {.name = "BuyMerchantItem", .func = buyMerchantItem},
    {.name = "BuybackItem", .func = buybackItemLua},
    {.name = "PickupMerchantItem", .func = pickupMerchantItem},
    {.name = "CloseMerchant", .func = closeMerchant},
    {.name = "CanMerchantRepair", .func = canMerchantRepair},
    {.name = "GetRepairAllCost", .func = getRepairAllCost},
    {.name = "RepairAllItems", .func = repairAllItems},
    {.name = "ShowRepairCursor", .func = showRepairCursor},
    {.name = "HideRepairCursor", .func = hideRepairCursor},
    {.name = "InRepairMode", .func = inRepairMode},
    // CanGuildBankRepair (orig: 0x005CC200, the guild table 0x00AD0840): 1 for a guild rank with the repair right
    // (0x40000 in the rank table 0x00C21E60); openwow keeps no guild ranks yet: nil, as without a guild.
    {.name = "CanGuildBankRepair", .func = lua::returnNil},
    // The sell cursors (0x005856D0, 0x00585890) only choose the cursor's picture, which openwow does not draw yet.
    {.name = "ShowMerchantSellCursor", .func = lua::accept},
    {.name = "ShowBuybackSellCursor", .func = lua::accept},
});

} // namespace

void FrameScript::registerMerchantApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kMerchantGlobals); }

} // namespace ow::ui
