/// @file loot_api.cpp
/// The loot functions LootFrame calls (T-0331), over FrameScript::Environment::loot (loot_frame.hpp) and the
/// world's item cache. docs/re/ui.md "Loot".

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cmath>
#include <format>
#include <string>
#include <string_view>

namespace ow::ui {

namespace {

using lua::owner;

/// The slot argument as the client reads it (lua_isnumber, then rounded), 0-based; raises `usage` otherwise.
int slotArg(lua_State* L, const char* usage) {
    if (lua_isnumber(L, 1) == 0) {
        lua::raise(L, "{}", usage);
    }
    return static_cast<int>(std::lround(lua_tonumber(L, 1))) - 1;
}

void fire(lua_State* L, const std::vector<LootFrame::Event>& events) {
    auto& script = owner(L);
    for (const auto& e : events) {
        if (e.arg.empty()) {
            script.fireEvent(e.name);
        } else {
            script.fireEvent(e.name, std::span(&e.arg, 1));
        }
    }
}

/// The coin icon for an amount of copper (orig: 0x007E7CC0).
const char* coinIcon(std::int64_t copper) {
    struct Step {
        std::int64_t below;
        const char* icon;
    };
    constexpr std::array kSteps{
        Step{.below = 10, .icon = "INV_Misc_Coin_05"},     Step{.below = 100, .icon = "INV_Misc_Coin_06"},
        Step{.below = 1000, .icon = "INV_Misc_Coin_03"},   Step{.below = 10000, .icon = "INV_Misc_Coin_04"},
        Step{.below = 100000, .icon = "INV_Misc_Coin_01"},
    };
    for (const auto& step : kSteps) {
        if (copper < step.below) {
            return step.icon;
        }
    }
    return "INV_Misc_Coin_02";
}

/// The money's text (orig: 0x007E7D80 with "\n"): GOLD_AMOUNT, SILVER_AMOUNT, COPPER_AMOUNT (global strings,
/// "%d Gold") for each non-zero part, gold first.
std::string moneyText(lua_State* L, std::int64_t copper) {
    const std::array parts{
        std::pair<const char*, std::int64_t>{"GOLD_AMOUNT", copper / 10000},
        std::pair<const char*, std::int64_t>{"SILVER_AMOUNT", copper / 100 % 100},
        std::pair<const char*, std::int64_t>{"COPPER_AMOUNT", copper % 100},
    };
    std::string text;
    for (const auto& [global, amount] : parts) {
        if (amount == 0) {
            continue;
        }
        lua_getglobal(L, global);
        const char* format = lua_tostring(L, -1);
        std::string part = format != nullptr ? format : "%d";
        lua_pop(L, 1);
        if (const auto at = part.find("%d"); at != std::string::npos) {
            part.replace(at, 2, std::to_string(amount));
        }
        if (!text.empty()) {
            text += '\n';
        }
        text += part;
    }
    return text;
}

GameWorld* worldOf(lua_State* L) { return owner(L).environment.world; }

// GetNumLootItems() (orig: 0x00588540 -> 0x00588190).
int getNumLootItems(lua_State* L) {
    lua_pushnumber(L, owner(L).environment.loot.count());
    return 1;
}

// GetLootSlotInfo(slot) (orig: 0x00588570): texture, name, quantity, quality, locked. The money row: the coin icon
// for the amount and its text (nothing once taken); an item: its ItemDisplayInfo icon, its cached name, count and
// quality (-1 while the cache lacks it), and 1 for a locked row (slot type 3). The client's name also carries
// the random property's suffix ("of the Bear"; ItemRandomProperties, not read yet).
int getLootSlotInfo(lua_State* L) {
    const int index = slotArg(L, "Usage: GetLootSlotInfo(slot)");
    const LootFrame& loot = owner(L).environment.loot;
    const GameWorld* world = worldOf(L);
    bool isMoney = false;
    const LootFrame::Row* row = loot.row(index, &isMoney);
    if (isMoney) {
        if (loot.money() < 0) {
            lua_pushnil(L);
        } else {
            lua_pushstring(L, std::format("Interface\\Icons\\{}", coinIcon(loot.money())).c_str());
        }
        lua_pushstring(L, loot.money() > 0 ? moneyText(L, loot.money()).c_str() : "");
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        lua_pushnil(L);
        return 5;
    }
    const net::ItemStats* item =
        row != nullptr && row->itemId != 0 && world != nullptr ? world->item(row->itemId) : nullptr;
    if (row != nullptr && row->itemId != 0 && world != nullptr) {
        lua_pushstring(L, std::format("Interface\\Icons\\{}", world->itemIcon(row->displayId)).c_str());
    } else {
        lua_pushnil(L);
    }
    lua_pushstring(L, item != nullptr ? item->name.c_str() : "");
    lua_pushnumber(L, row != nullptr ? row->count : 0);
    if (row == nullptr) {
        lua_pushnumber(L, 0);
    } else {
        lua_pushnumber(L, item != nullptr ? static_cast<double>(item->quality) : -1.0);
    }
    if (row != nullptr && row->type == 3) {
        lua_pushnumber(L, 1);
    } else {
        lua_pushnil(L);
    }
    return 5;
}

// GetLootSlotLink(slot) (orig: 0x005886D0 -> 0x0061E290): "|cff..|Hitem:id:0:0:0:0:0:property:suffix:level|h[name]|h|r"
// in the quality's colour (0x00AD2A84; past 7 white); nil for the money, an empty row or an item not cached.
int getLootSlotLink(lua_State* L) {
    const int index = slotArg(L, "Usage: GetLootSlotLink(slot)");
    const GameWorld* world = worldOf(L);
    bool isMoney = false;
    const LootFrame::Row* row = owner(L).environment.loot.row(index, &isMoney);
    const net::ItemStats* item =
        row != nullptr && row->itemId != 0 && world != nullptr ? world->item(row->itemId) : nullptr;
    if (item == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    std::uint32_t level = 0;
    if (const auto* self = world->objects().find(world->player())) {
        level = self->u32(net::uf::UNIT_FIELD_LEVEL);
    }
    const auto quality = item->quality < kItemQualityEscapes.size() ? item->quality : 1;
    const std::string link = std::format("{}|Hitem:{}:0:0:0:0:0:{}:{}:{}|h[{}]|h|r", kItemQualityEscapes[quality],
                                         row->itemId, static_cast<std::int32_t>(row->randomPropertyId),
                                         static_cast<std::int32_t>(row->randomSuffix), level, item->name);
    lua_pushlstring(L, link.data(), link.size());
    return 1;
}

// LootSlotIsItem(slot) (orig: 0x00588750) and LootSlotIsCoin(slot) (orig: 0x00588810): 1 or nil.
int lootSlotIsItem(lua_State* L) {
    const LootFrame::Row* row = owner(L).environment.loot.row(slotArg(L, "Usage: LootSlotIsItem(slot)"));
    lua::pushFlag(L, row != nullptr && row->itemId != 0);
    return 1;
}
int lootSlotIsCoin(lua_State* L) {
    const int index = slotArg(L, "Usage: LootSlotIsCoin(slot)");
    const LootFrame& loot = owner(L).environment.loot;
    lua::pushFlag(L, loot.open() && loot.money() > 0 && index == 0);
    return 1;
}

// LootSlot(slot) (orig: 0x00589520 -> LootFrame_LootSlot 0x00589140) and ConfirmLootSlot(slot) (orig: 0x00589590,
// whose usage text says LootSlot too).
int lootSlot(lua_State* L) {
    const int index = slotArg(L, "Usage: LootSlot(slot)");
    if (GameWorld* world = worldOf(L)) {
        fire(L, owner(L).environment.loot.take(*world, index));
    }
    return 0;
}
int confirmLootSlot(lua_State* L) {
    const int index = slotArg(L, "Usage: LootSlot(slot)");
    if (GameWorld* world = worldOf(L)) {
        owner(L).environment.loot.confirm(*world, index);
    }
    return 0;
}

// CloseLoot([errorCode]) (orig: 0x005888B0 -> LootFrame_Close(1, 0, error)): released and LOOT_CLOSED. The error
// (0x90, "You are too far away") is not shown yet.
int closeLoot(lua_State* L) {
    if (GameWorld* world = worldOf(L)) {
        log::debug("ui: CloseLoot()");
        fire(L, owner(L).environment.loot.close(*world));
    }
    return 0;
}

// IsFishingLoot() (orig: 0x005888E0): the window's loot type is 3.
int isFishingLoot(lua_State* L) {
    lua::pushFlag(L, owner(L).environment.loot.open() && owner(L).environment.loot.type() == 3);
    return 1;
}

constexpr auto kLootGlobals = std::to_array<luaL_Reg>({
    {.name = "GetNumLootItems", .func = getNumLootItems},
    {.name = "GetLootSlotInfo", .func = getLootSlotInfo},
    {.name = "GetLootSlotLink", .func = getLootSlotLink},
    {.name = "LootSlotIsItem", .func = lootSlotIsItem},
    {.name = "LootSlotIsCoin", .func = lootSlotIsCoin},
    {.name = "LootSlot", .func = lootSlot},
    {.name = "ConfirmLootSlot", .func = confirmLootSlot},
    {.name = "CloseLoot", .func = closeLoot},
    {.name = "IsFishingLoot", .func = isFishingLoot},
});

} // namespace

void FrameScript::registerLootApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kLootGlobals); }

} // namespace ow::ui
