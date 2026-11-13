/// @file gossip_api.cpp
/// The gossip functions GossipFrame calls (T-0334), over FrameScript::Environment::gossip (gossip_frame.hpp).
/// docs/re/gossip.md.

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cmath>
#include <string>

namespace ow::ui {

namespace {

using lua::owner;
namespace uf = net::uf;

/// The option icons' names by the server's icon byte (0x00ACEF20). Rows 14, 15 and 21 are null pointers there
/// (Lua gets nil); past row 21 the client reads the registration table that follows as strings, which we do not:
/// nil too.
constexpr std::array<const char*, 22> kOptionIcons{
    "gossip", "vendor",       "taxi",       "trainer", "healer", "binder", "banker", "petition",
    "tabard", "battlemaster", "auctioneer", "gossip",  "gossip", "gossip", nullptr,  nullptr,
    "gossip", "gossip",       "gossip",     "gossip",  "gossip", nullptr,
};

GossipFrame& gossipOf(lua_State* L) { return owner(L).environment.gossip; }

/// An index argument as lua_isnumber accepts it, else `usage` is raised.
double indexArg(lua_State* L, const char* usage) {
    if (lua_isnumber(L, 1) == 0) {
        lua::raise(L, "{}", usage);
    }
    return lua_tonumber(L, 1);
}

// GetGossipText() (orig: 0x0058A900): the text buffer 0x00C00EF0.
int getGossipText(lua_State* L) {
    const std::string& text = gossipOf(L).text();
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

// GetNumGossipOptions() (orig: 0x0058A920): the menu's count (0x00C016FC).
int getNumGossipOptions(lua_State* L) {
    lua_pushnumber(L, gossipOf(L).optionCount());
    return 1;
}

// GetNumGossipAvailableQuests() / GetNumGossipActiveQuests() (orig: 0x0058A960 / 0x0058A9A0).
int getNumGossipAvailableQuests(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(gossipOf(L).quests(false).size()));
    return 1;
}
int getNumGossipActiveQuests(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(gossipOf(L).quests(true).size()));
    return 1;
}

// GetGossipOptions() (orig: 0x0058A9E0): text, icon name for each of the 32 rows that has an option.
int getGossipOptions(lua_State* L) {
    int pushed = 0;
    for (const auto& row : gossipOf(L).options()) {
        if (!row) {
            continue;
        }
        lua_checkstack(L, 2);
        lua_pushlstring(L, row->text.data(), row->text.size());
        const char* icon = row->icon < kOptionIcons.size() ? kOptionIcons[row->icon] : nullptr;
        if (icon != nullptr) {
            lua_pushstring(L, icon);
        } else {
            lua_pushnil(L);
        }
        pushed += 2;
    }
    return pushed;
}

// GetGossipAvailableQuests() (orig: 0x0058B3A0): title, level, trivial, daily (flags 0x1000), repeatable - 1 or nil.
int getGossipAvailableQuests(lua_State* L) {
    int pushed = 0;
    for (const auto* q : gossipOf(L).quests(false)) {
        lua_checkstack(L, 5);
        lua_pushlstring(L, q->title.data(), q->title.size());
        lua_pushnumber(L, q->level);
        lua::pushFlag(L, lua::isTrivialQuestLevel(L, q->level));
        lua::pushFlag(L, (q->flags & 0x1000) != 0);
        lua::pushFlag(L, q->repeatable);
        pushed += 5;
    }
    return pushed;
}

// GetGossipActiveQuests() (orig: 0x0058B490): title, level, trivial, complete - the quest log's (0x005DEEB0,
// 0x005E0EA0, 0x005E10B0).
int getGossipActiveQuests(lua_State* L) {
    int pushed = 0;
    for (const auto* q : gossipOf(L).quests(true)) {
        lua_checkstack(L, 4);
        lua_pushlstring(L, q->title.data(), q->title.size());
        lua_pushnumber(L, q->level);
        lua::pushFlag(L, lua::isTrivialQuestLevel(L, q->level));
        GameWorld* world = owner(L).environment.world;
        lua::pushFlag(L, world != nullptr && owner(L).environment.questLog.readyToHandIn(*world, q->id));
        pushed += 4;
    }
    return pushed;
}

// SelectGossipOption(index[, text[, confirmed]]) (orig: 0x0058B590 -> 0x0058AF10). The index is truncated
// (0x0088B9C0), the quests' are rounded.
int selectGossipOption(lua_State* L) {
    const auto index = static_cast<int>(indexArg(L, "Usage: SelectGossipOption(index)"));
    const char* text = lua_tostring(L, 2);
    const bool confirmed = lua_toboolean(L, 3) != 0;
    if (GameWorld* world = owner(L).environment.world) {
        lua::fireEvents(L, gossipOf(L).selectOption(*world, index - 1, text != nullptr ? text : "", confirmed));
    }
    return 0;
}

// SelectGossipAvailableQuest(index) / SelectGossipActiveQuest(index) (orig: 0x0058B600 / 0x0058B670).
int selectGossipAvailableQuest(lua_State* L) {
    const auto index = static_cast<int>(std::lround(indexArg(L, "Usage: SelectGossipAvailableQuest(index)")));
    if (GameWorld* world = owner(L).environment.world) {
        gossipOf(L).selectQuest(*world, index - 1, false);
    }
    return 0;
}
int selectGossipActiveQuest(lua_State* L) {
    const auto index = static_cast<int>(std::lround(indexArg(L, "Usage: SelectGossipActiveQuest(index)")));
    if (GameWorld* world = owner(L).environment.world) {
        gossipOf(L).selectQuest(*world, index - 1, true);
    }
    return 0;
}

// CloseGossip() (orig: 0x0058AA40): SetGossipNpc(0); nothing goes to the server.
int closeGossip(lua_State* L) {
    log::debug("ui: CloseGossip()");
    if (GameWorld* world = owner(L).environment.world) {
        lua::fireEvents(L, gossipOf(L).close(*world));
    }
    return 0;
}

// ForceGossip() (orig: 0x0058AB50): whether the NPC's creature record has type flag 0x08000000 (0x00715E10), as a
// boolean.
int forceGossip(lua_State* L) {
    bool force = false;
    if (const GameWorld* world = owner(L).environment.world) {
        if (const auto* npc = world->objects().find(gossipOf(L).npc()); npc != nullptr) {
            const auto* record = world->creature(*npc);
            force = record != nullptr && (record->typeFlags & 0x08000000) != 0;
        }
    }
    lua::pushBoolean(L, force ? 1 : 0);
    return 1;
}

constexpr auto kGossipGlobals = std::to_array<luaL_Reg>({
    {.name = "GetGossipText", .func = getGossipText},
    {.name = "GetNumGossipOptions", .func = getNumGossipOptions},
    {.name = "GetNumGossipAvailableQuests", .func = getNumGossipAvailableQuests},
    {.name = "GetNumGossipActiveQuests", .func = getNumGossipActiveQuests},
    {.name = "GetGossipOptions", .func = getGossipOptions},
    {.name = "GetGossipAvailableQuests", .func = getGossipAvailableQuests},
    {.name = "GetGossipActiveQuests", .func = getGossipActiveQuests},
    {.name = "SelectGossipOption", .func = selectGossipOption},
    {.name = "SelectGossipAvailableQuest", .func = selectGossipAvailableQuest},
    {.name = "SelectGossipActiveQuest", .func = selectGossipActiveQuest},
    {.name = "CloseGossip", .func = closeGossip},
    {.name = "ForceGossip", .func = forceGossip},
});

} // namespace

void FrameScript::registerGossipApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kGossipGlobals); }

} // namespace ow::ui
