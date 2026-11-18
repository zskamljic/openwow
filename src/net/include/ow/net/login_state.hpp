#pragma once

// The player state the server sends once we are in the world: what we are proficient with, the
// faction standings, forced reactions, the hearthstone's bind point, the tutorial bits, the message
// of the day, the feature flags and a cinematic. Layouts read from the 3.3.5a client handlers; see
// docs/protocol/login-state.md.

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// SMSG_SET_PROFICIENCY: one item class's subclass mask, kept per class in the client
// (orig: 0x006CDEB0, the array at 0x00C9D4F0 indexed by the class byte).
struct Proficiency {
    std::uint8_t itemClass = 0;     // 2 weapon, 4 armour (ItemClass.dbc)
    std::uint32_t subclassMask = 0; // bit N is subclass N of that class
};
[[nodiscard]] std::expected<Proficiency, std::string> parseSetProficiency(std::span<const std::uint8_t> payload);

// SMSG_INITIALIZE_FACTIONS: the standing table, indexed by Faction.dbc's reputationListID
// (orig: 0x005D2E30, 128 records at 0x00C22B7C). The client overwrites the first `count` records and
// keeps the rest; it does not bound the count and writes past its table when it is larger than 128,
// which we refuse instead.
inline constexpr std::size_t kFactionCount = 128;

struct FactionStanding {
    std::uint8_t flags = 0;    // 0x1 visible, 0x2 at war (the client's faction flags)
    std::int32_t standing = 0; // reputation points; negative is hated
};

struct InitializeFactions {
    std::vector<FactionStanding> standings; // the first standings.size() records, at most kFactionCount
};
[[nodiscard]] std::expected<InitializeFactions, std::string>
parseInitializeFactions(std::span<const std::uint8_t> payload);

// SMSG_SET_FACTION_STANDING (0x124): reputation changed (orig: NetClient_HandleSetFactionStanding 0x005D20A0).
// f32 refer-a-friend bonus, u8 show the "increased" message, u32 count, count x (u32 index, i32 standing). The
// client does not bound the count: a read past the end keeps the last entry's values, so it runs that entry again
// (which changes nothing); we keep the whole entries and say the rest was cut short. An index of 128 or more is
// written past the client's table; such entries are refused (`refused`).
struct FactionStandingChange {
    std::uint32_t index = 0; // Faction.dbc's reputation index
    std::int32_t standing = 0;
};
struct SetFactionStanding {
    float referBonus = 0;
    bool showIncrease = false;
    std::vector<FactionStandingChange> changes;
    bool truncated = false;
    std::size_t refused = 0;
};
[[nodiscard]] std::expected<SetFactionStanding, std::string>
parseSetFactionStanding(std::span<const std::uint8_t> payload);

// SMSG_SET_FACTION_ATWAR (0x313): u32 index, u8 flags; bit 0x2 is the at-war flag (orig: 0x005D0850). The client
// writes the flags at index * 16 with no bound, so an index of 128 or more is refused.
struct SetFactionAtWar {
    std::uint32_t index = 0;
    std::uint8_t flags = 0;
};
[[nodiscard]] std::expected<SetFactionAtWar, std::string> parseSetFactionAtWar(std::span<const std::uint8_t> payload);

// SMSG_SET_FORCED_REACTIONS: a script makes units of some factions react at a fixed level
// (orig: 0x005D15D0 fills the table at 0x00C23494, 0x005D06A0 scans it). Keyed by Faction.dbc id,
// not by faction template.
struct ForcedReaction {
    std::uint32_t faction = 0;
    std::uint32_t reaction =
        0; // the client's reaction level: 1 hostile, 2 unfriendly, 3 neutral, 4 friendly, 5+ honoured
    bool operator==(const ForcedReaction&) const = default;
};
[[nodiscard]] std::expected<std::vector<ForcedReaction>, std::string>
parseSetForcedReactions(std::span<const std::uint8_t> payload);

// SMSG_BINDPOINTUPDATE: where the hearthstone takes us (orig: 0x006CEEC0).
struct BindPoint {
    float x = 0, y = 0, z = 0;
    std::uint32_t map = 0;  // Map.dbc id
    std::uint32_t area = 0; // AreaTable.dbc id
};
[[nodiscard]] std::expected<BindPoint, std::string> parseBindPointUpdate(std::span<const std::uint8_t> payload);

// SMSG_TUTORIAL_FLAGS: 32 bytes, 256 tutorial bits (orig: 0x00530920 takes the whole payload, of any
// size, as its bit array). We keep the first 32 bytes; bits a shorter packet leaves out are 0, which
// is what the client's shorter array answers for them.
inline constexpr std::size_t kTutorialFlagBytes = 32;
using TutorialFlags = std::array<std::uint32_t, kTutorialFlagBytes / 4>;
[[nodiscard]] std::expected<TutorialFlags, std::string> parseTutorialFlags(std::span<const std::uint8_t> payload);

// SMSG_MOTD: the lines of the message of the day (orig: 0x00551660 reads a count, then one line at a
// time through a 100-byte buffer). A line that does not fit (99 characters and its terminator), or a
// packet that ends early, puts the client's read past the end (0x0047B480): that line and all later
// ones come out empty, and the packet is still taken. We keep the lines before it and drop the empties.
inline constexpr std::size_t kMotdLineLimit = 100;
[[nodiscard]] std::expected<std::vector<std::string>, std::string> parseMotd(std::span<const std::uint8_t> payload);

// SMSG_FEATURE_SYSTEM_STATUS (orig: the dispatcher's case 0x3C9, stored to 0x00BCEFFC / 0x00BCF004):
// the complaint-system and voice-chat states, 0 disabled, 1 enabled, 2 unavailable.
struct FeatureSystemStatus {
    std::uint8_t complaintSystem = 0, voiceChat = 0;
};
[[nodiscard]] std::expected<FeatureSystemStatus, std::string>
parseFeatureSystemStatus(std::span<const std::uint8_t> payload);

// SMSG_TRIGGER_CINEMATIC (orig: the dispatcher's case 0xFA): a CinematicSequences.dbc id, played at
// once or kept until the world is up.
[[nodiscard]] std::expected<std::uint32_t, std::string> parseTriggerCinematic(std::span<const std::uint8_t> payload);

} // namespace ow::net
