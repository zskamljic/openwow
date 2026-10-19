/// @file glue_api.cpp
/// Global Lua functions frames need: CreateFrame (orig table 0x00AF5848, in the glue and the game
/// alike) and the glue screens' API (GlueXML: 0x00AC3E00 and the realm/character tables, registered
/// by 0x004DA5F0). Functions that need systems openwow does not have here yet (the login state,
/// the realm list, the character list) answer as the client does before it has connected.

#include "ow/ui/frame_script.hpp"

#include "ow/core/cvar.hpp"

#include "ow_lua.h"

#include <cstdio>
#include <expected>
#include <span>
#include <string>

namespace ow::ui {

namespace {

FrameScript& owner(lua_State* L) { return *static_cast<FrameScript*>(lua_touserdata(L, lua_upvalueindex(1))); }

// CreateFrame(type[, name[, parent[, inherits]]])
int createFrame(lua_State* L) {
    FrameScript& script = owner(L);
    const char* type = luaL_checkstring(L, 1);
    const char* name = luaL_optstring(L, 2, "");
    Frame* parent = nullptr;
    if (!lua_isnoneornil(L, 3)) {
        ScriptObject* object = FrameScript::toObject(L, 3);
        if (object == nullptr || !object->isFrame()) return luaL_error(L, "CreateFrame: Couldn't find 'this' in parent object");
        parent = static_cast<Frame*>(object);
    }
    const char* inherits = luaL_optstring(L, 4, "");
    if (script.registry().frameType(type).empty()) return luaL_error(L, "CreateFrame: Unknown frame type '%s'", type);
    Frame* frame = script.createFrameFromLua ? script.createFrameFromLua(type, name, parent, inherits) : nullptr;
    if (frame == nullptr) return luaL_error(L, "CreateFrame: couldn't create a %s", type);
    script.push(*frame);
    return 1;
}

void registerGlobals(lua_State* L, FrameScript& script, std::span<const luaL_Reg> functions) {
    for (const auto& f : functions) {
        lua_pushlightuserdata(L, &script);
        lua_pushcclosure(L, f.func, 1);
        lua_setfield(L, LUA_GLOBALSINDEX, f.name);
    }
}

// --- answers that need no state ----------------------------------------------------------------

int pushNil(lua_State* L) {
    lua_pushnil(L);
    return 1;
}
int pushOne(lua_State* L) {
    lua_pushnumber(L, 1);
    return 1;
}
int pushZero(lua_State* L) {
    lua_pushnumber(L, 0);
    return 1;
}
int nothing(lua_State*) { return 0; }

// --- the client ----------------------------------------------------------------------------------

// GetBuildInfo (orig: 0x004DBE60): the VERSION and RELEASE_BUILD global strings, then the version,
// the build and its date.
int getBuildInfo(lua_State* L) {
    for (const char* key : {"VERSION", "RELEASE_BUILD"}) {
        lua_getfield(L, LUA_GLOBALSINDEX, key);
        if (!lua_isstring(L, -1)) {
            lua_pop(L, 1);
            lua_pushstring(L, key);
        }
    }
    lua_pushstring(L, "3.3.5");
    lua_pushstring(L, "12340");
    lua_pushstring(L, "Jun 24 2010");
    return 5;
}
int getLocale(lua_State* L) { // orig: 0x004DBFD0
    lua_pushstring(L, owner(L).environment.locale.c_str());
    return 1;
}
int getClientExpansionLevel(lua_State* L) { // orig: 0x004DCBF0: the expansion plus one
    lua_pushnumber(L, owner(L).environment.expansion + 1);
    return 1;
}
int getAccountExpansionLevel(lua_State* L) { // orig: 0x004DDC20: what the login said; the client's own before
    lua_pushnumber(L, owner(L).environment.expansion);
    return 1;
}
int getScreenWidth(lua_State* L) { // orig: 0x004DCC20, in UI units
    lua_pushnumber(L, owner(L).environment.screenWidth);
    return 1;
}
int getScreenHeight(lua_State* L) {
    lua_pushnumber(L, owner(L).environment.screenHeight);
    return 1;
}

// --- CVars ---------------------------------------------------------------------------------------

// GetCVar(name) (orig: 0x004DDD10): the value as a string; an unknown name is an error.
int getCVar(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    core::CVarRegistry* cvars = owner(L).environment.cvars;
    const auto value = cvars != nullptr ? cvars->getString(name) : std::unexpected(std::string{});
    if (!value) { std::fprintf(stderr, "MISSINGCVAR %s\n", name); lua_pushstring(L, "0"); return 1; }
    lua_pushlstring(L, value->data(), value->size());
    return 1;
}
// GetCVarBool(name) (orig: 0x004DDD90): 1 or nil, and nil for an unknown name.
int getCVarBool(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    core::CVarRegistry* cvars = owner(L).environment.cvars;
    const auto value = cvars != nullptr ? cvars->getBool(name) : std::unexpected(std::string{});
    if (!value) std::fprintf(stderr, "MISSINGCVAR %s\n", name);
    if (value && *value)
        lua_pushnumber(L, 1);
    else
        lua_pushnil(L);
    return 1;
}
int setCVar(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* value = luaL_checkstring(L, 2);
    core::CVarRegistry* cvars = owner(L).environment.cvars;
    if (cvars == nullptr || !cvars->set(name, value)) std::fprintf(stderr, "MISSINGCVAR %s\n", name);
    return 0;
}
// GetSavedAccountName (orig: 0x004DD5D0): the accountName CVar.
int getSavedAccountName(lua_State* L) {
    core::CVarRegistry* cvars = owner(L).environment.cvars;
    const auto value = cvars != nullptr ? cvars->getString("accountName") : std::unexpected(std::string{});
    lua_pushstring(L, value ? value->c_str() : "");
    return 1;
}

constexpr luaL_Reg kFrameGlobals[] = {{"CreateFrame", createFrame}};

// The glue screens' functions (orig: 0x00AC3E00 and the character/realm/options tables). Before
// openwow's glue screens are wired to the network (T-0114 onwards) they answer as the client does
// before it has connected: no characters, no realms, not a trial, no saved data.
constexpr luaL_Reg kGlueGlobals[] = {
    {"GetBuildInfo", getBuildInfo},
    {"GetLocale", getLocale},
    {"GetClientExpansionLevel", getClientExpansionLevel},
    {"GetAccountExpansionLevel", getAccountExpansionLevel},
    {"IsWindowsClient", pushOne}, // what the Windows client answers (0x004DCE40); the Mac/Linux ones say nil
    {"IsMacClient", pushNil},
    {"IsLinuxClient", pushNil},
    {"GetScreenWidth", getScreenWidth},
    {"GetScreenHeight", getScreenHeight},
    {"GetCVar", getCVar},
    {"GetCVarBool", getCVarBool},
    {"SetCVar", setCVar},
    {"GetSavedAccountName", getSavedAccountName},
    {"IsShiftKeyDown", pushNil},
    {"IsStreamingMode", pushNil},
    {"IsStreamingTrial", pushNil},
    {"IsTrialAccount", pushNil},
    {"IsConsoleActive", pushNil},
    {"IsConnectedToServer", pushNil},
    {"GetNumCharacters", pushZero},
    {"SetCharSelectModelFrame", nothing},
    {"SetCharCustomizeFrame", nothing},
    {"IsStereoVideoAvailable", pushNil},
    {"GetCurrentResolution", pushOne},
    {"GetCurrentMultisampleFormat", pushOne},
    {"GetScreenResolutions", pushNil},
    {"GetMultisampleFormats", pushNil},
};

} // namespace

void FrameScript::registerFrameGlobals() { registerGlobals(state(), *this, kFrameGlobals); }

void FrameScript::registerGlueApi() { registerGlobals(state(), *this, kGlueGlobals); }

} // namespace ow::ui
