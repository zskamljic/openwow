#pragma once
/// @file group.hpp
/// The party packets (SMSG_GROUP_LIST 0x7D, SMSG_PARTY_COMMAND_RESULT 0x7F and the 0x27F stat query),
/// read from the party handler 0x006D8870 and the live two-client capture. The original keeps four party
/// slots at 0x00BD1948; raids (flags bit 0) have a separate 40-slot table and are not modelled here.

#include <array>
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

/// SMSG_PARTY_MEMBER_STATS 0x7E / _FULL 0x2F2 (orig: 0x006CF9B0): [FULL: u8 flag] packed guid, u32 mask, then per
/// bit: 0x1 u16 status (bit 0x20 set from the mask's top bit), 0x2 u32 health, 0x4 u32 max health, 0x8 u8 power type,
/// 0x10 u16 power, 0x20 u16 max power, 0x40 u16 level, 0x80 u16 zone, 0x100 i16 x, i16 y, 0x200 a u64 aura mask
/// followed by a u32 spell id and u8 flags per set bit (64 slots); the pet's fields (0x400..0x40000) and 0x80000
/// follow and are not read here. The client copies the member's record (0x00513C30; FULL starts from zeroes) and
/// overwrites the fields the mask names.
struct PartyMemberStats {
    std::uint64_t guid = 0;
    bool full = false;
    std::uint32_t mask = 0;
    std::uint16_t status = 0;
    std::uint32_t health = 0, maxHealth = 0;
    std::uint8_t powerType = 0;
    std::uint16_t power = 0, maxPower = 0, level = 0, zone = 0;
    std::int16_t x = 0, y = 0;
    // The aura arrays of the member's 0x310-byte record (spell ids at +0x20, flags at +0x120). A packet with
    // mask 0x200 carries all 64 slots, so the whole pair is replaced (0x006CF9B0).
    std::array<std::uint32_t, 64> auraSpells{};
    std::array<std::uint8_t, 64> auraFlags{};
};
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace member_stat {
inline constexpr std::uint32_t Status = 0x1, Health = 0x2, MaxHealth = 0x4, PowerType = 0x8, Power = 0x10,
                               MaxPower = 0x20, Level = 0x40, Zone = 0x80, Position = 0x100, Auras = 0x200;
inline constexpr std::uint16_t StatusOnline = 0x1, StatusFromMask = 0x20; // 0x007F3F40 tests both
inline constexpr std::uint8_t AuraNegative = 0x80;                        // the aura flags' harmful bit
} // namespace member_stat
// NOLINTEND(readability-identifier-naming)
[[nodiscard]] std::expected<PartyMemberStats, std::string> parsePartyMemberStats(std::uint32_t opcode,
                                                                                 std::span<const std::uint8_t> payload);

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
