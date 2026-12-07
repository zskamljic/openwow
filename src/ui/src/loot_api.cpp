/// @file loot_api.cpp
/// The loot functions LootFrame calls (T-0331), over FrameScript::Environment::loot (loot_frame.hpp) and the
/// world's item cache. docs/re/ui.md "Loot".

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cmath>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace ow::ui {

namespace {

using lua::owner;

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

/// An item's name as the client builds it (orig: 0x00706D70): the cached base name, joined with the random
/// property's (or, for a negative id, the random suffix's) name by ITEM_SUFFIX_TEMPLATE ("%s %s").
std::string itemName(lua_State* L, const GameWorld& world, const net::ItemStats& item, std::uint32_t propertyId,
                     std::uint32_t suffixId) {
    const std::string_view suffix = world.itemRandomSuffix(propertyId, suffixId);
    if (suffix.empty()) {
        return item.name;
    }
    return fillFormat(owner(L).globalText("ITEM_SUFFIX_TEMPLATE"), std::array{item.name, std::string(suffix)});
}

/// A kind-2 game error (orig: GameError_Show 0x005216F0 -> FrameScript_SignalEvent(0xBB, ..)): the GlobalStrings
/// value, as the one argument of UI_ERROR_MESSAGE.
void showGameError(lua_State* L, std::string_view key) {
    owner(L).fireEvent("UI_ERROR_MESSAGE", std::array<EventArg, 1>{owner(L).globalText(key)});
}

// GetNumLootItems() (orig: 0x00588540 -> 0x00588190).
int getNumLootItems(lua_State* L) {
    lua_pushnumber(L, owner(L).environment().loot.count());
    return 1;
}

// GetLootSlotInfo(slot) (orig: 0x00588570 -> LootFrame_GetSlotName 0x00588430): texture, name, quantity, quality,
// locked. The money row: the coin icon for the amount and its text (nothing once taken); an item: its
// ItemDisplayInfo icon, its name with the random property's suffix ("of the Bear"), count and quality (-1 while
// the cache lacks it), and 1 for a locked row (slot type 3).
int getLootSlotInfo(lua_State* L) {
    const int index = lua::slotArg(L, 1, "Usage: GetLootSlotInfo(slot)");
    const LootFrame& loot = owner(L).environment().loot;
    const GameWorld* world = lua::worldOf(L);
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
    if (item != nullptr && row != nullptr && world != nullptr) {
        const std::string name = itemName(L, *world, *item, row->randomPropertyId, row->randomSuffix);
        lua_pushlstring(L, name.data(), name.size());
    } else {
        lua_pushstring(L, "");
    }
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
    const int index = lua::slotArg(L, 1, "Usage: GetLootSlotLink(slot)");
    const GameWorld* world = lua::worldOf(L);
    bool isMoney = false;
    const LootFrame::Row* row = owner(L).environment().loot.row(index, &isMoney);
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
    const std::string name = itemName(L, *world, *item, row->randomPropertyId, row->randomSuffix);
    const std::string link = itemLink(*item, row->itemId, 0, static_cast<std::int32_t>(row->randomPropertyId),
                                      static_cast<std::int32_t>(row->randomSuffix), level, name);
    lua_pushlstring(L, link.data(), link.size());
    return 1;
}

// LootSlotIsItem(slot) (orig: 0x00588750) and LootSlotIsCoin(slot) (orig: 0x00588810): 1 or nil.
int lootSlotIsItem(lua_State* L) {
    const LootFrame::Row* row = owner(L).environment().loot.row(lua::slotArg(L, 1, "Usage: LootSlotIsItem(slot)"));
    lua::pushFlag(L, row != nullptr && row->itemId != 0);
    return 1;
}
int lootSlotIsCoin(lua_State* L) {
    const int index = lua::slotArg(L, 1, "Usage: LootSlotIsCoin(slot)");
    const LootFrame& loot = owner(L).environment().loot;
    lua::pushFlag(L, loot.open() && loot.money() > 0 && index == 0);
    return 1;
}

// LootSlot(slot) (orig: 0x00589520 -> LootFrame_LootSlot 0x00589140) and ConfirmLootSlot(slot) (orig: 0x00589590,
// whose usage text says LootSlot too).
int lootSlot(lua_State* L) {
    const int index = lua::slotArg(L, 1, "Usage: LootSlot(slot)");
    GameWorld* world = lua::worldOf(L);
    // orig: LootFrame_LootSlot 0x00589140 - the game errors come before anything is sent (and only with a player).
    const LootFrame::Row* row = world != nullptr ? owner(L).environment().loot.row(index) : nullptr;
    if (row != nullptr && row->itemId != 0) {
        if (row->type == 1) { // ERR_LOOT_ROLL_PENDING (0x1BB)
            showGameError(L, "ERR_LOOT_ROLL_PENDING");
            return 0;
        }
        if (row->type == 3) { // ERR_LOOT_CANT_LOOT_THAT (0x252)
            showGameError(L, "ERR_LOOT_CANT_LOOT_THAT");
            return 0;
        }
    }
    if (world != nullptr) {
        lua::fireEvents(L, owner(L).environment().loot.take(*world, index));
    }
    return 0;
}
int confirmLootSlot(lua_State* L) {
    const int index = lua::slotArg(L, 1, "Usage: LootSlot(slot)");
    if (GameWorld* world = lua::worldOf(L)) {
        owner(L).environment().loot.confirm(*world, index);
    }
    return 0;
}

// CloseLoot([errorCode]) (orig: 0x005888B0 -> LootFrame_Close(1, 0, error)): released and LOOT_CLOSED. A true
// errorCode shows ERR_LOOT_NO_UI (0x90, "You can't loot right now.") while a window is open.
int closeLoot(lua_State* L) {
    const bool showError = lua::flagArg(L, 1);
    if (GameWorld* world = lua::worldOf(L)) {
        log::debug("ui: CloseLoot()");
        if (showError && owner(L).environment().loot.open()) {
            showGameError(L, "ERR_LOOT_NO_UI");
        }
        lua::fireEvents(L, owner(L).environment().loot.close(*world));
    }
    return 0;
}

// IsFishingLoot() (orig: 0x005888E0): the window's loot type is 3.
int isFishingLoot(lua_State* L) {
    lua::pushFlag(L, owner(L).environment().loot.open() && owner(L).environment().loot.type() == 3);
    return 1;
}

// --- group loot (T-0338; docs/protocol/loot.md "Group loot") -------------------------------------------------

constexpr std::uint32_t kItemFlag2NeedRollDisabled = 0x100; // flags2 (+0x1C) bit 8, AzerothCore's name

/// Why a roll type is not offered (orig: 0x006FA7A0, the LOOT_ROLL_INELIGIBLE_REASONn numbers; 0 when it is).
/// Need: 2 when the player could not carry another (0x00754DD0: maxCount +0x58 against what is carried plus the
/// roll's count), else 5 for an item with need rolls disabled, else 1. Greed: 2. Disenchant: 3 for an item that cannot
/// be disenchanted (required skill -1), else 4. The client works them out when the item is cached; here when asked.
/// Not done: 0x00754DD0's ItemLimitCategory half (+0x1EC, the category's quantity against the carried items of it),
/// and its carried count also includes the bank (flags 0x4F) where GameWorld::itemCount may not.
std::array<int, 3> rollReasons(const GameWorld& world, const GameWorld::LootRollView& roll,
                               const net::ItemStats& item) {
    std::array<int, 3> reasons{};
    if ((roll.voteMask & 2) == 0) {
        const auto carried = static_cast<std::int64_t>(world.itemCount(roll.itemId)) + roll.count;
        const bool canCarry = item.maxCount == 0 || carried <= item.maxCount;
        if (!canCarry) {
            reasons[0] = 2;
        } else {
            reasons[0] = (item.flags2 & kItemFlag2NeedRollDisabled) != 0 ? 5 : 1;
        }
    }
    reasons[1] = (roll.voteMask & 4) != 0 ? 0 : 2;
    if ((roll.voteMask & 8) == 0) {
        reasons[2] = static_cast<std::int32_t>(item.requiredDisenchantSkill) >= 0 ? 4 : 3;
    }
    return reasons;
}

// GetLootRollItemInfo(id) (orig: 0x005889D0): texture, name, count, quality, bindOnPickUp, canNeed, canGreed,
// canDisenchant, the three reasons and the disenchanting skill it needs; nothing for an unknown roll or an item the
// cache lacks. Like the roll link, the name carries the random property's suffix (0x00706D70).
int getLootRollItemInfo(lua_State* L) {
    const int id = lua::truncatedArg(L, 1, "Usage: GetLootRollItemInfo(id)");
    const GameWorld* world = lua::worldOf(L);
    const auto roll = world != nullptr ? world->lootRoll(id) : std::nullopt;
    if (!roll) {
        return 0;
    }
    const net::ItemStats* item = world->item(roll->itemId);
    if (item == nullptr) {
        return 0;
    }
    lua_pushstring(L, std::format("Interface\\Icons\\{}", world->itemIcon(item->displayId)).c_str());
    const std::string name = itemName(L, *world, *item, roll->randomPropertyId, roll->randomSuffix);
    lua_pushlstring(L, name.data(), name.size());
    lua_pushnumber(L, roll->count);
    lua_pushnumber(L, item->quality);
    lua::pushFlag(L, item->bonding == 1);
    lua::pushFlag(L, (roll->voteMask & 2) != 0);
    lua::pushFlag(L, (roll->voteMask & 4) != 0);
    lua::pushFlag(L, (roll->voteMask & 8) != 0);
    for (const int reason : rollReasons(*world, *roll, *item)) {
        lua_pushnumber(L, reason);
    }
    lua_pushnumber(L, static_cast<std::int32_t>(item->requiredDisenchantSkill));
    return 12;
}

// GetLootRollItemLink(id) (orig: 0x00588C00 -> 0x0061E290 without gems): nothing for an unknown roll or an item the
// cache lacks.
int getLootRollItemLink(lua_State* L) {
    const int id = lua::roundedArg(L, 1, "Usage: GetLootRollItemLink(id)");
    const GameWorld* world = lua::worldOf(L);
    const auto roll = world != nullptr ? world->lootRoll(id) : std::nullopt;
    if (!roll) {
        return 0;
    }
    const net::ItemStats* item = world->item(roll->itemId);
    if (item == nullptr) {
        return 0;
    }
    std::uint32_t level = 0;
    if (const auto* self = world->objects().find(world->player())) {
        level = self->u32(net::uf::UNIT_FIELD_LEVEL);
    }
    const std::string name = itemName(L, *world, *item, roll->randomPropertyId, roll->randomSuffix);
    const std::string link = itemLink(*item, roll->itemId, 0, static_cast<std::int32_t>(roll->randomPropertyId),
                                      static_cast<std::int32_t>(roll->randomSuffix), level, name);
    lua_pushlstring(L, link.data(), link.size());
    return 1;
}

// GetLootRollTimeLeft(id) (orig: 0x00588CC0): the ms left, 0 for an unknown roll. A roll past its time gives the
// difference as an unsigned 32-bit number (the client adds 2^32 to a negative one), not 0.
int getLootRollTimeLeft(lua_State* L) {
    const int id = lua::roundedArg(L, 1, "Usage: GetLootRollTimeLeft(id)");
    const GameWorld* world = lua::worldOf(L);
    const auto roll = world != nullptr ? world->lootRoll(id) : std::nullopt;
    lua_pushnumber(L, roll ? static_cast<double>(static_cast<std::uint32_t>(roll->msLeft)) : 0.0);
    return 1;
}

void fireRollAnswer(lua_State* L, GameWorld::RollAnswer answer, int id, int type) {
    // orig: 0x006FBC70 - CANCEL_LOOT_ROLL for a sent answer comes with the session's roll events; the questions here.
    const auto fire = [&](const char* name, int second) {
        const std::array args{EventArg(static_cast<double>(id)), EventArg(static_cast<double>(second))};
        owner(L).fireEvent(name, std::span<const EventArg>(args));
    };
    switch (answer) {
    case GameWorld::RollAnswer::ConfirmBind: fire("CONFIRM_LOOT_ROLL", type); break;
    case GameWorld::RollAnswer::ConfirmDisenchant: fire("CONFIRM_DISENCHANT_ROLL", 3); break;
    case GameWorld::RollAnswer::None:
    case GameWorld::RollAnswer::Sent: break;
    }
}

// RollOnLoot(id, rollType) (orig: 0x00588D60) and ConfirmLootRoll(id, rollType) (orig: 0x00588DD0) -> 0x006FBC70.
int rollOnLoot(lua_State* L) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: RollOnLoot(id, rollType)");
    }
    const int id = lua::truncatedArg(L, 1, "");
    const int type = lua::truncatedArg(L, 2, "");
    if (GameWorld* world = lua::worldOf(L)) {
        fireRollAnswer(L, world->rollOnLoot(id, type, false), id, type);
    }
    return 0;
}
int confirmLootRoll(lua_State* L) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: ConfirmLootRoll(id, rollType)");
    }
    const int id = lua::roundedArg(L, 1, "");
    const int type = lua::truncatedArg(L, 2, "");
    if (GameWorld* world = lua::worldOf(L)) {
        world->rollOnLoot(id, type, true);
    }
    return 0;
}

