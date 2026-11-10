#pragma once
/// @file lua_helpers.hpp
/// What frame_methods.cpp and glue_api.cpp share (internal to ow_ui): the FrameScript a C function
/// was registered for, the answers that need no state, and the registration loop.

#include "ow/net/query.hpp"
#include "ow/ui/frame_script.hpp"

#include "ow_lua.h"

#include <array>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ow::ui::lua {

/// The FrameScript a function was registered for: its first upvalue (see setFunctions).
inline FrameScript& owner(lua_State* L) { return *static_cast<FrameScript*>(lua_touserdata(L, lua_upvalueindex(1))); }

// Answers that need no state. `accept` takes anything and returns nothing: a setter whose effect
// does not exist yet, or a function the client calls for a side effect we do not have.
inline int accept(lua_State*) { return 0; }
inline int returnNil(lua_State* L) {
    lua_pushnil(L);
    return 1;
}
inline int returnFalse(lua_State* L) {
    lua_pushboolean(L, 0);
    return 1;
}
inline int returnTrue(lua_State* L) {
    lua_pushboolean(L, 1);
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

/// Sets each function as a C closure over `script` in the table at `table` (an absolute index or
/// a pseudo-index such as LUA_GLOBALSINDEX).
inline void setFunctions(lua_State* L, int table, FrameScript& script, std::span<const luaL_Reg> functions) {
    for (const auto& f : functions) {
        lua_pushlightuserdata(L, &script);
        lua_pushcclosure(L, f.func, 1);
        lua_setfield(L, table, f.name);
    }
}

/// A number argument as lua_isnumber accepts it, else `usage` is raised; truncated as the client's 0x0088B9C0 (or a
/// FISTP with the truncating control word) does.
inline int truncatedArg(lua_State* L, int arg, const char* usage) {
    if (lua_isnumber(L, arg) == 0) {
        raise(L, "{}", usage);
    }
    return static_cast<int>(lua_tonumber(L, arg));
}

/// 1 or nil, the client's usual boolean.
inline void pushFlag(lua_State* L, bool value) {
    if (value) {
        lua_pushnumber(L, 1);
    } else {
        lua_pushnil(L);
    }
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
                            std::int32_t suffix, std::uint32_t level) {
    const auto quality = item.quality < kItemQualityEscapes.size() ? item.quality : 1;
    return std::format("{}|Hitem:{}:{}:0:0:0:0:{}:{}:{}|h[{}]|h|r", kItemQualityEscapes[quality], id, enchant, property,
                       suffix, level, item.name);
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

} // namespace ow::ui
