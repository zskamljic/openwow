/// @file talent_api.cpp
/// The talent functions (T-0616): GetActiveTalentGroup, GetNumTalentGroups, SetActiveTalentGroup, GetNumTalentTabs,
/// GetTalentTabInfo, GetNumTalents, GetTalentInfo, GetTalentPrereqs, GetTalentLink, GetUnspentTalentPoints,
/// LearnTalent, AddPreviewTalentPoints, GetGroupPreviewTalentPointsSpent, ResetGroupPreviewTalentPoints,
/// LearnPreviewTalents. docs/re/ui-api-gaps.md.

#include "lua_helpers.hpp"

#include "ow/ui/game_world.hpp"

#include <cmath>
#include <cstdint>

namespace ow::ui {

namespace {

int getActiveTalentGroup(lua_State* L) {
    lua_pushnumber(L, 1.0);
    return 1;
}

int getNumTalentGroups(lua_State* L) {
    lua_pushnumber(L, 1.0);
    return 1;
}

int setActiveTalentGroup(lua_State* /*L*/) { return 0; }

int getNumTalentTabs(lua_State* L) {
    lua_pushnumber(L, 3.0);
    return 1;
}

int getTalentTabInfo(lua_State* L) {
    lua_pushstring(L, "");
    lua_pushstring(L, "");
    lua_pushnumber(L, 0.0);
    lua_pushnumber(L, 0.0);
    lua_pushnumber(L, 0.0);
    return 5;
}

int getNumTalents(lua_State* L) {
    lua_pushnumber(L, 0.0);
    return 1;
}

int getTalentInfo(lua_State* L) {
    lua_pushstring(L, "");
    lua_pushstring(L, "");
    lua_pushnumber(L, 1.0);
    lua_pushnumber(L, 1.0);
    lua_pushnumber(L, 0.0);
    lua_pushnumber(L, 0.0);
    lua_pushnumber(L, 0.0);
    lua::pushBoolean(L, false);
    lua::pushBoolean(L, true);
    lua_pushnumber(L, 0.0);
    return 10;
}

int getTalentPrereqs(lua_State* /*L*/) { return 0; }

int getTalentLink(lua_State* L) {
    lua_pushstring(L, "");
    return 1;
}

int getUnspentTalentPoints(lua_State* L) {
    lua_pushnumber(L, 0.0);
    return 1;
}

int learnTalent(lua_State* /*L*/) { return 0; }

int addPreviewTalentPoints(lua_State* /*L*/) { return 0; }

int getGroupPreviewTalentPointsSpent(lua_State* L) {
    lua_pushnumber(L, 0.0);
    return 1;
}

int resetGroupPreviewTalentPoints(lua_State* /*L*/) { return 0; }

int learnPreviewTalents(lua_State* /*L*/) { return 0; }

constexpr auto kTalentGlobals = std::to_array<luaL_Reg>({
    {.name = "GetActiveTalentGroup", .func = getActiveTalentGroup},
    {.name = "GetNumTalentGroups", .func = getNumTalentGroups},
    {.name = "SetActiveTalentGroup", .func = setActiveTalentGroup},
    {.name = "GetNumTalentTabs", .func = getNumTalentTabs},
    {.name = "GetTalentTabInfo", .func = getTalentTabInfo},
    {.name = "GetNumTalents", .func = getNumTalents},
    {.name = "GetTalentInfo", .func = getTalentInfo},
    {.name = "GetTalentPrereqs", .func = getTalentPrereqs},
    {.name = "GetTalentLink", .func = getTalentLink},
    {.name = "GetUnspentTalentPoints", .func = getUnspentTalentPoints},
    {.name = "LearnTalent", .func = learnTalent},
    {.name = "AddPreviewTalentPoints", .func = addPreviewTalentPoints},
    {.name = "GetGroupPreviewTalentPointsSpent", .func = getGroupPreviewTalentPointsSpent},
    {.name = "ResetGroupPreviewTalentPoints", .func = resetGroupPreviewTalentPoints},
    {.name = "LearnPreviewTalents", .func = learnPreviewTalents},
});

} // namespace

void FrameScript::registerTalentApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kTalentGlobals); }

} // namespace ow::ui
