#include "ow/net/group.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_object.hpp" // readPackedGuid

#include <algorithm>
#include <format>
#include <utility>

namespace ow::net {

namespace {

constexpr std::size_t kMaxGroupMembers = 0x28; // the raid branch's bound at 0x006D8E70

} // namespace

std::expected<GroupList, std::string> parseGroupList(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    GroupList out;
    out.flags = r.getOr<std::uint8_t>(0);
    r.getOr<std::uint8_t>(0); // 0x00BD1988
    r.getOr<std::uint8_t>(0); // 0x00BD1989
    out.headerRole = r.getOr<std::uint8_t>(0);
    out.raid = (out.flags & 0x01) != 0;
    // The decompiler tests 0x800 in a word where the first wire byte is shifted left by 8; that is bit 0x08
    // on the wire (the LFG fields, 0x006D887D).
    out.extended = (out.flags & 0x08) != 0;
    if (out.extended) {
        out.extendedByte = r.getOr<std::uint8_t>(0);
        out.extendedData = r.getOr<std::uint32_t>(0);
    }
    out.groupGuid = r.getOr<std::uint64_t>(0);
    out.counter = r.getOr<std::uint32_t>(0);
    const auto count = r.getOr<std::uint32_t>(0);
    // The client reads the count from the wire and only checks it against the raid table's size;
    // never let one byte more than that drive the parser.
    const auto memberCount = std::min<std::size_t>(count, kMaxGroupMembers);
    out.members.reserve(memberCount);
    for (std::size_t i = 0; i < memberCount; ++i) {
        PartyMember member;
        member.name = r.cstring().value_or("");
        member.guid = r.getOr<std::uint64_t>(0);
        member.status = r.getOr<std::uint8_t>(0);
        member.subgroup = r.getOr<std::uint8_t>(0);
        member.flags = r.getOr<std::uint8_t>(0);
        member.role = r.getOr<std::uint8_t>(0);
        out.members.push_back(std::move(member));
    }
    out.leaderGuid = r.getOr<std::uint64_t>(0);
    if (memberCount != 0) {
        out.lootMethod = r.getOr<std::uint8_t>(0);
        out.lootMaster = r.getOr<std::uint64_t>(0);
        out.lootThreshold = r.getOr<std::uint8_t>(0);
        const auto last = r.bytes(3); // three further bytes the client copies but does not print
        if (!last.has_value()) {
            return std::unexpected("truncated group list trailer");
        }
    }
    if (!r.ok()) {
        return std::unexpected("truncated group list");
    }
    return out;
}

std::expected<PartyCommandResult, std::string> parsePartyCommandResult(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    PartyCommandResult out;
    out.operation = r.getOr<std::uint32_t>(0);
    out.name = r.cstring().value_or("");
    out.result = r.getOr<std::uint32_t>(0);
    out.extra = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated party command result");
    }
    return out;
}

std::expected<PartyMemberStats, std::string> parsePartyMemberStats(std::uint32_t opcode,
                                                                   std::span<const std::uint8_t> payload) {
    namespace ms = member_stat;
    core::ByteReader r(payload);
    PartyMemberStats s;
    s.full = opcode == opcode::SMSG_PARTY_MEMBER_STATS_FULL;
    if (s.full) {
        r.skip(1); // orig: a non-zero byte also hands the guid to 0x0054D100 (the arena/battleground list)
    }
    s.guid = readPackedGuid(r);
    s.mask = r.getOr<std::uint32_t>(0);
    const auto has = [&](std::uint32_t bit) { return (s.mask & bit) != 0; };
    if (has(ms::Status)) {
        s.status = r.getOr<std::uint16_t>(0);
    }
    if (has(ms::Health)) {
        s.health = r.getOr<std::uint32_t>(0);
    }
    if (has(ms::MaxHealth)) {
        s.maxHealth = r.getOr<std::uint32_t>(0);
    }
    if (has(ms::PowerType)) {
        s.powerType = r.getOr<std::uint8_t>(0);
    }
    if (has(ms::Power)) {
        s.power = r.getOr<std::uint16_t>(0);
    }
    if (has(ms::MaxPower)) {
        s.maxPower = r.getOr<std::uint16_t>(0);
    }
    if (has(ms::Level)) {
        s.level = r.getOr<std::uint16_t>(0);
    }
    if (has(ms::Zone)) {
        s.zone = r.getOr<std::uint16_t>(0);
    }
    if (has(ms::Position)) {
        s.x = r.getOr<std::int16_t>(0);
        s.y = r.getOr<std::int16_t>(0);
    }
    if (has(ms::Auras)) {
        // The client reads a 64-bit mask (two u32s, low first), then for each set bit a u32 spell id and a u8
        // flags byte into arrays of 64 (0x006CF9B0: local_32c / auStack_22c). Bits past 64 are never read.
        const auto low = r.getOr<std::uint32_t>(0);
        const auto high = r.getOr<std::uint32_t>(0);
        for (std::size_t i = 0; i < s.auraSpells.size(); ++i) {
            const std::uint32_t bit = i < 32 ? (low >> i) : (high >> (i - 32));
            if ((bit & 1U) != 0) {
                s.auraSpells[i] = r.getOr<std::uint32_t>(0);
                s.auraFlags[i] = r.getOr<std::uint8_t>(0);
            }
        }
    }
    if (!r.ok()) {
        return std::unexpected(
            std::format("party member stats: payload ends early ({} bytes, mask {:#x})", payload.size(), s.mask));
    }
    return s;
}

