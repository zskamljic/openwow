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

// SMSG_INITIALIZE_FACTIONS: the whole standing table, indexed by Faction.dbc's reputationListID
// (orig: 0x005D2E30, 128 records at 0x00C22B7C). The count is what the server sends; the client
// writes past its own array when it is larger, so we insist on exactly kFactionCount.
inline constexpr std::size_t kFactionCount = 128;

struct FactionStanding {
    std::uint8_t flags = 0;    // 0x1 visible, 0x2 at war (the client's faction flags)
    std::int32_t standing = 0; // reputation points; negative is hated
};

struct InitializeFactions {
    std::array<FactionStanding, kFactionCount> standings{};
};
[[nodiscard]] std::expected<InitializeFactions, std::string>
parseInitializeFactions(std::span<const std::uint8_t> payload);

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

// SMSG_TUTORIAL_FLAGS: 32 bytes, 256 tutorial bits (orig: 0x00530920 reads the whole remaining
// payload and keeps it as a bit array; we take the client's 32 bytes exactly).
inline constexpr std::size_t kTutorialFlagBytes = 32;
using TutorialFlags = std::array<std::uint32_t, kTutorialFlagBytes / 4>;
[[nodiscard]] std::expected<TutorialFlags, std::string> parseTutorialFlags(std::span<const std::uint8_t> payload);

// SMSG_MOTD: the lines of the message of the day (orig: 0x00551660 reads a count, then one line at a
// time through a 100-byte buffer).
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
