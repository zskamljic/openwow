/// @file glue_api.cpp
/// Global Lua functions frames need: CreateFrame (orig table 0x00AF5848, in the glue and the game
/// alike) and the glue screens' API (GlueXML: 0x00AC3E00 and the realm/character tables, registered
/// by 0x004DA5F0). Functions that need systems openwow does not have here yet (the login state,
/// the realm list, the character list) answer as the client does before it has connected.

#include "lua_helpers.hpp"

#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"

#include <array>
#include <expected>
#include <span>
#include <string>

namespace ow::ui {

namespace {

using lua::accept, lua::owner, lua::returnNil, lua::returnOne, lua::returnZero;

// CreateFrame(type[, name[, parent[, inherits]]])
int createFrame(lua_State* L) {
    FrameScript const& script = owner(L);
    const char* type = luaL_checkstring(L, 1);
    const char* name = luaL_optstring(L, 2, "");
    Frame* parent = nullptr;
    if (!lua_isnoneornil(L, 3)) {
        ScriptObject* object = FrameScript::toObject(L, 3);
        if (object == nullptr || !object->isFrame())
            return luaL_error(L, "CreateFrame: Couldn't find 'this' in parent object");
        parent = static_cast<Frame*>(object);
    }
    const char* inherits = luaL_optstring(L, 4, "");
    if (script.registry().frameType(type).empty()) return luaL_error(L, "CreateFrame: Unknown frame type '%s'", type);
    Frame* frame = script.frameFactory != nullptr
                       ? script.frameFactory->createFrameFromLua(type, name, parent, inherits)
                       : nullptr;
    if (frame == nullptr) return luaL_error(L, "CreateFrame: couldn't create a %s", type);
    script.push(*frame);
    return 1;
}

// --- the client ----------------------------------------------------------------------------------

// GetBuildInfo (orig: 0x004DBE60): the VERSION and RELEASE_BUILD global strings, then the version,
// the build and its date.
int getBuildInfo(lua_State* L) {
    for (const char* key : {"VERSION", "RELEASE_BUILD"}) {
        lua_getfield(L, LUA_GLOBALSINDEX, key);
        if (lua_isstring(L, -1) == 0) {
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
    core::CVarRegistry const* cvars = owner(L).environment.cvars;
    const auto value = cvars != nullptr ? cvars->getString(name) : std::unexpected(std::string{});
    if (!value) {
        log::warn("ui: MISSINGCVAR {}", name);
        lua_pushstring(L, "0");
        return 1;
    }
    lua_pushlstring(L, value->data(), value->size());
    return 1;
}
// GetCVarBool(name) (orig: 0x004DDD90): 1 or nil, and nil for an unknown name.
int getCVarBool(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    core::CVarRegistry const* cvars = owner(L).environment.cvars;
    const auto value = cvars != nullptr ? cvars->getBool(name) : std::unexpected(std::string{});
    if (!value) log::warn("ui: MISSINGCVAR {}", name);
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
    if (cvars == nullptr || !cvars->set(name, value)) log::warn("ui: MISSINGCVAR {}", name);
    return 0;
}
// GetCVarDefault (orig: 0x004DDE10): the client's answer is the value the CVar was *registered*
// with, i.e. its static storage before config-cache.wtf overwrites it. We do not model a default
// (CVars are registered without one), so this answers with the current value - which is what the
// options panel shows as "default" - and nil for an unknown name.
int getCVarDefault(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    core::CVarRegistry const* cvars = owner(L).environment.cvars;
    const auto value = cvars != nullptr ? cvars->getString(name) : std::unexpected(std::string{});
    if (!value) {
        log::warn("ui: MISSINGCVAR {}", name);
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L, value->data(), value->size());
    return 1;
}
// GetCVarMin / GetCVarMax (orig: 0x004DDEA0, 0x004DDF80): the glue knows a range for two CVars only,
// extShadowQuality (from 0; its top depends on the hardware, not modelled: nil) and farclip (177 to
// 1277); any other CVar answers nil. An unknown name is an error in the client; like GetCVarDefault
// we warn and answer nil, since a host may run without CVars.
int cvarBound(lua_State* L, bool maximum) {
    const char* name = luaL_checkstring(L, 1);
    const core::CVarRegistry* cvars = owner(L).environment.cvars;
    if (cvars == nullptr || !cvars->getString(name)) {
        log::warn("ui: MISSINGCVAR {}", name);
    }
    if (core::iequals(name, "farclip")) {
        lua_pushnumber(L, maximum ? 1277.0 : 177.0);
    } else if (core::iequals(name, "extShadowQuality") && !maximum) {
        lua_pushnumber(L, 0.0);
    } else {
        lua_pushnil(L);
    }
    return 1;
}
int getCVarMin(lua_State* L) { return cvarBound(L, false); }
int getCVarMax(lua_State* L) { return cvarBound(L, true); }
// GetSavedAccountName (orig: 0x004DD5D0): the accountName CVar.
int getSavedAccountName(lua_State* L) {
    core::CVarRegistry const* cvars = owner(L).environment.cvars;
    const auto value = cvars != nullptr ? cvars->getString("accountName") : std::unexpected(std::string{});
    lua_pushstring(L, value ? value->c_str() : "");
    return 1;
}

// SetSavedAccountName("name"): the accountName CVar, which GetSavedAccountName reads back.
int setSavedAccountName(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: SetSavedAccountName(\"accountName\")");
    }
    core::CVarRegistry* cvars = owner(L).environment.cvars;
    if (cvars == nullptr || !cvars->set("accountName", lua_tostring(L, 1))) {
        log::warn("ui: MISSINGCVAR accountName");
    }
    return 0;
}

// SetUsesToken(0 | 1): whether the account logs in with an authenticator token; openwow has none to send.
int setUsesToken(lua_State* L) {
    if (lua_isnoneornil(L, 1)) {
        return lua::raise(L, "Usage: SetUsesToken( 0 | 1 )");
    }
    return 0;
}

// --- the video mode the client would offer ---------------------------------------------------------

// GetScreenResolutions (orig: 0x0054F430) and GetCurrentResolution (orig: 0x0054F4A0): "WxH"
// strings, one per display mode. Enumerating the display's modes needs the app layer's SDL
// (SDL_GetDisplayModes), so we offer the window's own resolution: the shape is what the video panel
// needs, and a one-entry dropdown is what it builds from it.
int pushResolution(lua_State* L) {
    const auto& env = owner(L).environment;
    lua_pushfstring(L, "%dx%d", env.pixelWidth, env.pixelHeight);
    return 1;
}
// GetMultisampleFormats (orig: 0x0054F820): triples of colour bits, depth bits and sample count,
// one per format the client can create. Our swapchain is 32-bit colour, 24-bit depth, no MSAA.
// GetCurrentMultisampleFormat (0x0054F8B0) is a format *id* for the same list, which is 1 here.
int getMultisampleFormats(lua_State* L) {
    lua_pushnumber(L, 32); // colour bits
    lua_pushnumber(L, 24); // depth bits
    lua_pushnumber(L, 0);  // samples per pixel
    return 3;
}

// GetRefreshRates (orig: 0x0054F690): the refresh rates, in Hz, that go with the current
// resolution. The client lists every rate the display offers for the mode; like the resolutions we
// offer one, the rate the window runs at (Environment::refreshRate, which the host fills in).
int getRefreshRates(lua_State* L) {
    lua_pushnumber(L, owner(L).environment.refreshRate);
    return 1;
}

// The sound system's driver list (orig: 0x00985C70 and friends, the table at 0x00AF58B8). There is
// no sound yet (T-0127), but the panel builds its dropdown from this list and needs an entry to
// select, so there is one: the system's default output, which is what a sound backend would open.
int getNumOutputDrivers(lua_State* L) {
    lua_pushnumber(L, 1);
    return 1;
}
int getOutputDriverNameByIndex(lua_State* L) {
    lua_pushstring(L, "System Default");
    return 1;
}
int getNumInputDrivers(lua_State* L) {
    lua_pushnumber(L, 0);
    return 1;
}
int getInputDriverNameByIndex(lua_State* L) {
    lua_pushnil(L);
    return 1;
}

// SetCurrentScreen("screen") (orig: 0x004DC000): the client also loads the screen's background model.
int setCurrentScreen(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: SetCurrentScreen(\"screen\")");
    }
    owner(L).environment.currentScreen = lua_tostring(L, 1);
    return 0;
}
// PlayGlueMusic("filename") (orig: 0x004DC070); there is no glue music yet.
int playGlueMusic(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: PlayGlueMusic(\"filename\")");
    }
    return 0;
}

// PlaySound("sound"): a SoundEntries name; there is no sound yet (T-0127).
int playSound(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: PlaySound(\"sound\")");
    }
    return 0;
}