std::vector<std::uint8_t> buildPartyMemberStatsQuery(std::uint64_t guid) {
    core::ByteWriter w;
    w.put(guid);
    return std::move(w).data();
}

PartyErrorInfo partyErrorInfo(std::uint32_t result, std::uint32_t operation) {
    switch (result) {
    case 0:
        // Operation 2 (leave) is handled by Session itself; only a successful invite has a name.
        if (operation == 0) {
            return {.key = "ERR_INVITE_PLAYER_S", .kind = 0, .name = true};
        }
        return {};
    case 0x4A: return {.key = "ERR_LEFT_GROUP_YOU", .kind = 0};
    case 1: return {.key = "ERR_BAD_PLAYER_NAME_S", .kind = 0, .name = true};
    case 2: return {.key = "ERR_TARGET_NOT_IN_GROUP_S", .kind = 0, .name = true};
    case 3: return {.key = "ERR_TARGET_NOT_IN_INSTANCE_S", .kind = 0, .name = true};
    case 4: return {.key = "ERR_GROUP_FULL", .kind = 0};
    case 5: return {.key = "ERR_ALREADY_IN_GROUP_S", .kind = 0, .name = true};
    case 6: return {.key = "ERR_NOT_IN_GROUP", .kind = 0};
    case 7: return {.key = "ERR_NOT_LEADER", .kind = 0};
    case 8: return {.key = "ERR_PLAYER_WRONG_FACTION", .kind = 2};
    case 9: return {.key = "ERR_IGNORING_YOU_S", .kind = 0, .name = true};
    case 0xC: return {.key = "ERR_LFG_PENDING", .kind = 0};
    case 0xD: return {.key = "ERR_INVITE_RESTRICTED", .kind = 0};
    case 0xE:
        if (operation == 4) {
            return {.key = "ERR_GROUP_SWAP_FAILED", .kind = 2};
        }
        return {.key = "ERR_INVITE_IN_COMBAT", .kind = 2};
    case 0xF: return {.key = "ERR_INVITE_UNKNOWN_REALM", .kind = 2};
    case 0x10: return {.key = "ERR_INVITE_NO_PARTY_SERVER", .kind = 2};
    case 0x11: return {.key = "ERR_INVITE_PARTY_BUSY", .kind = 2};
    case 0x12: return {.key = "ERR_PARTY_TARGET_AMBIGUOUS", .kind = 2};
    case 0x13: return {.key = "ERR_PARTY_LFG_INVITE_RAID_LOCKED", .kind = 0, .name = true};
    case 0x14: return {.key = "ERR_PARTY_LFG_BOOT_LIMIT", .kind = 2};
    case 0x15: return {.key = "ERR_PARTY_LFG_BOOT_COOLDOWN_S", .kind = 2, .duration = true};
    case 0x16: return {.key = "ERR_PARTY_LFG_BOOT_IN_PROGRESS", .kind = 2};
    case 0x17: return {.key = "ERR_PARTY_LFG_BOOT_TOO_FEW_PLAYERS", .kind = 2};
    case 0x18: return {.key = "ERR_PARTY_LFG_BOOT_NOT_ELIGIBLE_S", .kind = 2, .duration = true};
    case 0x19: return {.key = "ERR_RAID_DISALLOWED_BY_LEVEL", .kind = 2};
    case 0x1A: return {.key = "ERR_PARTY_LFG_BOOT_IN_COMBAT", .kind = 2};
    case 0x1C: return {.key = "ERR_PARTY_LFG_BOOT_DUNGEON_COMPLETE", .kind = 2};
    case 0x1D: return {.key = "ERR_PARTY_LFG_BOOT_LOOT_ROLLS", .kind = 2};
    case 0x1E: return {.key = "ERR_PARTY_LFG_TELEPORT_IN_COMBAT", .kind = 2};
    default: return {};
    }
}

} // namespace ow::net
