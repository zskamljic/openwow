#include "ow/net/achievement.hpp"

#include "lenient_reader.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"

namespace ow::net {

namespace {

// One field of the packed time: `bits` wide at `shift`, all ones is -1.
std::int32_t packedField(std::uint32_t packed, unsigned shift, std::uint32_t mask) {
    const std::uint32_t v = (packed >> shift) & mask;
    return v == mask ? -1 : static_cast<std::int32_t>(v);
}

// orig: 0x0076CB60 (a u32, then 0x0076C970)
AchievementDate readDate(LenientReader& r) { return unpackAchievementDate(r.read<std::uint32_t>()); }

// The criteria entry after its id (0x005B3160 from the counter on; 0x005B32F0's loop the same).
CriteriaProgress readProgress(LenientReader& r, std::uint32_t id) {
    CriteriaProgress p;
    p.criteria = id;
    p.counter = r.packedGuid();
    p.player = r.packedGuid();
    p.flags = r.read<std::uint32_t>();
    p.date = readDate(r);
    p.elapsed = r.read<std::uint32_t>();
    p.second = r.read<std::uint32_t>();
    return p;
}

// The body 0x005B32F0 and 0x005B34A0 share: achievements, then criteria, each list ended by an id below 0.
void readLists(LenientReader& r, AchievementData& out) {
    for (;;) {
        const auto id = r.read<std::int32_t>();
        if (r.past() || id < 0) {
            break;
        }
        out.achievements.push_back({.id = static_cast<std::uint32_t>(id), .date = readDate(r)});
    }
    for (;;) {
        const auto id = r.read<std::int32_t>();
        if (r.past() || id < 0) {
            break;
        }
        out.criteria.push_back(readProgress(r, static_cast<std::uint32_t>(id)));
    }
    out.truncated = r.past();
}

} // namespace

// orig: 0x0076C970
AchievementDate unpackAchievementDate(std::uint32_t packed) {
    constexpr std::uint32_t kSix = 0x3F;
    constexpr std::uint32_t kFive = 0x1F;
    constexpr std::uint32_t kThree = 7;
    constexpr std::uint32_t kFour = 0xF;
    constexpr std::uint32_t kTwo = 3;
    AchievementDate d;
    d.fields[0] = packedField(packed, 0, kSix);
    d.fields[1] = packedField(packed, 6, kFive);
    d.fields[2] = packedField(packed, 11, kThree);
    d.fields[3] = packedField(packed, 14, kSix);
    d.fields[4] = packedField(packed, 20, kFour);
    d.fields[5] = packedField(packed, 24, kFive);
    d.fields[6] = packedField(packed, 29, kTwo);
    return d;
}

// orig: 0x005B3020
AchievementEarned parseAchievementEarned(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    AchievementEarned e;
    e.player = r.packedGuid();
    e.achievement = r.read<std::uint32_t>();
    e.date = readDate(r);
    e.quiet = r.read<std::uint32_t>();
    e.truncated = r.past();
    return e;
}

// orig: 0x005B3160
CriteriaUpdate parseCriteriaUpdate(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    CriteriaUpdate u;
    const auto id = r.read<std::uint32_t>();
    u.progress = readProgress(r, id);
    u.truncated = r.past();
    return u;
}

// orig: 0x005B32F0
AchievementData parseAllAchievementData(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    AchievementData d;
    readLists(r, d);
    return d;
}

// orig: 0x005B34A0
AchievementData parseRespondInspectAchievements(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    AchievementData d;
    d.player = r.packedGuid();
    readLists(r, d);
    return d;
}

// orig: 0x005B36F0, 0x005B3610
std::uint32_t parseAchievementU32(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    return r.read<std::uint32_t>();
}

// orig: 0x005B1AB0
std::vector<std::uint8_t> buildQueryInspectAchievements(std::uint64_t guid) { return buildPackedGuid(guid); }

} // namespace ow::net
