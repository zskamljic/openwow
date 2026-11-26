#pragma once
/// @file lua_helpers.hpp
/// What frame_methods.cpp and glue_api.cpp share (internal to ow_ui): the FrameScript a C function
/// was registered for, the answers that need no state, and the registration loop.

#include "ow/core/cvar.hpp"
#include "ow/net/query.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/xml.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ow::ui {
class GameWorld;
}
namespace ow::object {
class Object;
}

namespace ow::ui::lua {

/// The FrameScript a function was registered for: its first upvalue (see setFunctions).
inline FrameScript& owner(lua_State* L) { return *static_cast<FrameScript*>(lua_touserdata(L, lua_upvalueindex(1))); }
inline GameWorld* worldOf(lua_State* L) { return owner(L).environment().world; }
inline void pushString(lua_State* L, std::string_view text) { lua_pushlstring(L, text.data(), text.size()); }
/// A flag argument as the client reads it (FUN_00815500 @ 0x00815500): nil/table/function false, a boolean
/// itself, a number truncated non-zero, a string by its first letter (StringToBOOL, xmlTrue). TargetUnit's
/// `exact`, the TargetNearest* `reverse` and the forms functions all use it.
inline bool flagArg(lua_State* L, int index) {
    switch (lua_type(L, index)) {
    case LUA_TBOOLEAN: return lua_toboolean(L, index) != 0;
    case LUA_TNUMBER: return std::trunc(lua_tonumber(L, index)) != 0.0;
    case LUA_TSTRING: {
        const std::string text = lua_tostring(L, index);
        return xmlTrue(&text);
    }
    default: return false;
    }
}
/// Pushes one event argument the way the client's format dispatch does, including a null string as nil.
inline void pushArg(lua_State* L, const EventArg& arg) {
    if (const auto* text = std::get_if<std::string>(&arg)) {
        lua_pushlstring(L, text->data(), text->size());
    } else if (const auto* flag = std::get_if<bool>(&arg)) {
        lua_pushboolean(L, *flag ? 1 : 0);
    } else if (const auto* number = std::get_if<double>(&arg)) {
        lua_pushnumber(L, *number);
    } else {
        lua_pushnil(L);
    }
}

/// Deliver the common event-vector shape used by the chat, gossip, loot, merchant, quest, and trainer APIs.
template <typename Events> void fireEvents(lua_State* L, const Events& events) {
    auto& script = owner(L);
    for (const auto& event : events) {
        script.fireEvent(event.name, std::span<const EventArg>(event.args));
    }
}
inline void fireEvent(lua_State* L, const char* event) { owner(L).fireEvent(event); }

// Answers that need no state. `accept` takes anything and returns nothing: a setter whose effect
// does not exist yet, or a function the client calls for a side effect we do not have.
inline int accept(lua_State*) { return 0; }
/// Pushes a Lua boolean (as opposed to the common 1-or-nil flag returned by many WoW APIs).
inline void pushBoolean(lua_State* L, bool value) { lua_pushboolean(L, value ? 1 : 0); }
/// Lua's C API accepts an int; preserve its non-zero-is-true convention for legacy integer expressions.
inline void pushBoolean(lua_State* L, int value) { pushBoolean(L, value != 0); }
inline int pushFlag(lua_State* L, bool value);

inline int returnNil(lua_State* L) {
    lua_pushnil(L);
    return 1;
}
inline int returnFalse(lua_State* L) {
    pushBoolean(L, false);
    return 1;
}
inline int returnTrue(lua_State* L) {
    pushBoolean(L, true);
    return 1;
}
inline int returnZero(lua_State* L) {
    lua_pushnumber(L, 0);
    return 1;
}
inline int returnOne(lua_State* L) {
    lua_pushnumber(L, 1);
    return 1;
}

/// luaL_error with a std::format message, so no C varargs: the same "where:" prefix, then a Lua error,
/// which does not return. lua_error longjmps past every destructor, so the message is formatted and
/// destroyed in here, and an argument may not be a temporary that owns memory: the caller's
/// full-expression never ends (pass a named string, or a const char*).
template <typename... Args> int raise(lua_State* L, std::format_string<Args...> format, Args&&... args) {
    static_assert(
        ((std::is_lvalue_reference_v<Args> || std::is_trivially_destructible_v<std::remove_cvref_t<Args>>) && ...),
        "a temporary argument would leak past lua_error's longjmp");
    luaL_where(L, 1);
    {
        const std::string message = std::format(format, std::forward<Args>(args)...);
        lua_pushlstring(L, message.data(), message.size());
    }
    lua_concat(L, 2);
    return lua_error(L);
}

/// Look up a CVar, optionally applying the in-game API's script visibility mask. The original game API
/// returns nil for a missing GetCVar but errors for the other readers; the caller chooses that policy.
inline const core::CVar* findCVar(lua_State* L, const char* name, bool scriptVisibleOnly, bool errorIfMissing) {
    const core::CVarRegistry* registry = owner(L).environment().cvars;
    const core::CVar* var = registry != nullptr ? registry->lookup(name) : nullptr; // orig: ConsoleVar_Find 0x00767460
    if (scriptVisibleOnly && var != nullptr && (var->flags() & 0x40U) != 0) {
        var = nullptr;
    }
    if (var == nullptr && errorIfMissing) {
        raise(L, "Couldn't find CVar named '{}'", name);
    }
    return var;
}

// The object a method was called on (argument 1), with the client's messages for a bad call.
inline ScriptObject& self(lua_State* L) {
    if (!lua_istable(L, 1)) {
        raise(L, "Attempt to find 'this' in non-table object (used '.' instead of ':' ?)");
    }
    ScriptObject* object = FrameScript::toObject(L, 1);
    if (object == nullptr) {
        raise(L, "Attempt to find 'this' in non-framescript object"); // also a destroyed region's table
    }
    return *object;
}
inline Frame& frameSelf(lua_State* L) {
    auto* frame = dynamic_cast<Frame*>(&self(L));
    if (frame == nullptr) {
        raise(L, "Attempt to find 'this' in non-framescript object");
    }
    return *frame;
}
inline Region& regionSelf(lua_State* L) {
    auto* region = dynamic_cast<Region*>(&self(L));
    if (region == nullptr) {
        raise(L, "Attempt to find 'this' in non-framescript object");
    }
    return *region;
}

// A name for a message: the client's "<unnamed>" when there is none.
inline const char* displayName(const ScriptObject& object) {
    return object.name().empty() ? "<unnamed>" : object.name().c_str();
}

/// The method table of a game frame type beyond Frame's (game_methods.cpp); empty for any other type.
std::span<const luaL_Reg> gameTypeMethods(std::string_view type);
/// GameTooltip's content setters (tooltip_content.cpp, T-0333).
std::span<const luaL_Reg> tooltipContentMethods();
/// ScrollingMessageFrame's own methods beyond the font ones (message_frame.cpp).
std::span<const luaL_Reg> messageLogMethods();

inline const char* functionName(lua_State* L); // defined below, beside the other Lua diagnostics

/// Wow.exe marks no function as protected in Lua: each protected C entry calls
/// Script_CheckProtected(kind) 0x005191C0 itself. We keep the client's kind by name at registration
/// (T-0101). The two conditional groups are left allowed here: our client has no combat lockdown
/// (InCombatLockdown is nil) and CanChangeProtectedState always answers 1, the client's "allowed" side.
struct ProtectedFunction {
    const char* name;
    int kind;
};
constexpr std::array<ProtectedFunction, 35> kProtectedFunctions{
    {
        // Every movement function of table 0x00AD1938 calls kind 0 (docs/re/bindings.md).
        {.name = "JumpOrAscendStart", .kind = 0},
        {.name = "AscendStop", .kind = 0},
        {.name = "DescendStop", .kind = 0},
        {.name = "ToggleRun", .kind = 0},
        {.name = "ToggleAutoRun", .kind = 0},
        {.name = "MoveForwardStart", .kind = 0},
        {.name = "MoveForwardStop", .kind = 0},
        {.name = "MoveBackwardStart", .kind = 0},
        {.name = "MoveBackwardStop", .kind = 0},
        {.name = "TurnLeftStart", .kind = 0},
        {.name = "TurnLeftStop", .kind = 0},
        {.name = "TurnRightStart", .kind = 0},
        {.name = "TurnRightStop", .kind = 0},
        {.name = "StrafeLeftStart", .kind = 0},
        {.name = "StrafeLeftStop", .kind = 0},
        {.name = "StrafeRightStart", .kind = 0},
        {.name = "StrafeRightStop", .kind = 0},
        {.name = "PitchUpStart", .kind = 0},
        {.name = "PitchUpStop", .kind = 0},
        {.name = "PitchDownStart", .kind = 0},
        {.name = "PitchDownStop", .kind = 0},
        {.name = "SitStandOrDescendStart", .kind = 0},
        // 0x00809EA0 and 0x00809E30 both call Script_CheckProtected(0).
        {.name = "SpellStopCasting", .kind = 0},
        {.name = "SpellStopTargeting", .kind = 0},
        // The target functions reach the same protected target setter (GameUI_SetTarget 0x00524BF0):
        // the nearest ones call GameUI_TabTarget 0x00524FC0, which checks taint with kind 0 itself.
        {.name = "TargetUnit", .kind = 0},
        {.name = "TargetNearest", .kind = 0},
        {.name = "TargetNearestEnemy", .kind = 0},
        {.name = "TargetNearestEnemyPlayer", .kind = 0},
        {.name = "TargetNearestFriend", .kind = 0},
        {.name = "TargetNearestFriendPlayer", .kind = 0},
        {.name = "TargetNearestPartyMember", .kind = 0},
        {.name = "TargetNearestRaidMember", .kind = 0},
        {.name = "TargetLastTarget", .kind = 0},
        {.name = "TargetLastEnemy", .kind = 0},
        {.name = "TargetLastFriend", .kind = 0},
    },
};
inline int protectedKind(std::string_view name) {
    for (const auto& fn : kProtectedFunctions) {
        if (name == fn.name) {
            return fn.kind;
        }
    }
    return -1;
}

/// Script_SignalBlockedAction 0x00513530: name the running function with "()" (0x009E3E90), then
/// fire the forbidden or blocked event, with the taint source as a separate argument for addons
/// (format "%s%s" at 0x009E1AD0) and no source argument for macros (format "%s" at 0x009E0E50).
inline bool allowProtected(lua_State* L, int kind) {
    ow_BlockedAction action{};
    const int result = ow_taint_check_protected(L, kind, 1, 1, &action);
    if (result == 1) {
        return true;
    }
    if (result < 0) {
        return false; // an event handler is already signalling a blocked action
    }

    std::string actionName(functionName(L));
    actionName += "()";
    const bool addon = action.source != nullptr && *action.source != '\0';
    const char* event = addon ? "ADDON_ACTION_BLOCKED" : "MACRO_ACTION_BLOCKED";
    if (action.signal == 0) {
        event = addon ? "ADDON_ACTION_FORBIDDEN" : "MACRO_ACTION_FORBIDDEN";
    }
    if (addon) {
        const std::array<std::string, 2> args{std::string(action.source), std::move(actionName)};
        owner(L).fireEvent(event, std::span<const std::string>(args));
    } else {
        const std::array<std::string, 1> args{std::move(actionName)};
        owner(L).fireEvent(event, std::span<const std::string>(args));
    }
    ow_taint_signal_done(L);
    return false;
}

/// The wrapper sits where the client's protected C entry does: the check runs before any argument
/// validation or side effect. Upvalue 1 stays the FrameScript every API function expects.
inline int protectedCall(lua_State* L) {
    const int kind = static_cast<int>(lua_tointeger(L, lua_upvalueindex(2)));
    if (!allowProtected(L, kind)) {
        return 0;
    }
    const lua_CFunction fn = lua_tocfunction(L, lua_upvalueindex(3));
    return fn != nullptr ? fn(L) : 0;
}

/// Sets each function as a C closure over `script` in the table at `table` (an absolute index or
/// a pseudo-index such as LUA_GLOBALSINDEX). Protected entries get two more upvalues: the client's
/// check kind and the original function.
inline void setFunctions(lua_State* L, int table, FrameScript& script, std::span<const luaL_Reg> functions) {
    for (const auto& f : functions) {
        lua_pushlightuserdata(L, &script);
        const int kind = protectedKind(f.name);
        if (kind >= 0) {
            lua_pushinteger(L, kind);
            lua_pushcfunction(L, f.func);
            lua_pushcclosure(L, protectedCall, 3);
        } else {
            lua_pushcclosure(L, f.func, 1);
        }
        lua_setfield(L, table, f.name);
    }
}

/// A number argument as lua_isnumber accepts it, else `usage` is raised; truncated as the client's 0x0088B9C0 (or a
/// FISTP with the truncating control word) does.
inline int truncatedArg(lua_State* L, int arg, const char* usage) {
    if (lua_isnumber(L, arg) == 0) {
        raise(L, "{}", usage);
    }
    const double value = lua_tonumber(L, arg);
    if (std::isnan(value)) {
        return 0;
    }
    const double bounded = std::clamp(value, static_cast<double>(std::numeric_limits<int>::min()),
                                      static_cast<double>(std::numeric_limits<int>::max()));
    return static_cast<int>(bounded);
}

/// The name a C function's own errors give it (orig: 0x00817EE0): the name Lua's debug info has for the running
/// function, "UNKNOWN" without one (called through pcall, say). The client's "object:name" for a method call
/// (0x00817DE0) is not done: only global functions use this.
/// The name is a string of the calling function's (it lives as long as that), so it can go into raise().
inline const char* functionName(lua_State* L) {
    lua_Debug ar{};
    if (lua_getstack(L, 0, &ar) == 0 || lua_getinfo(L, "n", &ar) == 0 || ar.name == nullptr) {
        return "UNKNOWN";
    }
    return ar.name;
}

/// A string argument as lua_isstring accepts it (including numbers), else `usage` is raised.
inline const char* checkString(lua_State* L, int arg, const char* usage) {
    if (lua_isstring(L, arg) == 0) {
        raise(L, "{}", usage);
    }
    return lua_tostring(L, arg);
}

/// Pushes the common farclip/extShadowQuality limits. The glue and game APIs differ only in which
/// CVars they expose; `scriptVisibleOnly` preserves the game's 0x40 visibility test.
inline int cvarBound(lua_State* L, bool maximum, bool scriptVisibleOnly) {
    const char* name = checkString(L, 1, maximum ? "Usage: GetCVarMax(\"cvar\")" : "Usage: GetCVarMin(\"cvar\")");
    (void)findCVar(L, name, scriptVisibleOnly, true);
    if (core::iequals(name, "farclip")) {
        lua_pushnumber(L, maximum ? 1277.0 : 177.0);
    } else if (core::iequals(name, "extShadowQuality") && !maximum) {
        lua_pushnumber(L, 0.0);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

inline int getCVarValue(lua_State* L, bool scriptVisibleOnly, bool errorIfMissing) {
    const char* name = checkString(L, 1, "Usage: GetCVar(\"cvar\")");
    const core::CVar* var = findCVar(L, name, scriptVisibleOnly, errorIfMissing);
    if (var == nullptr) {
        lua_pushnil(L);
    } else {
        pushString(L, var->value());
    }
    return 1;
}

inline int getCVarBool(lua_State* L, bool scriptVisibleOnly) {
    const char* name = checkString(L, 1, "Usage: GetCVarBool(\"cvar\")");
    const core::CVar* var = findCVar(L, name, scriptVisibleOnly, false);
    return pushFlag(L, var != nullptr && var->getBool());
}

inline int getCVarDefault(lua_State* L, bool scriptVisibleOnly) {
    const char* name = checkString(L, 1, "Usage: GetCVarDefault(\"cvar\")");
    const core::CVar* var = findCVar(L, name, scriptVisibleOnly, true);
    if (var->defaultValue().empty()) {
        lua_pushnil(L);
    } else {
        pushString(L, var->defaultValue());
    }
    return 1;
}

inline int acceptString(lua_State* L, int arg, const char* usage) {
    (void)checkString(L, arg, usage);
    return 0;
}

/// Screen dimensions are raw pixels on GlueXML and UIParent units in-game; both use this reader.
inline int screenDimension(lua_State* L, bool height, bool uiParentUnits) {
    const auto& environment = owner(L).environment();
    double value = height ? environment.screenHeight : environment.screenWidth;
    if (uiParentUnits) {
        value /= environment.uiParentScale;
    }
    lua_pushnumber(L, value);
    return 1;
}

/// QuestFrame and GossipFrame share the client's quest-greying rule (Quest_IsTrivialLevel @ 0x0058ABA0).
bool isTrivialQuestLevel(lua_State* L, std::int32_t level);

/// A rounded numeric argument. Clamp out-of-range values before lround, avoiding its domain error and
/// the undefined conversion to int while retaining the client's permissive treatment of numeric input.
inline int roundedArg(lua_State* L, int arg, const char* usage) {
    if (lua_isnumber(L, arg) == 0) {
        raise(L, "{}", usage);
    }
    const double value = lua_tonumber(L, arg);
    if (std::isnan(value)) {
        return 0;
    }
    const double bounded = std::clamp(value, static_cast<double>(std::numeric_limits<int>::min()),
                                      static_cast<double>(std::numeric_limits<int>::max()));
    return static_cast<int>(std::lround(bounded));
}

inline int checkInt(lua_State* L, int arg, const char* usage) { return roundedArg(L, arg, usage); }

/// A one-based slot/index as the client receives it, converted to the host's zero-based convention.
inline int slotArg(lua_State* L, int arg, const char* usage) {
    const int value = roundedArg(L, arg, usage);
    return value == std::numeric_limits<int>::min() ? value : value - 1;
}

inline int truncatedSlotArg(lua_State* L, int arg, const char* usage) {
    const int value = truncatedArg(L, arg, usage);
    return value == std::numeric_limits<int>::min() ? value : value - 1;
}

/// `count` zeros, the answer of many functions without their object.
inline void pushZeros(lua_State* L, int count) {
    for (int i = 0; i < count; ++i) {
        lua_pushnumber(L, 0);
    }
}

/// The unit `token` names (orig: 0x0060C1F0, the object manager's unit lookup, type mask 8); null for none, or
/// without the world. unit_api.cpp.
const object::Object* unitOf(lua_State* L, std::string_view token);

/// 1 or nil, the client's usual boolean.
inline int pushFlag(lua_State* L, bool value) {
    if (value) {
        lua_pushnumber(L, 1);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

} // namespace ow::ui::lua

namespace ow::ui {

/// The item qualities' colour escapes (orig: 0x00AD2A84; GetItemQualityColor, item links).
inline constexpr std::array<const char*, 8> kItemQualityEscapes{
    "|cff9d9d9d", "|cffffffff", "|cff1eff00", "|cff0070dd", "|cffa335ee", "|cffff8000", "|cffe6cc80", "|cffe6cc80",
};

/// An item's chat link (orig: 0x0061E290): "<quality
/// colour>|Hitem:id:enchant:0:0:0:0:property:suffix:level|h[name]|h|r", the level being the player's. Gems are not kept
/// yet (0).
inline std::string itemLink(const net::ItemStats& item, std::uint32_t id, std::uint32_t enchant, std::int32_t property,
                            std::int32_t suffix, std::uint32_t level, std::string_view displayName = {}) {
    const auto quality = item.quality < kItemQualityEscapes.size() ? item.quality : 1;
    return std::format("{}|Hitem:{}:{}:0:0:0:0:{}:{}:{}|h[{}]|h|r", kItemQualityEscapes[quality], id, enchant, property,
                       suffix, level, displayName.empty() ? item.name : displayName);
}

/// A spell's chat link (orig: 0x0061E4B0): "|cff71d5ff|Hspell:id|h[name]|h|r" (the colour from 0x00AD2AAC, which
/// nothing changes; the client writes it into a 0x400 buffer, more than a Spell.dbc name needs).
inline std::string spellLink(std::uint32_t id, std::string_view name) {
    return std::format("|cff71d5ff|Hspell:{}|h[{}]|h|r", id, name);
}

// A class's or race's name for a sex (orig: 0x007159E0): that sex's name, else the other's, else the plain one.
inline std::string_view sexName(bool female, std::string_view femaleName, std::string_view maleName,
                                std::string_view plain) {
    const std::string_view first = female ? femaleName : maleName;
    const std::string_view second = female ? maleName : femaleName;
    if (!first.empty()) {
        return first;
    }
    return !second.empty() ? second : plain;
}

namespace lua {
/// For a companion's spell, what GetActionInfo and GetCursorInfo say of it (orig: 0x005A8F10, 0x00515200):
/// "companion", its index in its list + 1 (0 for one not in it), "CRITTER", "MOUNT" or "UNKNOWN"; true then. False,
/// and nothing pushed, for any other spell. companion_api.cpp.
bool pushCompanion(lua_State* L, std::uint32_t spell);
} // namespace lua

} // namespace ow::ui
