/// @file script_vm.cpp

#include "ow/ui/script_vm.hpp"
#include "lua_helpers.hpp"

#include "ow/core/log.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <numbers>
#include <utility>

namespace ow::ui {

namespace {

// The globals the client's embedded Lua shim defines right after the C libraries (the exe carries
// it as source; docs/re/ui.md lists what it does). This is our own registration of the same names.
struct Alias {
    const char* global;
    const char* library;
    const char* function;
};
constexpr std::array<Alias, 35> kAliases{
    Alias{.global = "foreach", .library = "table", .function = "foreach"},
    Alias{.global = "foreachi", .library = "table", .function = "foreachi"},
    Alias{.global = "getn", .library = "table", .function = "getn"},
    Alias{.global = "tinsert", .library = "table", .function = "insert"},
    Alias{.global = "tremove", .library = "table", .function = "remove"},
    Alias{.global = "sort", .library = "table", .function = "sort"},
    Alias{.global = "wipe", .library = "table", .function = "wipe"},
    Alias{.global = "abs", .library = "math", .function = "abs"},
    Alias{.global = "ceil", .library = "math", .function = "ceil"},
    Alias{.global = "deg", .library = "math", .function = "deg"},
    Alias{.global = "exp", .library = "math", .function = "exp"},
    Alias{.global = "floor", .library = "math", .function = "floor"},
    Alias{.global = "frexp", .library = "math", .function = "frexp"},
    Alias{.global = "ldexp", .library = "math", .function = "ldexp"},
    Alias{.global = "log", .library = "math", .function = "log"},
    Alias{.global = "log10", .library = "math", .function = "log10"},
    Alias{.global = "max", .library = "math", .function = "max"},
    Alias{.global = "min", .library = "math", .function = "min"},
    Alias{.global = "mod", .library = "math", .function = "fmod"},
    Alias{.global = "rad", .library = "math", .function = "rad"},
    Alias{.global = "random", .library = "math", .function = "random"},
    Alias{.global = "sqrt", .library = "math", .function = "sqrt"},
    Alias{.global = "strbyte", .library = "string", .function = "byte"},
    Alias{.global = "strchar", .library = "string", .function = "char"},
    Alias{.global = "strfind", .library = "string", .function = "find"},
    Alias{.global = "format", .library = "string", .function = "format"},
    Alias{.global = "gmatch", .library = "string", .function = "gmatch"},
    Alias{.global = "gsub", .library = "string", .function = "gsub"},
    Alias{.global = "strlen", .library = "string", .function = "len"},
    Alias{.global = "strlower", .library = "string", .function = "lower"},
    Alias{.global = "strmatch", .library = "string", .function = "match"},
    Alias{.global = "strrep", .library = "string", .function = "rep"},
    Alias{.global = "strrev", .library = "string", .function = "reverse"},
    Alias{.global = "strsub", .library = "string", .function = "sub"},
    Alias{.global = "strupper", .library = "string", .function = "upper"},
};
// The other direction: string-library entries for the client's global string helpers.
constexpr std::array<Alias, 4> kStringMethods{
    Alias{.global = "trim", .library = "_G", .function = "strtrim"},
    Alias{.global = "split", .library = "_G", .function = "strsplit"},
    Alias{.global = "join", .library = "_G", .function = "strjoin"},
    Alias{.global = "replace", .library = "_G", .function = "strreplace"},
};

constexpr double kDegPerRad = 180.0 / std::numbers::pi;

// The shim's trigonometry works in degrees.
template <double (*F)(double)> int degreesIn(lua_State* L) {
    lua_pushnumber(L, F(luaL_checknumber(L, 1) / kDegPerRad));
    return 1;
}
template <double (*F)(double)> int degreesOut(lua_State* L) {
    lua_pushnumber(L, F(luaL_checknumber(L, 1)) * kDegPerRad);
    return 1;
}
int atan2Degrees(lua_State* L) {
    lua_pushnumber(L, std::atan2(luaL_checknumber(L, 1), luaL_checknumber(L, 2)) * kDegPerRad);
    return 1;
}
double sinD(double x) { return std::sin(x); }
double cosD(double x) { return std::cos(x); }
double tanD(double x) { return std::tan(x); }
double asinD(double x) { return std::asin(x); }
double acosD(double x) { return std::acos(x); }
double atanD(double x) { return std::atan(x); }

constexpr std::array<luaL_Reg, 7> kDegreeFunctions{
    luaL_Reg{.name = "sin", .func = degreesIn<sinD>},    luaL_Reg{.name = "cos", .func = degreesIn<cosD>},
    luaL_Reg{.name = "tan", .func = degreesIn<tanD>},    luaL_Reg{.name = "asin", .func = degreesOut<asinD>},
    luaL_Reg{.name = "acos", .func = degreesOut<acosD>}, luaL_Reg{.name = "atan", .func = degreesOut<atanD>},
    luaL_Reg{.name = "atan2", .func = atan2Degrees},
};

// target[alias.global] = _G[alias.library][alias.function]; `target` is an absolute stack index or
// LUA_GLOBALSINDEX (a pseudo-index, which pushes do not shift).
void copyField(lua_State* L, const Alias& alias, int target) {
    lua_getfield(L, LUA_GLOBALSINDEX, alias.library);
    lua_getfield(L, -1, alias.function);
    lua_setfield(L, target, alias.global);
    lua_pop(L, 1);
}

void openCompat(lua_State* L) {
    for (const auto& alias : kAliases) {
        copyField(L, alias, LUA_GLOBALSINDEX);
    }
    for (const auto& fn : kDegreeFunctions) {
        lua_pushcfunction(L, fn.func);
        lua_setfield(L, LUA_GLOBALSINDEX, fn.name);
    }
    lua_pushnumber(L, std::numbers::pi);
    lua_setfield(L, LUA_GLOBALSINDEX, "PI");
    lua_getfield(L, LUA_GLOBALSINDEX, "string");
    const int stringTable = lua_gettop(L);
    for (const auto& alias : kStringMethods) {
        copyField(L, alias, stringTable);
    }
    lua_pop(L, 1);
}

// --- the base globals (orig table 0x00A443A8) ---------------------------------------------------

// Where seterrorhandler keeps the function (the client: a registry reference at 0x00AF5770).
constexpr const char* kErrorHandlerKey = "ow.errorhandler";

int setglobal(lua_State* L) { // orig: 0x008168D0
    const char* name = luaL_checkstring(L, 1);
    lua_settop(L, 2);
    lua_setfield(L, LUA_GLOBALSINDEX, name);
    return 0;
}

int getglobal(lua_State* L) { // orig: 0x00816910; anything but a string or number gives nil
    if (lua_isstring(L, 1) == 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_getfield(L, LUA_GLOBALSINDEX, lua_tostring(L, 1));
    return 1;
}

int seterrorhandler(lua_State* L) { // orig: 0x008173C0
    if (lua_type(L, 1) != LUA_TFUNCTION) {
        return lua::raise(L, "Usage: seterrorhandler(errfunc)");
    }
    lua_settop(L, 1);
    lua_setfield(L, LUA_REGISTRYINDEX, kErrorHandlerKey);
    return 0;
}

int geterrorhandler(lua_State* L) { // orig: 0x00817420
    lua_getfield(L, LUA_REGISTRYINDEX, kErrorHandlerKey);
    return 1;
}

// debugload, debuginfo, debugprint, debugdump, debugbreak, debughook and debugtimestamp are one
// function in the client that does nothing (0x008E5250).
int doNothing(lua_State*) { return 0; }

// debugprofilestart/stop (0x00817350, 0x00817370): milliseconds since the last start.
int debugprofilestart(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(std::chrono::steady_clock::now().time_since_epoch().count()));
    lua_setfield(L, LUA_REGISTRYINDEX, "ow.profilestart");
    return 0;
}
int debugprofilestop(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, "ow.profilestart");
    const double start = lua_tonumber(L, -1);
    const double now = static_cast<double>(std::chrono::steady_clock::now().time_since_epoch().count());
    using Period = std::chrono::steady_clock::period;
    lua_pushnumber(L, (now - start) * 1000.0 * Period::num / Period::den);
    return 1;
}

// scrub(...) (0x00817BF0): booleans, numbers and strings pass, anything else becomes nil.
int scrub(lua_State* L) {
    const int n = lua_gettop(L);
    for (int i = 1; i <= n; ++i) {
        const int t = lua_type(L, i);
        if (t != LUA_TBOOLEAN && t != LUA_TNUMBER && t != LUA_TSTRING) {
            lua_pushnil(L);
            lua_replace(L, i);
        }
    }
    return n;
}

// debugstack([start[, top[, bottom]]]): the traceback as a string. The client formats its own
// (0x008178F0); this is Lua's, which has the same "file:line: in function" lines.
int debugstack(lua_State* L) {
    const auto level = luaL_optinteger(L, 1, 1);
    lua_getfield(L, LUA_GLOBALSINDEX, "debug");
    lua_getfield(L, -1, "traceback");
    lua_pushliteral(L, "");
    lua_pushinteger(L, level + 1); // not counting debugstack itself
    lua_call(L, 2, 1);
    return 1;
}

// debuglocals([level]) (orig: 0x00819A60): the stack's locals as one string, but only with the client's debug
// flag 0x00D3F79C; the release build (checked with the hook) returns nothing. FrameXML's error handler formats
// its result with %s, so an absent value would make the handler itself error; answer an empty string instead.
int debuglocals(lua_State* L) {
    lua_pushliteral(L, "");
    return 1;
}

constexpr std::array<luaL_Reg, 16> kBaseGlobals{
    luaL_Reg{.name = "setglobal", .func = setglobal},
    luaL_Reg{.name = "getglobal", .func = getglobal},
    luaL_Reg{.name = "seterrorhandler", .func = seterrorhandler},
    luaL_Reg{.name = "geterrorhandler", .func = geterrorhandler},
    luaL_Reg{.name = "debugload", .func = doNothing},
    luaL_Reg{.name = "debuginfo", .func = doNothing},
    luaL_Reg{.name = "debugprint", .func = doNothing},
    luaL_Reg{.name = "debugdump", .func = doNothing},
    luaL_Reg{.name = "debugbreak", .func = doNothing},
    luaL_Reg{.name = "debughook", .func = doNothing},
    luaL_Reg{.name = "debugtimestamp", .func = doNothing},
    luaL_Reg{.name = "debuglocals", .func = debuglocals},
    luaL_Reg{.name = "debugprofilestart", .func = debugprofilestart},
    luaL_Reg{.name = "debugprofilestop", .func = debugprofilestop},
    luaL_Reg{.name = "scrub", .func = scrub},
    luaL_Reg{.name = "debugstack", .func = debugstack},
};

void openBaseGlobals(lua_State* L) {
    for (const auto& fn : kBaseGlobals) {
        lua_pushcfunction(L, fn.func);
        lua_setfield(L, LUA_GLOBALSINDEX, fn.name);
    }
    // date, time and difftime: the client's own copies of os.date/os.time/os.difftime.
    lua_getfield(L, LUA_GLOBALSINDEX, "os");
    for (const char* name : {"date", "time", "difftime"}) {
        lua_getfield(L, -1, name);
        lua_setfield(L, LUA_GLOBALSINDEX, name);
    }
    lua_pop(L, 1);
}

// The message handler of every call (the client's securecall error handler 0x00819730): keep the
// message, then give it to the Lua error handler, whose own failure is kept too.
int onError(lua_State* L) {
    auto* shared = static_cast<ScriptVm::Shared*>(lua_touserdata(L, lua_upvalueindex(1)));
    const char* message = lua_tostring(L, 1);
    shared->record(message != nullptr ? message : "(error object is not a string)");
    lua_getfield(L, LUA_REGISTRYINDEX, kErrorHandlerKey);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, 1);
        if (lua_pcall(L, 1, 0, 0) != 0) {
            const char* inner = lua_tostring(L, -1);
            shared->record(std::string("error handler: ") + (inner != nullptr ? inner : "?"));
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }
    lua_settop(L, 1);
    return 1;
}

} // namespace

