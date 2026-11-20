/// @file companion_api.cpp
/// The companion functions (T-0435): what Blizzard's PetPaperDollFrame (the companions tab) and the action bars ask,
/// over ui::GameWorld's two lists (app::Companions keeps them). The client's table: 0x00ACCCE0 (the spellbook's).
/// docs/re/companions.md.

#include "lua_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/net/spell.hpp"
#include "ow/ui/game_world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::ui {

namespace {

using lua::owner;

/// The type argument (orig: 0x0053B600): its text, numbers as text, compared without case to "CRITTER" and "MOUNT"
/// (0x0076E780); nothing for anything else.
std::optional<CompanionType> typeArg(lua_State* L) {
    const char* text = lua_tostring(L, 1);
    if (text == nullptr) {
        return std::nullopt;
    }
    if (core::iequals(text, "CRITTER")) {
        return CompanionType::Critter;
    }
    if (core::iequals(text, "MOUNT")) {
        return CompanionType::Mount;
    }
    return std::nullopt;
}

/// The (type, index) arguments: a type, and an index whose number is not 0 (a non-number reads 0), else `usage` is
/// raised. The index is rounded and made 0-based; the functions compare it unsigned against the count, so 0 and
/// below are past the end too.
struct Pick {
    CompanionType type = CompanionType::Critter;
    std::size_t index = 0;
};
Pick pickArgs(lua_State* L, const char* usage) {
    const auto type = typeArg(L);
    const double value = lua_tonumber(L, 2);
    if (!type || value == 0.0) {
        lua::raise(L, "{}", usage);
        return {};
    }
    const double bounded = std::isnan(value) ? 0.0
                                             : std::clamp(value, static_cast<double>(std::numeric_limits<int>::min()),
                                                          static_cast<double>(std::numeric_limits<int>::max()));
    const auto rounded = static_cast<std::uint32_t>(static_cast<int>(std::lround(bounded)));
    return {.type = *type, .index = static_cast<std::uint32_t>(rounded - 1U)};
}

/// The spell at a pick, or 0 past the end of its list.
std::uint32_t spellAt(const GameWorld* world, const Pick& pick) {
    if (world == nullptr) {
        return 0;
    }
    const auto list = world->companions(pick.type);
    return pick.index < list.size() ? list[pick.index] : 0;
}

bool hasPlayer(const GameWorld* world) { return world != nullptr && world->objects().find(world->player()) != nullptr; }

// GetNumCompanions(type) (orig: 0x0053C2A0): the list's count.
int getNumCompanions(lua_State* L) {
    const auto type = typeArg(L);
    if (!type) {
        return lua::raise(L, "Usage: GetNumCompanions(type)");
    }
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? static_cast<double>(world->companions(*type).size()) : 0.0);
    return 1;
}

// GetCompanionInfo(type, index) (orig: 0x0053E2C0): the creature (EffectMiscValue[0]), its name from the creature
// cache (asked for; nil until it came), the spell, its icon (the active one while it is on and has an
// activeIconID, else SpellIconID's; nil without a SpellIcon row) and 1 while it is on (Spell_C_IsSpellOn), else nil.
// Nothing past the end of the list.
int getCompanionInfo(lua_State* L) {
    const Pick pick = pickArgs(L, "Usage: GetCompanionInfo(type, index)");
    const GameWorld* world = lua::worldOf(L);
    const std::uint32_t id = spellAt(world, pick);
    const auto spell = id != 0 ? world->spell(id) : std::nullopt;
    if (!spell) {
        return 0;
    }
    lua_pushnumber(L, spell->creature);
    const auto name =
        spell->creature != 0 ? world->creatureName(static_cast<std::uint32_t>(spell->creature)) : std::string_view();
    if (name.empty()) {
        lua_pushnil(L);
    } else {
        lua::pushString(L, name);
    }
    lua_pushnumber(L, spell->id);
    const bool on = world->spellOn(id);
    const std::string& icon = on && spell->activeIconId != 0 ? spell->activeIcon : spell->icon;
    if (icon.empty()) {
        lua_pushnil(L);
    } else {
        lua::pushString(L, icon);
    }
    lua::pushFlag(L, on);
    return 5;
}

// GetCompanionCooldown(type, index) (orig: 0x0053E490): the spell's start, duration and enabled, as
// GetSpellCooldown's (Spell_C_SpellCooldownLeft); nothing without the player or past the end.
int getCompanionCooldown(lua_State* L) {
    const Pick pick = pickArgs(L, "Usage: GetCompanionCooldown(type, index)");
    const GameWorld* world = lua::worldOf(L);
    if (!hasPlayer(world)) {
        return 0;
    }
    const std::uint32_t id = spellAt(world, pick);
    if (id == 0) {
        return 0;
    }
    const SpellCooldown cd = world->spellCooldown(id);
    lua_pushnumber(L, cd.start);
    lua_pushnumber(L, cd.duration);
    lua_pushnumber(L, cd.enabled ? 1 : 0);
    return 3;
}

