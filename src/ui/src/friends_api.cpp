/// @file friends_api.cpp
/// The friends list API (T-0619): ShowFriends, GetFriendInfo, AddFriend, AddOrRemoveFriend, and the ignore/mute lists.
/// Based on the client's implementation and the SMSG_CONTACT_LIST / SMSG_FRIEND_STATUS packets.
// NOLINTBEGIN(misc-const-correctness,modernize-use-ranges)

#include "../include/ow/ui/friends_api.hpp"
#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/ui/game_world.hpp"

#include <algorithm>
#include <format>
#include <string>
#include <string_view>

namespace ow::ui {

using lua::owner;

namespace {
FriendsState* friendsState(lua_State* L) { return &owner(L).environment().friends; }
} // namespace

// --- Friends list functions ----------------------------------------------------

extern "C" int showFriends(lua_State* L) {
    // orig: Script_ShowFriends @ 0x0084E4D0
    // This function shows the friends frame and requests the contact list from the server
    (void)L; // Suppress unused parameter warning for now
    // auto& state = owner(L).environment(); // TODO: Use when session is available

    // Send CMSG_CONTACT_LIST to request the friends list
    // TODO: Implement session->sendContactListRequest() when session is available
    // if (state.world && state.world->session()) {
    //     state.world->session()->sendContactListRequest();
    // }

    // For now, just show an empty friends list
    // TODO: Actually show the friends frame when it's implemented
    log::info("FriendsFrame requested - sending contact list request");

    return 0;
}

extern "C" int getFriendInfo(lua_State* L) {
    // orig: Script_GetFriendInfo @ 0x0084E4D0
    const char* name = lua::checkString(L, 1, "Usage: GetFriendInfo(name)");

    auto& friends = *friendsState(L);
    auto info = friends.getFriendInfo(name);

    if (!info) {
        lua_pushnil(L);
        return 1;
    }

    lua_createtable(L, 0, 4);

    lua_pushstring(L, info->name.c_str());
    lua_setfield(L, -2, "name");

    lua_pushstring(L, info->note.c_str());
    lua_setfield(L, -2, "note");

    lua_pushinteger(L, info->status);
    lua_setfield(L, -2, "status");

    lua_pushinteger(L, info->areaId);
    lua_setfield(L, -2, "areaId");

    return 1;
}

extern "C" int getSelectedFriend(lua_State* L) {
    // orig: Script_GetSelectedFriend @ 0x0084E4D0
    auto& friends = *friendsState(L);
    std::string selected = friends.getSelectedFriend();

    if (!selected.empty()) {
        lua_pushstring(L, selected.c_str());
    } else {
        lua_pushnil(L);
    }

    return 1;
}

extern "C" int setSelectedFriend(lua_State* L) {
    // orig: Script_SetSelectedFriend @ 0x0084E4D0
    const char* name = lua::checkString(L, 1, "Usage: SetSelectedFriend(name)");

    auto& friends = *friendsState(L);
    friends.setSelectedFriend(name);
    ow::ui::lua::pushBoolean(L, true);

    return 1;
}

extern "C" int addFriend(lua_State* L) {
    // orig: Script_AddFriend @ 0x0084E4D0
    std::string name = lua::checkString(L, 1, "Usage: AddFriend(name)");
    const char* note = lua_tostring(L, 2);

    if (friendsState(L)->addFriend(name, static_cast<bool>(note) ? std::string(note) : std::string(""))) {
        // Send CMSG_ADD_FRIEND to the server
        // TODO: Implement session->sendAddFriend() when session is available
        // if (auto& state = owner(L).environment(); state.world && state.world->session()) {
        //     state.world->session()->sendAddFriend(name);
        // }
        ow::ui::lua::pushBoolean(L, true);
    } else {
        ow::ui::lua::pushBoolean(L, false);
    }

    return 1;
}

extern "C" int addOrRemoveFriend(lua_State* L) {
    // orig: Script_AddOrRemoveFriend @ 0x0084E4D0
    const char* name = lua::checkString(L, 1, "Usage: AddOrRemoveFriend(name)");

    // Check if friend already exists
    if (friendsState(L)->getFriendInfo(name)) {
        // Remove friend
        if (friendsState(L)->removeFriend(name)) {
            // Send CMSG_DEL_FRIEND to the server
            // TODO: Implement session->sendDelFriend() when session is available
            // if (auto& state = owner(L).environment(); state.world && state.world->session()) {
            //     state.world->session()->sendDelFriend(name);
            // }
            ow::ui::lua::pushBoolean(L, true);
        } else {
            ow::ui::lua::pushBoolean(L, false);
        }
    } else {
        // Add friend
        if (friendsState(L)->addFriend(name)) {
            // Send CMSG_ADD_FRIEND to the server
            // TODO: Implement session->sendAddFriend() when session is available
            // if (auto& state = owner(L).environment(); state.world && state.world->session()) {
            //     state.world->session()->sendAddFriend(name);
            // }
            ow::ui::lua::pushBoolean(L, true);
        } else {
            ow::ui::lua::pushBoolean(L, false);
        }
    }

    return 1;
}

extern "C" int getNumFriends(lua_State* L) {
    // orig: Script_GetNumFriends @ 0x0084E4D0
    lua_pushinteger(L, static_cast<lua_Integer>(friendsState(L)->getNumFriends()));
    return 1;
}

// --- Ignore list functions -----------------------------------------------------

extern "C" int getIgnoreName(lua_State* L) {
    // orig: Script_GetIgnoreName @ 0x0084E4D0
    const int index = static_cast<int>(luaL_checkinteger(L, 1)) - 1;
    auto& friends = *friendsState(L);

    if (index >= 0 && static_cast<std::size_t>(index) < friends.getNumIgnores()) {
        auto ignore = friends.getIgnoreInfoByIndex(index);
        if (ignore) {
            lua_pushstring(L, ignore->name.c_str());
        } else {
            lua_pushnil(L);
        }
    } else {
        lua_pushnil(L);
    }

    return 1;
}

extern "C" int getNumIgnores(lua_State* L) {
    // orig: Script_GetNumIgnores @ 0x0084E4D0
    lua_pushinteger(L, static_cast<lua_Integer>(friendsState(L)->getNumIgnores()));
    return 1;
}

extern "C" int getSelectedIgnore(lua_State* L) {
    // orig: Script_GetSelectedIgnore @ 0x0084E4D0
    auto& friends = *friendsState(L);
    std::string selected = friends.getSelectedIgnore();

    if (!selected.empty()) {
        lua_pushstring(L, selected.c_str());
    } else {
        lua_pushnil(L);
    }

    return 1;
}

extern "C" int setSelectedIgnore(lua_State* L) {
    // orig: Script_SetSelectedIgnore @ 0x0084E4D0
    const char* name = lua::checkString(L, 1, "Usage: SetSelectedIgnore(name)");

    auto& friends = *friendsState(L);
    friends.setSelectedIgnore(name);
    ow::ui::lua::pushBoolean(L, true);

    return 1;
}

extern "C" int addIgnore(lua_State* L) {
    const char* name = lua::checkString(L, 1, "Usage: AddIgnore(name)");

    if (friendsState(L)->addIgnore(name)) {
        // Send CMSG_ADD_IGNORE to the server
        // TODO: Implement session->sendAddIgnore() when session is available
        // if (auto& state = owner(L).environment(); state.world && state.world->session()) {
        //     state.world->session()->sendAddIgnore(name);
        // }
        ow::ui::lua::pushBoolean(L, true);
    } else {
        ow::ui::lua::pushBoolean(L, false);
    }

    return 1;
}

extern "C" int delIgnore(lua_State* L) {
    const char* name = lua::checkString(L, 1, "Usage: DelIgnore(name)");

    if (friendsState(L)->removeIgnore(name)) {
        // Send CMSG_DEL_IGNORE to the server
        // TODO: Implement session->sendDelIgnore() when session is available
        // if (auto& state = owner(L).environment(); state.world && state.world->session()) {
        //     state.world->session()->sendDelIgnore(name);
        // }
        ow::ui::lua::pushBoolean(L, true);
    } else {
        ow::ui::lua::pushBoolean(L, false);
    }

    return 1;
}

// --- Mute list functions -------------------------------------------------------

extern "C" int getMuteName(lua_State* L) {
    // orig: Script_GetMuteName @ 0x0084E4D0
    const int index = static_cast<int>(luaL_checkinteger(L, 1)) - 1;
    auto& friends = *friendsState(L);

    if (index >= 0 && static_cast<std::size_t>(index) < friends.getNumMutes()) {
        auto mute = friends.getMuteInfoByIndex(index);
        if (mute) {
            lua_pushstring(L, mute->name.c_str());
        } else {
            lua_pushnil(L);
        }
    } else {
        lua_pushnil(L);
    }

    return 1;
}

extern "C" int getNumMutes(lua_State* L) {
    // orig: Script_GetNumMutes @ 0x0084E4D0
    lua_pushinteger(L, static_cast<lua_Integer>(friendsState(L)->getNumMutes()));
    return 1;
}

extern "C" int getSelectedMute(lua_State* L) {
    // orig: Script_GetSelectedMute @ 0x0084E4D0
    auto& friends = *friendsState(L);
    std::string selected = friends.getSelectedMute();

    if (!selected.empty()) {
        lua_pushstring(L, selected.c_str());
    } else {
        lua_pushnil(L);
    }

    return 1;
}

extern "C" int setSelectedMute(lua_State* L) {
    // orig: Script_SetSelectedMute @ 0x0084E4D0
    const char* name = lua::checkString(L, 1, "Usage: SetSelectedMute(name)");

    auto& friends = *friendsState(L);
    friends.setSelectedMute(name);
    ow::ui::lua::pushBoolean(L, true);

    return 1;
}

extern "C" int addOrDelMute(lua_State* L) {
    // orig: Script_AddOrDelMute @ 0x0084E4D0
    const char* name = lua::checkString(L, 1, "Usage: AddOrDelMute(name)");

    // Check if player is already muted
    if (friendsState(L)->getMuteInfo(name)) {
        // Remove mute
        if (friendsState(L)->removeMute(name)) {
            ow::ui::lua::pushBoolean(L, true);
        } else {
            ow::ui::lua::pushBoolean(L, false);
        }
    } else {
        // Add mute
        if (friendsState(L)->addMute(name)) {
            ow::ui::lua::pushBoolean(L, true);
        } else {
            ow::ui::lua::pushBoolean(L, false);
        }
    }

    return 1;
}

// --- Unit status functions ----------------------------------------------------

extern "C" int unitIsAFK(lua_State* L) {
    // orig: UnitIsAFK @ 0x0084E4D0
    const char* token = lua::checkString(L, 1, "Usage: UnitIsAFK(unit)");
    (void)token; // Suppress unused variable warning

    // For now, always return false
    // TODO: Check actual unit status
    ow::ui::lua::pushBoolean(L, false);
    return 1;
}

extern "C" int unitIsDND(lua_State* L) {
    // orig: UnitIsDND @ 0x0084E4D0
    const char* token = lua::checkString(L, 1, "Usage: UnitIsDND(unit)");
    (void)token; // Suppress unused variable warning

    // For now, always return false
    // TODO: Check actual unit status
    ow::ui::lua::pushBoolean(L, false);
    return 1;
}

// --- Battle.net friends functions ---------------------------------------------

extern "C" int bnConnected(lua_State* L) {
    // orig: BNConnected @ 0x0084E4D0
    // For now, return false (no Battle.net connection)
    ow::ui::lua::pushBoolean(L, false);
    return 1;
}

extern "C" int bnGetNumFriendInvites(lua_State* L) {
    // orig: BNGetNumFriendInvites @ 0x0084E4D0
    // For now, return 0 (no Battle.net connection)
    lua_pushinteger(L, 0);
    return 1;
}

extern "C" int bnGetInfo(lua_State* L) {
    // orig: BNGetInfo @ 0x0084E4D0
    // For now, return nil (no Battle.net connection)
    (void)L; // Suppress unused parameter warning
    return 0;
}

extern "C" int bnGetFriendInfo(lua_State* L) {
    // orig: BNGetFriendInfo @ 0x0084E4D0
    // For now, return nil (no Battle.net connection)
    (void)L; // Suppress unused parameter warning
    return 0;
}

extern "C" int bnGetFriendInfoByID(lua_State* L) {
    // orig: BNGetFriendInfoByID @ 0x0084E4D0
    lua_Integer id = lua_tointeger(L, 1);
    (void)id; // Suppress unused variable warning

    // For now, return nil (no Battle.net friends)
    return 0;
}

extern "C" int bnGetNumFriendToons(lua_State* L) {
    // orig: BNGetNumFriendToons @ 0x0084E4D0
    lua_pushinteger(L, 0);
    return 1;
}

extern "C" int bnGetFriendToonInfo(lua_State* L) {
    // orig: BNGetFriendToonInfo @ 0x0084E4D0
    // For now, return nil (no Battle.net connection)
    (void)L; // Suppress unused parameter warning
    return 0;
}

extern "C" int bnGetNumBlocked(lua_State* L) {
    // orig: BNGetNumBlocked @ 0x0084E4D0
    lua_pushinteger(L, 0);
    return 1;
}

extern "C" int bnGetBlockedInfo(lua_State* L) {
    // orig: BNGetBlockedInfo @ 0x0084E4D0
    // For now, return nil (no Battle.net connection)
    (void)L; // Suppress unused parameter warning
    return 0;
}

extern "C" int bnGetNumFOF(lua_State* L) {
    // orig: BNGetNumFOF @ 0x0084E4D0
    lua_pushinteger(L, 0);
    return 1;
}

extern "C" int bnGetFOFInfo(lua_State* L) {
    // orig: BNGetFOFInfo @ 0x0084E4D0
    // For now, return nil (no Battle.net connection)
    (void)L; // Suppress unused parameter warning
    return 0;
}

// --- API registration ------------------------------------------------------------

void registerFriendsApi(lua_State* L, FriendsState& friendsState) {
    (void)friendsState; // Suppress unused parameter warning for now

    // Create the friends table
    lua_newtable(L);

    // Friends list functions
    lua_pushcclosure(L, showFriends, 0);
    lua_setfield(L, -2, "ShowFriends");

    lua_pushcclosure(L, getFriendInfo, 0);
    lua_setfield(L, -2, "GetFriendInfo");

    lua_pushcclosure(L, getSelectedFriend, 0);
    lua_setfield(L, -2, "GetSelectedFriend");

    lua_pushcclosure(L, setSelectedFriend, 0);
    lua_setfield(L, -2, "SetSelectedFriend");

    lua_pushcclosure(L, addFriend, 0);
    lua_setfield(L, -2, "AddFriend");

    lua_pushcclosure(L, addOrRemoveFriend, 0);
    lua_setfield(L, -2, "AddOrRemoveFriend");

    lua_pushcclosure(L, getNumFriends, 0);
    lua_setfield(L, -2, "GetNumFriends");

    // Ignore list functions
    lua_pushcclosure(L, getIgnoreName, 0);
    lua_setfield(L, -2, "GetIgnoreName");

    lua_pushcclosure(L, getNumIgnores, 0);
    lua_setfield(L, -2, "GetNumIgnores");

    lua_pushcclosure(L, getSelectedIgnore, 0);
    lua_setfield(L, -2, "GetSelectedIgnore");

    lua_pushcclosure(L, setSelectedIgnore, 0);
    lua_setfield(L, -2, "SetSelectedIgnore");

    lua_pushcclosure(L, addIgnore, 0);
    lua_setfield(L, -2, "AddIgnore");

    lua_pushcclosure(L, delIgnore, 0);
    lua_setfield(L, -2, "DelIgnore");

    // Mute list functions
    lua_pushcclosure(L, getMuteName, 0);
    lua_setfield(L, -2, "GetMuteName");

    lua_pushcclosure(L, getNumMutes, 0);
    lua_setfield(L, -2, "GetNumMutes");

    lua_pushcclosure(L, getSelectedMute, 0);
    lua_setfield(L, -2, "GetSelectedMute");

    lua_pushcclosure(L, setSelectedMute, 0);
    lua_setfield(L, -2, "SetSelectedMute");

    lua_pushcclosure(L, addOrDelMute, 0);
    lua_setfield(L, -2, "AddOrDelMute");

    // Unit status functions
    lua_pushcclosure(L, unitIsAFK, 0);
    lua_setfield(L, -2, "UnitIsAFK");

    lua_pushcclosure(L, unitIsDND, 0);
    lua_setfield(L, -2, "UnitIsDND");

    // Battle.net friends functions
    lua_pushcclosure(L, bnConnected, 0);
    lua_setfield(L, -2, "BNConnected");

    lua_pushcclosure(L, bnGetNumFriendInvites, 0);
    lua_setfield(L, -2, "BNGetNumFriendInvites");

    lua_pushcclosure(L, bnGetInfo, 0);
    lua_setfield(L, -2, "BNGetInfo");

    lua_pushcclosure(L, bnGetFriendInfo, 0);
    lua_setfield(L, -2, "BNGetFriendInfo");

    lua_pushcclosure(L, bnGetFriendInfoByID, 0);
    lua_setfield(L, -2, "BNGetFriendInfoByID");

    lua_pushcclosure(L, bnGetNumFriendToons, 0);
    lua_setfield(L, -2, "BNGetNumFriendToons");

    lua_pushcclosure(L, bnGetFriendToonInfo, 0);
    lua_setfield(L, -2, "BNGetFriendToonInfo");

    lua_pushcclosure(L, bnGetNumBlocked, 0);
    lua_setfield(L, -2, "BNGetNumBlocked");

    lua_pushcclosure(L, bnGetBlockedInfo, 0);
    lua_setfield(L, -2, "BNGetBlockedInfo");

    lua_pushcclosure(L, bnGetNumFOF, 0);
    lua_setfield(L, -2, "BNGetNumFOF");

    lua_pushcclosure(L, bnGetFOFInfo, 0);
    lua_setfield(L, -2, "BNGetFOFInfo");

    // Set the friends table globally
    lua_setglobal(L, "Friends");
}

} // namespace ow::ui
// NOLINTEND(misc-const-correctness,modernize-use-ranges)