void ScriptVm::Shared::record(std::string message) {
    log::debug("ui: lua error: {}", message);
    if (errors.size() == kKeptErrors) {
        errors.pop_front();
    }
    errors.push_back(std::move(message));
    ++errorCount;
}

bool ScriptVm::call(int nargs, int nresults) {
    lua_State* L = m_state.get();
    const int function = lua_gettop(L) - nargs;
    lua_pushlightuserdata(L, m_shared.get());
    lua_pushcclosure(L, onError, 1);
    lua_insert(L, function);
    const bool ok = lua_pcall(L, nargs, nresults, function) == 0;
    if (!ok) {
        lua_pop(L, 1); // the message; the handler already kept it
    }
    lua_remove(L, function);
    return ok;
}

void ScriptVm::Closer::operator()(lua_State* L) const noexcept { lua_close(L); }

std::expected<ScriptVm, std::string> ScriptVm::create() {
    ScriptVm vm;
    vm.m_shared = std::make_unique<Shared>();
    vm.m_state.reset(luaL_newstate());
    lua_State* L = vm.m_state.get();
    if (L == nullptr) {
        return std::unexpected("cannot create a Lua state (out of memory)");
    }
    luaL_openlibs(L);
    ow_open_format_lib(L); // before openCompat copies string.format to the global format
    ow_open_bit_lib(L);
    ow_open_str_lib(L);
    ow_open_table_lib(L);
    ow_open_taint_lib(L);
    openBaseGlobals(L);
    openCompat(L);
    return vm;
}