// PickupCompanion(type, index) (orig: 0x0053C310 -> 0x0053BBC0): the cursor is emptied; the companion goes on it
// unless it held that spell already (put down) or another (that one is dropped alone). Not done: the protected-call
// check (Script_CheckProtected 0xE, T-0101) and the pickup/drop sounds (igSpellBookSpellIconPickup/Drop, T-0127).
int pickupCompanion(lua_State* L) {
    const Pick pick = pickArgs(L, "Usage: PickupCompanion(type, index)");
    const std::uint32_t id = spellAt(lua::worldOf(L), pick);
    if (id == 0) {
        return 0;
    }
    auto& cursor = owner(L).environment().cursor;
    const std::uint32_t held = net::isSpellAction(cursor.action) ? cursor.action : 0;
    cursor.item.reset();
    cursor.action = held == 0 ? id : 0;
    lua::fireEvent(L, "CURSOR_UPDATE");
    return 0;
}

// CallCompanion(type, index) (orig: 0x0053E5E0): casts the spell (Spell_C_CastSpellAsPlayer); nothing without the
// player or past the end.
int callCompanion(lua_State* L) {
    const Pick pick = pickArgs(L, "Usage: CallCompanion(type, index)");
    GameWorld* world = lua::worldOf(L);
    if (!hasPlayer(world)) {
        return 0;
    }
    if (const std::uint32_t id = spellAt(world, pick); id != 0) {
        world->castSpell(id);
    }
    return 0;
}

// DismissCompanion(type) (orig: 0x0053E6B0): each of the list's spells that is on is turned off (0x00802F80).
int dismissCompanion(lua_State* L) {
    const auto type = typeArg(L);
    if (!type) {
        return lua::raise(L, "Usage: DismissCompanion(type)");
    }
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return 0;
    }
    const auto list = world->companions(*type);
    const std::vector<std::uint32_t> spells(list.begin(), list.end()); // turning one off may change the lists
    for (const std::uint32_t id : spells) {
        if (world->spellOn(id)) {
            world->turnSpellOff(id, -1, false);
        }
    }
    return 0;
}

// SummonRandomCritter() (orig: 0x0053E7E0 -> 0x006D7B30): one of the player's critters at random, cast. The client
// picks from a list on the player object (+0x18D0); the same spells as the critter list, in another order.
int summonRandomCritter(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (!hasPlayer(world)) {
        return 0;
    }
    const auto list = world->companions(CompanionType::Critter);
    if (!list.empty()) {
        static std::minstd_rand random{std::random_device{}()}; // the client: the CRT's rand()
        world->castSpell(list[std::uniform_int_distribution<std::size_t>(0, list.size() - 1)(random)]);
    }
    return 0;
}

constexpr auto kCompanionGlobals = std::to_array<luaL_Reg>({
    {.name = "GetNumCompanions", .func = getNumCompanions},
    {.name = "GetCompanionInfo", .func = getCompanionInfo},
    {.name = "GetCompanionCooldown", .func = getCompanionCooldown},
    {.name = "PickupCompanion", .func = pickupCompanion},
    {.name = "CallCompanion", .func = callCompanion},
    {.name = "DismissCompanion", .func = dismissCompanion},
    {.name = "SummonRandomCritter", .func = summonRandomCritter},
});

} // namespace

bool lua::pushCompanion(lua_State* L, std::uint32_t spell) {
    const GameWorld* world = lua::worldOf(L);
    const auto view = world != nullptr ? world->spell(spell) : std::nullopt;
    if (!view || !view->companion) {
        return false;
    }
    const auto list = world->companions(*view->companion);
    const auto it = std::ranges::find(list, spell);
    lua_pushstring(L, "companion");
    lua_pushnumber(L, it == list.end() ? 0.0 : static_cast<double>(it - list.begin() + 1));
    switch (*view->companion) {
    case CompanionType::Critter: lua_pushstring(L, "CRITTER"); break;
    case CompanionType::Mount: lua_pushstring(L, "MOUNT"); break;
    case CompanionType::Unknown: lua_pushstring(L, "UNKNOWN"); break;
    }
    return true;
}

void FrameScript::registerCompanionApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kCompanionGlobals); }

} // namespace ow::ui
