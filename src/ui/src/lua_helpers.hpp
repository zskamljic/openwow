#pragma once
/// @file lua_helpers.hpp
/// What frame_methods.cpp and glue_api.cpp share (internal to ow_ui): the FrameScript a C function
/// was registered for, the answers that need no state, and the registration loop.

#include "ow/ui/frame_script.hpp"

#include "ow_lua.h"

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

/// Sets each function as a C closure over `script` in the table at `table` (an absolute index or
/// a pseudo-index such as LUA_GLOBALSINDEX).
inline void setFunctions(lua_State* L, int table, FrameScript& script, std::span<const luaL_Reg> functions) {
    for (const auto& f : functions) {
        lua_pushlightuserdata(L, &script);
        lua_pushcclosure(L, f.func, 1);
        lua_setfield(L, table, f.name);
    }
}

} // namespace ow::ui::lua
