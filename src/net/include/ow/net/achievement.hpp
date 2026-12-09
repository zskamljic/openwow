#pragma once

// The achievement packets (AchievementInfo.cpp; registered by 0x005B6DF0). See docs/re/achievements.md.
// The client reads them with CDataStore: past the end gives zeros and the packet is still taken (`truncated` says
// it happened, for the log).

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ow::net {

// The client's date (0x0076C190: eight ints, -1 unset): minute, hour, weekday, day (0-based), month (0-based),
// year since 2000, the packed time's bits 29-30 and one never set (both 0 when unset).
struct AchievementDate {
    std::array<std::int32_t, 8> fields{-1, -1, -1, -1, -1, -1, 0, 0};

    [[nodiscard]] std::int32_t minute() const { return fields[0]; }
    [[nodiscard]] std::int32_t hour() const { return fields[1]; }
    [[nodiscard]] std::int32_t weekday() const { return fields[2]; }
    [[nodiscard]] std::int32_t day() const { return fields[3]; }
    [[nodiscard]] std::int32_t month() const { return fields[4]; }
    [[nodiscard]] std::int32_t year() const { return fields[5]; }
    bool operator==(const AchievementDate&) const = default;
};

// The wire's packed time (0x0076C970): minute bits 0-5, hour 6-10, weekday 11-13, day 14-19, month 20-23, year
// 24-28, bits 29-30 into the seventh int; a field of all ones is -1.
[[nodiscard]] AchievementDate unpackAchievementDate(std::uint32_t packed);

// One criterion's progress (SMSG_CRITERIA_UPDATE and the criteria of SMSG_ALL_ACHIEVEMENT_DATA, 0x005B3160 and
// 0x005B32F0): the two times are the packet's u32s; the client keeps time() minus each (node +0x48, +0x4C).
struct CriteriaProgress {
    std::uint32_t criteria = 0;
    std::uint64_t counter = 0; ///< a packed guid on the wire
    std::uint64_t player = 0;
    std::uint32_t flags = 0; ///< bit 0: delete the progress
    AchievementDate date;
    std::uint32_t elapsed = 0; ///< the first time
    std::uint32_t second = 0;  ///< the second time
};

struct EarnedAchievement {
    std::uint32_t id = 0;
    AchievementDate date;
};

// SMSG_ACHIEVEMENT_EARNED (0x468, 0x005B3020): packed guid, u32 achievement, packed time, u32 (0: announce it).
struct AchievementEarned {
    std::uint64_t player = 0;
    std::uint32_t achievement = 0;
    AchievementDate date;
    std::uint32_t quiet = 0;
    bool truncated = false;
};
[[nodiscard]] AchievementEarned parseAchievementEarned(std::span<const std::uint8_t> payload);

// SMSG_CRITERIA_UPDATE (0x46A): u32 criterion, packed guid counter, packed guid player, u32 flags, packed time,
// u32, u32.
struct CriteriaUpdate {
    CriteriaProgress progress;
    bool truncated = false;
};
[[nodiscard]] CriteriaUpdate parseCriteriaUpdate(std::span<const std::uint8_t> payload);

// SMSG_ALL_ACHIEVEMENT_DATA (0x47D) and, after a packed guid, SMSG_RESPOND_INSPECT_ACHIEVEMENTS (0x46C): the
// achievements (u32 id, packed time) until an id below 0, then the criteria (u32 id, the rest as 0x46A) until an id
// below 0. A list that runs past the end stops there (`truncated`); the client's loops only stop at an id below 0.
struct AchievementData {
    std::uint64_t player = 0; ///< SMSG_RESPOND_INSPECT_ACHIEVEMENTS only
    std::vector<EarnedAchievement> achievements;
    std::vector<CriteriaProgress> criteria;
    bool truncated = false;
};
[[nodiscard]] AchievementData parseAllAchievementData(std::span<const std::uint8_t> payload);
[[nodiscard]] AchievementData parseRespondInspectAchievements(std::span<const std::uint8_t> payload);

// SMSG_CRITERIA_DELETED (0x49E) and SMSG_ACHIEVEMENT_DELETED (0x49F): u32 id, 0 past the end.
[[nodiscard]] std::uint32_t parseAchievementU32(std::span<const std::uint8_t> payload);

// One achievement packet as the session hands it to the UI, in arrival order, with the time() it was handled at
// (the client's handlers read time() for the progress nodes' +0x48/+0x4C).
struct AchievementPacket {
    enum class Kind : std::uint8_t { Earned, Criteria, All, Inspect, CriteriaDeleted, AchievementDeleted };
    Kind kind = Kind::All;
    std::int64_t now = 0;
    AchievementEarned earned; ///< Earned
    AchievementData data;     ///< All, Inspect; Criteria: its one entry in `data.criteria`
    std::uint32_t id = 0;     ///< CriteriaDeleted, AchievementDeleted
};

// CMSG_QUERY_INSPECT_ACHIEVEMENTS (0x46B, 0x005B1AB0): the unit's packed guid.
[[nodiscard]] std::vector<std::uint8_t> buildQueryInspectAchievements(std::uint64_t guid);

} // namespace ow::net