bool ScriptVm::run(std::string_view code, std::string_view chunkName) {
    lua_State* L = m_state.get();
    const std::string name(chunkName);
    const auto scope = ow_taint_begin(L);
    bool ok = luaL_loadbuffer(L, code.data(), code.size(), name.c_str()) == 0;
    if (ok && !m_addOns.empty()) {
        const AddOnScope& addOn = m_addOns.back();
        ow_taint_set(L, addOn.taint);
        lua_pushlstring(L, addOn.name.data(), addOn.name.size());
        lua_rawgeti(L, LUA_REGISTRYINDEX, addOn.table);
        ok = call(2, 0);
    } else if (ok) {
        ok = call(0, 0);
    } else {
        // A compile error never reaches the Lua handler, as in the client: only the caller sees it.
        const char* message = lua_tostring(L, -1);
        m_shared->record(message != nullptr ? message : "(error object is not a string)");
        lua_pop(L, 1);
    }
    ow_taint_end(L, scope);
    return ok;
}

void ScriptVm::beginAddOn(std::string_view name, std::string_view taintName) {
    lua_State* L = m_state.get();
    lua_newtable(L);
    const int table = luaL_ref(L, LUA_REGISTRYINDEX);
    const std::string taint(taintName);
    m_addOns.push_back({
        .name = std::string(name),
        .table = table,
        .taint = taint.empty() ? OW_TAINT_SECURE : ow_taint_intern(L, taint.c_str()),
    });
}

void ScriptVm::endAddOn() {
    if (m_addOns.empty()) {
        return;
    }
    // The client pops its table once the load is done; what the files kept of it lives on.
    luaL_unref(m_state.get(), LUA_REGISTRYINDEX, m_addOns.back().table);
    m_addOns.pop_back();
}

void ScriptErrorLog::drain(const ScriptVm& vm, std::string_view prefix) {
    const std::size_t total = vm.errorCount();
    if (total == m_drained) {
        return;
    }
    const auto& kept = vm.errors();
    const std::size_t fresh = total - m_drained;
    if (fresh > kept.size()) {
        log::warn("{}: lua: {} errors not logged (only the last {} are kept)", prefix, fresh - kept.size(),
                  kept.size());
    }
    for (std::size_t i = kept.size() - std::min(fresh, kept.size()); i < kept.size(); ++i) {
        if (m_seen.contains(kept[i])) {
            continue;
        }
        if (m_seen.size() == kMaxSeen) {
            m_seen.clear();
        }
        m_seen.insert(kept[i]);
        log::warn("{}: lua: {}", prefix, kept[i]);
    }
    m_drained = total;
}

} // namespace ow::ui