// GetMasterLootCandidate(index) (orig: 0x00588920): the candidate's name, nil for none or until the name cache has
// it (UPDATE_MASTER_LOOT_LIST then).
int getMasterLootCandidate(lua_State* L) {
    const int index = lua::slotArg(L, 1, "Usage: GetMasterLootCandidate(index)");
    GameWorld* world = lua::worldOf(L);
    const std::string_view name = world != nullptr && index >= 0
                                      ? world->masterLootCandidateName(static_cast<std::size_t>(index))
                                      : std::string_view{};
    if (name.empty()) {
        lua_pushnil(L);
    } else {
        lua_pushlstring(L, name.data(), name.size());
    }
    return 1;
}

// GiveMasterLoot(slot, index) (orig: 0x00589600 -> 0x005893A0): the loot window's row (the money row skipped) to
// the candidate, when the row is one the master looter gives.
int giveMasterLoot(lua_State* L) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: GiveMasterLoot(slot, index)");
    }
    const int slot = lua::slotArg(L, 1, "");
    const int index = lua::slotArg(L, 2, "");
    GameWorld* world = lua::worldOf(L);
    const std::uint64_t target =
        world != nullptr && index >= 0 ? world->masterLootCandidate(static_cast<std::size_t>(index)) : 0;
    bool isMoney = false;
    const LootFrame::Row* row = owner(L).environment().loot.row(slot, &isMoney);
    if (target != 0 && row != nullptr && row->itemId != 0) {
        world->giveMasterLoot(row->slot, target);
    }
    return 0;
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
    {.name = "GetLootRollItemInfo", .func = getLootRollItemInfo},
    {.name = "GetLootRollItemLink", .func = getLootRollItemLink},
    {.name = "GetLootRollTimeLeft", .func = getLootRollTimeLeft},
    {.name = "RollOnLoot", .func = rollOnLoot},
    {.name = "ConfirmLootRoll", .func = confirmLootRoll},
    {.name = "GetMasterLootCandidate", .func = getMasterLootCandidate},
    {.name = "GiveMasterLoot", .func = giveMasterLoot},
});

} // namespace

void FrameScript::registerLootApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kLootGlobals); }

} // namespace ow::ui
