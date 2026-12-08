#pragma once

/// @file friends_api.hpp
/// The friends list API (T-0619): ShowFriends, GetFriendInfo, AddFriend, AddOrRemoveFriend, and the ignore/mute lists.
/// Based on the client's implementation and the SMSG_CONTACT_LIST / SMSG_FRIEND_STATUS packets.

#include "ow/ui/game_world.hpp"

extern "C" {
    struct lua_State;
}

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace ow::ui {

// Friends list data structures
struct FriendInfo {
    std::string name;
    std::string note;
    std::uint32_t level = 0;
    std::uint32_t className = 0;
    std::uint32_t race = 0;
    std::uint8_t status = 0; // 0 = offline, 1 = online, 2 = afk, 3 = dnd
    bool isBattleNet = false;
    std::uint64_t guid = 0;
    std::uint32_t areaId = 0;
};

struct IgnoreInfo {
    std::string name;
    std::uint64_t guid = 0;
};

struct MuteInfo {
    std::string name;
    std::uint64_t guid = 0;
};

// Friends state management
class FriendsState {
public:
    // Load friends from saved data (TODO: implement persistence)
    void load();
    
    // Save friends to saved data (TODO: implement persistence)
    void save();
    
    // Add a friend
    bool addFriend(const std::string& name, const std::string& note = "") {
        auto it = std::find_if(m_friends.begin(), m_friends.end(), 
            [&](const FriendInfo& fr) { return fr.name == name; });
        
        if (it != m_friends.end()) {
            return false; // Friend already exists
        }
        
        FriendInfo info;
        info.name = name;
        info.note = note;
        info.status = 0; // Offline
        m_friends.push_back(info);
        return true;
    }
    
    // Remove a friend
    bool removeFriend(const std::string& name) {
        auto it = std::find_if(m_friends.begin(), m_friends.end(), 
            [&](const FriendInfo& fr) { return fr.name == name; });
        
        if (it != m_friends.end()) {
            m_friends.erase(it);
            return true;
        }
        
        return false;
    }
    
    // Add to ignore list
    bool addIgnore(const std::string& name) {
        auto it = std::find_if(m_ignores.begin(), m_ignores.end(), 
            [&](const IgnoreInfo& ignore) { return ignore.name == name; });
        
        if (it != m_ignores.end()) {
            return false; // Already ignored
        }
        
        IgnoreInfo info;
        info.name = name;
        m_ignores.push_back(info);
        return true;
    }
    
    // Remove from ignore list
    bool removeIgnore(const std::string& name) {
        auto it = std::find_if(m_ignores.begin(), m_ignores.end(), 
            [&](const IgnoreInfo& ignore) { return ignore.name == name; });
        
        if (it != m_ignores.end()) {
            m_ignores.erase(it);
            return true;
        }
        
        return false;
    }
    
    // Add to mute list
    bool addMute(const std::string& name) {
        auto it = std::find_if(m_mutes.begin(), m_mutes.end(), 
            [&](const MuteInfo& mute) { return mute.name == name; });
        
        if (it != m_mutes.end()) {
            return false; // Already muted
        }
        
        MuteInfo info;
        info.name = name;
        m_mutes.push_back(info);
        return true;
    }
    
    // Remove from mute list
    bool removeMute(const std::string& name) {
        auto it = std::find_if(m_mutes.begin(), m_mutes.end(), 
            [&](const MuteInfo& mute) { return mute.name == name; });
        
        if (it != m_mutes.end()) {
            m_mutes.erase(it);
            return true;
        }
        
        return false;
    }
    
    // Get friend info by name or index
    std::optional<FriendInfo> getFriendInfo(const std::string& name) {
        auto it = std::find_if(m_friends.begin(), m_friends.end(), 
            [&](const FriendInfo& fr) { return fr.name == name; });
        
        if (it != m_friends.end()) {
            return *it;
        }
        
        return std::nullopt;
    }
    
    std::optional<FriendInfo> getFriendInfoByIndex(std::size_t index) {
        if (index < m_friends.size()) {
            return m_friends[index];
        }
        return std::nullopt;
    }
    
    // Get ignore info by name or index
    std::optional<IgnoreInfo> getIgnoreInfo(const std::string& name) {
        auto it = std::find_if(m_ignores.begin(), m_ignores.end(), 
            [&](const IgnoreInfo& ignore) { return ignore.name == name; });
        
        if (it != m_ignores.end()) {
            return *it;
        }
        
        return std::nullopt;
    }
    
    std::optional<IgnoreInfo> getIgnoreInfoByIndex(std::size_t index) {
        if (index < m_ignores.size()) {
            return m_ignores[index];
        }
        return std::nullopt;
    }
    
    // Get mute info by name or index
    std::optional<MuteInfo> getMuteInfo(const std::string& name) {
        auto it = std::find_if(m_mutes.begin(), m_mutes.end(), 
            [&](const MuteInfo& mute) { return mute.name == name; });
        
        if (it != m_mutes.end()) {
            return *it;
        }
        
        return std::nullopt;
    }
    
    std::optional<MuteInfo> getMuteInfoByIndex(std::size_t index) {
        if (index < m_mutes.size()) {
            return m_mutes[index];
        }
        return std::nullopt;
    }
    
    // Get counts
    std::size_t getNumFriends() const { return m_friends.size(); }
    std::size_t getNumIgnores() const { return m_ignores.size(); }
    std::size_t getNumMutes() const { return m_mutes.size(); }
    
    // Update friend status (from SMSG_FRIEND_STATUS)
    void updateFriendStatus(const std::string& name, std::uint8_t status, std::uint32_t areaId = 0) {
        auto it = std::find_if(m_friends.begin(), m_friends.end(), 
            [&](const FriendInfo& fr) { return fr.name == name; });
        
        if (it != m_friends.end()) {
            it->status = status;
            it->areaId = areaId;
        }
    }
    
    // Get selected friend/ignore/mute
    std::string getSelectedFriend() const { return m_selectedFriend; }
    std::string getSelectedIgnore() const { return m_selectedIgnore; }
    std::string getSelectedMute() const { return m_selectedMute; }
    
    // Set selected friend/ignore/mute
    void setSelectedFriend(const std::string& name) { m_selectedFriend = name; }
    void setSelectedIgnore(const std::string& name) { m_selectedIgnore = name; }
    void setSelectedMute(const std::string& name) { m_selectedMute = name; }

private:
    std::vector<FriendInfo> m_friends;
    std::vector<IgnoreInfo> m_ignores;
    std::vector<MuteInfo> m_mutes;
    std::string m_selectedFriend;
    std::string m_selectedIgnore;
    std::string m_selectedMute;
};

// Friends API functions
extern "C" int showFriends(lua_State* L);
extern "C" int getFriendInfo(lua_State* L);
extern "C" int getSelectedFriend(lua_State* L);
extern "C" int setSelectedFriend(lua_State* L);
extern "C" int addFriend(lua_State* L);
extern "C" int addOrRemoveFriend(lua_State* L);
extern "C" int getNumFriends(lua_State* L);
extern "C" int getIgnoreName(lua_State* L);
extern "C" int getNumIgnores(lua_State* L);
extern "C" int getSelectedIgnore(lua_State* L);
extern "C" int setSelectedIgnore(lua_State* L);
extern "C" int addIgnore(lua_State* L);
extern "C" int delIgnore(lua_State* L);
extern "C" int getMuteName(lua_State* L);
extern "C" int getNumMutes(lua_State* L);
extern "C" int getSelectedMute(lua_State* L);
extern "C" int setSelectedMute(lua_State* L);
extern "C" int addOrDelMute(lua_State* L);
extern "C" int unitIsAFK(lua_State* L);
extern "C" int unitIsDND(lua_State* L);

// Battle.net friends functions
extern "C" int bnConnected(lua_State* L);
extern "C" int bnGetNumFriendInvites(lua_State* L);
extern "C" int bnGetInfo(lua_State* L);
extern "C" int bnGetFriendInfo(lua_State* L);
extern "C" int bnGetFriendInfoByID(lua_State* L);
extern "C" int bnGetNumFriendToons(lua_State* L);
extern "C" int bnGetFriendToonInfo(lua_State* L);
extern "C" int bnGetNumBlocked(lua_State* L);
extern "C" int bnGetBlockedInfo(lua_State* L);
extern "C" int bnGetNumFOF(lua_State* L);
extern "C" int bnGetFOFInfo(lua_State* L);

// Register friends API
void registerFriendsApi(lua_State* L, FriendsState& friendsState);

} // namespace ow::ui