// PlayGlueAmbience("sound name"[, fade in time]); there is no glue sound yet.
int playGlueAmbience(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: PlayGlueAmbience("sound name", "(optional)fade in time"))");
    }
    return 0;
}
// GetServerName(): the realm last played on (the realmName CVar), then whether it is PvP, RP and down;
// nil without one (the original: "Paradise", nil, nil, 1 on its test install, T-0239).
int getServerName(lua_State* L) {
    const core::CVarRegistry* cvars = owner(L).environment.cvars;
    const auto name = cvars != nullptr ? cvars->getString("realmName") : std::unexpected(std::string{});
    if (!name || name->empty()) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L, name->data(), name->size());
    lua_pushnil(L);
    lua_pushnil(L);
    lua_pushnil(L);
    return 4;
}

// What the video options read of the device: anisotropy, pixel shaders, vertex shaders, trilinear
// filtering, triple buffering, the anisotropy limit, a hardware cursor (the original's answers on a
// current GPU, T-0239).
int getVideoCaps(lua_State* L) {
    for (const double cap : {1.0, 1.0, 1.0, 1.0, 1.0, 16.0, 1.0}) {
        lua_pushnumber(L, cap);
    }
    return 7;
}

// DefaultServerLogin(account, password) (orig: Script_DefaultServerLogin 0x004DC260): the host logs in
// (orig: 0x004D8A30) and reports through the status dialog events.
int defaultServerLogin(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: DefaultServerLogin("accountName", "password"))");
    }
    std::string account = lua_tostring(L, 1);
    std::string password = lua_tostring(L, 2);
    if (const FrameScript& script = owner(L); script.serverLogin) {
        script.serverLogin(std::move(account), std::move(password));
    }
    return 0;
}
// CancelLogin, and StatusDialogClick (orig: 0x004DC500, the status dialog's button): stop a login in flight.
int cancelLogin(lua_State* L) {
    if (const FrameScript& script = owner(L); script.cancelLogin) {
        script.cancelLogin();
    }
    return 0;
}

