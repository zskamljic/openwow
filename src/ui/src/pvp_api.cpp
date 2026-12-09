/// @file pvp_api.cpp
/// PVP-related Lua API functions for the game UI

#include "lua_helpers.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace ow::ui {

namespace {

// CloseBattlefield() - Closes the battlefield frame (orig: Script_CloseBattlefield 0x00549B40)
int closeBattlefield(lua_State* L) {
    // The original implementation:
    // FrameScript_SignalEvent(0x19c, 0);
    // GameUI_ReleaseNpcUnit(&DAT_00bea568, 0);
    // DAT_00bea568 = 0;
    // DAT_00bea56c = 0;

    // For now, just hide the PVP frame
    lua_getfield(L, LUA_GLOBALSINDEX, "PVPBattlegroundFrame");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        return 0;
    }
    lua_getfield(L, -1, "Hide");
    lua_pushvalue(L, -2); // Push the frame as first argument
    lua_pcall(L, 1, 0, 0);
    lua_pop(L, 1); // Pop the frame

    return 0;
}

// GetNumArenaTeamMembers(teamId, showOffline) (orig: Script_GetNumArenaTeamMembers 0x005A2930)
int getNumArenaTeamMembers(lua_State* L) {
    [[maybe_unused]] const int teamId = lua::checkInt(L, 1, R"(Usage: GetNumArenaTeamMembers(teamId [, showOffline]))");
    [[maybe_unused]] const bool showOffline = lua_toboolean(L, 2) != 0;

    // For now, return 0 as we don't have arena team data yet
    lua_pushinteger(L, 0);
    return 1;
}

// GetArenaTeamRosterInfo(teamId, index) (orig: Script_GetArenaTeamRosterInfo 0x005A2FC0)
int getArenaTeamRosterInfo(lua_State* L) {
    [[maybe_unused]] const int teamId = lua::checkInt(L, 1, R"(Usage: GetArenaTeamRosterInfo(teamId, index))");
    [[maybe_unused]] const int index = lua::checkInt(L, 2, R"(Usage: GetArenaTeamRosterInfo(teamId, index))");

    // For now, return nil values as we don't have arena team data yet
    for (int i = 0; i < 8; ++i) {
        lua_pushnil(L);
    }
    return 8;
}

// GetArenaTeamRosterSelection(teamId) (orig: Script_GetArenaTeamRosterSelection 0x005A3410)
int getArenaTeamRosterSelection(lua_State* L) {
    [[maybe_unused]] const int teamId = lua::checkInt(L, 1, R"(Usage: GetArenaTeamRosterSelection(teamId))");

    // For now, return 0 as we don't have arena team data yet
    lua_pushinteger(L, 0);
    return 1;
}

// SetArenaTeamRosterSelection(teamId, index) (orig: Script_SetArenaTeamRosterSelection 0x005A3370)
int setArenaTeamRosterSelection(lua_State* L) {
    [[maybe_unused]] const int teamId = lua::checkInt(L, 1, R"(Usage: SetArenaTeamRosterSelection(teamId, index))");
    [[maybe_unused]] const int index = lua::checkInt(L, 2, R"(Usage: SetArenaTeamRosterSelection(teamId, index))");

    // For now, do nothing as we don't have arena team data yet
    return 0;
}

// ArenaTeamRoster(teamId) (orig: Script_ArenaTeamRoster 0x005A3CF0)
int arenaTeamRoster(lua_State* L) {
    [[maybe_unused]] const int teamId = lua::checkInt(L, 1, R"(Usage: ArenaTeamRoster(teamId))");

    // For now, do nothing as we don't have arena team data yet
    return 0;
}

// IsInArenaTeam(teamId) (orig: Script_IsInArenaTeam 0x0060DBF0)
int isInArenaTeam(lua_State* L) {
    [[maybe_unused]] const int teamId = lua::checkInt(L, 1, R"(Usage: IsInArenaTeam(teamId))");

    // For now, return false as we don't have arena team data yet
    lua::pushBoolean(L, false);
    return 1;
}

constexpr auto kPvpGlobals = std::to_array<luaL_Reg>({
    {.name = "CloseBattlefield", .func = closeBattlefield},
    {.name = "GetNumArenaTeamMembers", .func = getNumArenaTeamMembers},
    {.name = "GetArenaTeamRosterInfo", .func = getArenaTeamRosterInfo},
    {.name = "GetArenaTeamRosterSelection", .func = getArenaTeamRosterSelection},
    {.name = "SetArenaTeamRosterSelection", .func = setArenaTeamRosterSelection},
    {.name = "ArenaTeamRoster", .func = arenaTeamRoster},
    {.name = "IsInArenaTeam", .func = isInArenaTeam},
});

} // namespace

void FrameScript::registerPvpApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kPvpGlobals); }

} // namespace ow::ui
