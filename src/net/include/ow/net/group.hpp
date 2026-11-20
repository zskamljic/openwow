#pragma once
/// @file group.hpp
/// The party packets (SMSG_GROUP_LIST 0x7D, SMSG_PARTY_COMMAND_RESULT 0x7F and the 0x27F stat query),
/// read from the party handler 0x006D8870 and the live two-client capture. The original keeps four party
/// slots at 0x00BD1948; raids (flags bit 0) have a separate 40-slot table and are not modelled here.

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::net {

/// One 0x7D member: `CString name, u64 guid, u8 status, u8 subgroup, u8 flags, u8 roleMask` (0x006D8A00;
/// AzerothCore's Group::SendUpdate agrees on the order). `status` is nonzero when online, subgroup 0 in a party.
struct PartyMember {
    std::string name;
    std::uint64_t guid = 0;
    std::uint8_t status = 0;   ///< nonzero: online (0x0052D410's param_3 tests the whole byte)
    std::uint8_t subgroup = 0; ///< 0x00BD1988-style group number (byte 1 of the header is our own)
    std::uint8_t flags = 0;    ///< member flags at 0x00BD0D00: bit 1 group assistant, bit 2 leader
    std::uint8_t role = 0;     ///< 0x00BD0CD0, read by UnitGroupRolesAssigned: bit 1 tank, 2 healer, 3 damage

    [[nodiscard]] bool online() const { return status != 0; }
    [[nodiscard]] bool empty() const { return guid == 0; }
};

/// SMSG_GROUP_LIST 0x7D. The counter and group guid are the original's 60 s duplicate filter
/// (0x006D8880); `headerRole` is the third byte after the flags (our role, 0x00BD198A).
struct GroupList {
    std::uint8_t flags = 0;
    std::uint8_t headerRole = 0;
    bool raid = false;
    bool extended = false; ///< wire flags bit 0x08: the optional u8,u32 that follows the header
    std::uint8_t extendedByte = 0;
    std::uint32_t extendedData = 0;
    std::uint64_t groupGuid = 0;
    std::uint32_t counter = 0;
    std::vector<PartyMember> members;
    std::uint64_t leaderGuid = 0;
    std::uint8_t lootMethod = 3;  ///< 0x00ACC6C8 starts at 3 ("group")
    std::uint64_t lootMaster = 0; ///< the master looter's guid when method 2
    std::uint8_t lootThreshold = 2;
};

[[nodiscard]] std::expected<GroupList, std::string> parseGroupList(std::span<const std::uint8_t> payload);

/// SMSG_PARTY_COMMAND_RESULT 0x7F: `u32 operation, CString name, u32 result, u32 extra` (0x006CBEC0).
struct PartyCommandResult {
    std::uint32_t operation = 0;
    std::string name;
    std::uint32_t result = 0;
    std::uint32_t extra = 0;
};
[[nodiscard]] std::expected<PartyCommandResult, std::string>
parsePartyCommandResult(std::span<const std::uint8_t> payload);

/// CMSG 0x27F from 0x0052D410: the client asks for an absent member's saved stats with just its guid.
[[nodiscard]] std::vector<std::uint8_t> buildPartyMemberStatsQuery(std::uint64_t guid);

/// The events the original signals from the group handlers (FrameScript_SignalEvent 0x00615020).
enum class GroupEvent : std::uint8_t {
    MembersChanged,    ///< 0xB5
    LeaderChanged,     ///< 0xB6
    LootMethodChanged, ///< 0xB9
    RolesAssigned,     ///< 0x207
    InviteCancel,      ///< 0x1C7
};

/// The GlobalStrings key, display kind (0 chat SYSTEM, 1 UI_INFO_MESSAGE, 2 UI_ERROR_MESSAGE) and whether
/// the name is substituted for 0x006CBEC0's failure result. A null key is an event with no chat line.
struct PartyErrorInfo {
    std::string_view key;
    std::uint8_t kind = 2;
    bool name = false;
    bool duration = false;
};
[[nodiscard]] PartyErrorInfo partyErrorInfo(std::uint32_t result, std::uint32_t operation);

} // namespace ow::net
