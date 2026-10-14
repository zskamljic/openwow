/// @file script_vm.cpp

#include "ow/ui/script_vm.hpp"

#include "ow/core/log.hpp"

#include "ow_lua.h"

#include <cmath>
#include <numbers>

namespace ow::ui {

namespace {

// The globals the client's embedded Lua shim defines right after the C libraries (the exe carries
// it as source; docs/re/ui.md lists what it does). This is our own registration of the same names.
struct Alias {
    const char* global;
    const char* library;
    const char* function;
};
constexpr Alias kAliases[] = {
    {"foreach", "table", "foreach"}, {"foreachi", "table", "foreachi"},
    {"getn", "table", "getn"},       {"tinsert", "table", "insert"},
    {"tremove", "table", "remove"},  {"sort", "table", "sort"},
    {"wipe", "table", "wipe"},       {"abs", "math", "abs"},
    {"ceil", "math", "ceil"},        {"deg", "math", "deg"},
    {"exp", "math", "exp"},          {"floor", "math", "floor"},
    {"frexp", "math", "frexp"},      {"ldexp", "math", "ldexp"},
    {"log", "math", "log"},          {"log10", "math", "log10"},
    {"max", "math", "max"},          {"min", "math", "min"},
    {"mod", "math", "fmod"},         {"rad", "math", "rad"},
    {"random", "math", "random"},    {"sqrt", "math", "sqrt"},
    {"strbyte", "string", "byte"},   {"strchar", "string", "char"},
    {"strfind", "string", "find"},   {"format", "string", "format"},
    {"gmatch", "string", "gmatch"},  {"gsub", "string", "gsub"},
    {"strlen", "string", "len"},     {"strlower", "string", "lower"},
    {"strmatch", "string", "match"}, {"strrep", "string", "rep"},
    {"strrev", "string", "reverse"}, {"strsub", "string", "sub"},
    {"strupper", "string", "upper"},
};
// The other direction: string-library entries for the client's global string helpers.
constexpr Alias kStringMethods[] = {
    {"trim", "_G", "strtrim"}, {"split", "_G", "strsplit"}, {"join", "_G", "strjoin"}, {"replace", "_G", "strreplace"}};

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

constexpr luaL_Reg kDegreeFunctions[] = {
    {"sin", degreesIn<sinD>},    {"cos", degreesIn<cosD>},    {"tan", degreesIn<tanD>}, {"asin", degreesOut<asinD>},
    {"acos", degreesOut<acosD>}, {"atan", degreesOut<atanD>}, {"atan2", atan2Degrees}};

// target[alias.global] = _G[alias.library][alias.function]; `target` is an absolute stack index or
// LUA_GLOBALSINDEX (a pseudo-index, which pushes do not shift).
void copyField(lua_State* L, const Alias& alias, int target) {
    lua_getfield(L, LUA_GLOBALSINDEX, alias.library);
    lua_getfield(L, -1, alias.function);
    lua_setfield(L, target, alias.global);
    lua_pop(L, 1);
}

void openCompat(lua_State* L) {
    for (const auto& alias : kAliases) copyField(L, alias, LUA_GLOBALSINDEX);
    for (const auto& fn : kDegreeFunctions) {
        lua_pushcfunction(L, fn.func);
        lua_setfield(L, LUA_GLOBALSINDEX, fn.name);
    }
    lua_pushnumber(L, std::numbers::pi);
    lua_setfield(L, LUA_GLOBALSINDEX, "PI");
    lua_getfield(L, LUA_GLOBALSINDEX, "string");
    const int stringTable = lua_gettop(L);
    for (const auto& alias : kStringMethods) copyField(L, alias, stringTable);
    lua_pop(L, 1);
}

} // namespace

void ScriptVm::Closer::operator()(lua_State* L) const noexcept { lua_close(L); }

std::expected<ScriptVm, std::string> ScriptVm::create() {
    ScriptVm vm;
    vm.m_state.reset(luaL_newstate());
    lua_State* L = vm.m_state.get();
    if (L == nullptr) return std::unexpected("cannot create a Lua state (out of memory)");
    luaL_openlibs(L);
    ow_open_bit_lib(L);
    ow_open_str_lib(L);
    ow_open_table_lib(L);
    ow_open_taint_lib(L);
    openCompat(L);
    return vm;
}

bool ScriptVm::run(std::string_view code, std::string_view chunkName) {
    lua_State* L = m_state.get();
    const std::string name(chunkName);
    const auto scope = ow_taint_begin(L);
    bool ok = luaL_loadbuffer(L, code.data(), code.size(), name.c_str()) == 0 && lua_pcall(L, 0, 0, 0) == 0;
    if (!ok) {
        const char* message = lua_tostring(L, -1);
        m_errors.emplace_back(message != nullptr ? message : "(error object is not a string)");
        log::debug("ui: lua error: {}", m_errors.back());
        lua_pop(L, 1);
    }
    ow_taint_end(L, scope);
    return ok;
}

} // namespace ow::ui