// QuitGame: the host closes the window.
int quitGame(lua_State* L) {
    if (const FrameScript& script = owner(L); script.quitGame) {
        script.quitGame();
    }
    return 0;
}

constexpr auto kFrameGlobals = std::to_array<luaL_Reg>({{.name = "CreateFrame", .func = createFrame}});

// The video options (orig: the table at 0x00ACD320, registered by 0x0054EC00) and the sound drivers
// (0x00985EA0): the glue and the game register the same functions.
constexpr auto kOptionsGlobals = std::to_array<luaL_Reg>({
    {.name = "GetScreenResolutions", .func = pushResolution},
    {.name = "GetCurrentResolution", .func = returnOne}, // orig 0x0054F4A0: an index into GetScreenResolutions
    {.name = "GetRefreshRates", .func = getRefreshRates},
    {.name = "GetMultisampleFormats", .func = getMultisampleFormats},
    {.name = "GetCurrentMultisampleFormat", .func = returnOne},
    {.name = "SetMultisampleFormat", .func = accept},
    {.name = "GetVideoCaps", .func = getVideoCaps},
    // The original answers 0 and 1 at its defaults (checked live, T-0239); both are set through CVars.
    {.name = "GetGamma", .func = returnZero},
    {.name = "GetTerrainMip", .func = returnOne},
    {.name = "IsStereoVideoAvailable", .func = returnNil}, // orig: 0x0054EF90, the device's stereo cap: none
    {.name = "IsPlayerResolutionAvailable", .func = returnOne},
    {.name = "Sound_GameSystem_GetNumOutputDrivers", .func = getNumOutputDrivers},
    {.name = "Sound_GameSystem_GetOutputDriverNameByIndex", .func = getOutputDriverNameByIndex},
    {.name = "Sound_GameSystem_GetNumInputDrivers", .func = getNumInputDrivers},
    {.name = "Sound_GameSystem_GetInputDriverNameByIndex", .func = getInputDriverNameByIndex},
    // The voice chat system's drivers (orig: 0x00985A20, 0x00985AE0): the same device lists.
    {.name = "Sound_ChatSystem_GetNumInputDrivers", .func = getNumInputDrivers},
    {.name = "Sound_ChatSystem_GetInputDriverNameByIndex", .func = getInputDriverNameByIndex},
    {.name = "Sound_ChatSystem_GetNumOutputDrivers", .func = getNumOutputDrivers},
    {.name = "Sound_ChatSystem_GetOutputDriverNameByIndex", .func = getOutputDriverNameByIndex},
});

// The glue screens' functions (orig: 0x00AC3E00 and the character/realm/options tables). Before
// openwow's glue screens are wired to the network (T-0114 onwards) they answer as the client does
// before it has connected: no characters, no realms, not a trial, no saved data.
constexpr std::array<luaL_Reg, 51> kGlueGlobals{{
    {.name = "GetBuildInfo", .func = getBuildInfo},
    {.name = "GetLocale", .func = getLocale},
    {.name = "GetClientExpansionLevel", .func = getClientExpansionLevel},
    {.name = "GetAccountExpansionLevel", .func = getAccountExpansionLevel},
    {
        .name = "IsWindowsClient",
        .func = returnOne,
    }, // what the Windows client answers (0x004DCE40); the Mac/Linux ones say nil
    {.name = "IsMacClient", .func = returnNil},
    {.name = "IsLinuxClient", .func = returnNil},
    {.name = "GetScreenWidth", .func = getScreenWidth},
    {.name = "GetScreenHeight", .func = getScreenHeight},
    {.name = "GetCVar", .func = getCVar},
    {.name = "GetCVarBool", .func = getCVarBool},
    {.name = "SetCVar", .func = setCVar},
    {.name = "GetSavedAccountName", .func = getSavedAccountName},
    {.name = "GetCVarDefault", .func = getCVarDefault},
    {.name = "GetCVarMin", .func = getCVarMin},
    {.name = "GetCVarMax", .func = getCVarMax},
    {.name = "IsShiftKeyDown", .func = returnNil},
    {.name = "IsStreamingMode", .func = returnNil},
    {.name = "IsStreamingTrial", .func = returnNil},
    {.name = "IsTrialAccount", .func = returnNil},
    {.name = "IsConsoleActive", .func = returnNil},
    {.name = "IsConnectedToServer", .func = returnNil},
    {.name = "GetNumCharacters", .func = returnZero},
    {.name = "SetCharSelectModelFrame", .func = accept},
    {.name = "SetCharCustomizeFrame", .func = accept},
    {.name = "SetCurrentScreen", .func = setCurrentScreen},
    {.name = "PlayGlueMusic", .func = playGlueMusic},
    // Nothing changed that needs a restart (the original answers nil and, with that, nothing; checked
    // live, T-0239; orig: 0x004DCF30, 0x004DE1F0).
    {.name = "ShowChangedOptionWarnings", .func = returnNil},
    {.name = "GetChangedOptionWarnings", .func = accept},
    {.name = "IsSystemSupported", .func = returnOne}, // orig: 0x004DD540 (SSE present)
    {.name = "PlayGlueAmbience", .func = playGlueAmbience},
    {.name = "StopGlueAmbience", .func = accept},
    // The agreements (the client keeps them in the readEULA, readTOS, ... CVars). openwow shows none
    // of Blizzard's, so all are answered as the original answers once they were accepted: EULA and TOS
    // 1, the three the 3.3.5a glue only shows behind a flag nil (checked live, T-0239).
    {.name = "EULAAccepted", .func = returnOne},
    {.name = "TOSAccepted", .func = returnOne},
    {.name = "TerminationWithoutNoticeAccepted", .func = returnNil},
    {.name = "ScanningAccepted", .func = returnNil},
    {.name = "ContestAccepted", .func = returnNil},
    {.name = "IsScanDLLFinished", .func = returnOne}, // the original's answer: no scan DLL to wait for
    {.name = "GetServerName", .func = getServerName},
    {.name = "DefaultServerLogin", .func = defaultServerLogin},
    {.name = "SetSavedAccountName", .func = setSavedAccountName},
    {.name = "SetUsesToken", .func = setUsesToken},
    {.name = "GetUsesToken", .func = returnNil}, // no authenticator token (SetUsesToken keeps none)
    {.name = "PlaySound", .func = playSound},
    {.name = "SetSavedAccountList", .func = accept},      // the Battle.net account list (WoWAccountSelect): none kept
    {.name = "GetNumAddOns", .func = returnZero},         // no addons are loaded yet
    {.name = "StopAllSFX", .func = accept},               // StopAllSFX(fade seconds): there is no sound yet
    {.name = "ReadyForAccountDataTimes", .func = accept}, // asks the realm for the account data times; none kept
    {.name = "CancelLogin", .func = cancelLogin},
    {.name = "QuitGame", .func = quitGame},
    {.name = "StatusDialogClick", .func = cancelLogin},
}};

} // namespace

void FrameScript::registerFrameGlobals() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kFrameGlobals); }

void FrameScript::registerOptionsApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kOptionsGlobals); }

void FrameScript::registerGlueApi() {
    registerOptionsApi();
    lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kGlueGlobals);
}

} // namespace ow::ui
