#pragma once

// The mirror timers: the bars at the top of the screen for breath under water, fatigue in deep water
// and feign death. The server runs them and tells the client when one starts, pauses or stops; the
// client keeps the start and extrapolates the value itself (Script_GetMirrorTimerProgress).
//
// All three are read by NetClient_HandleMirrorTimer @ 0x00519A50 (build 12340); see
// docs/protocol/mirror-timer.md.

#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace ow::net {

// The timer's index on the wire, also the client's slot (0x00BD0B80 + 28 * type) and the name the
// UI gets ("EXHAUSTION", "BREATH", "FEIGNDEATH"; anything else is "UNKNOWN").
enum class MirrorTimerType : std::uint32_t { Exhaustion = 0, Breath = 1, FeignDeath = 2 };
inline constexpr std::size_t kMirrorTimerTypes = 3;

// SMSG_START_MIRROR_TIMER: GetUInt32 type, value, max, scale, GetUInt8 paused, GetUInt32 spell.
// Values are milliseconds; `scale` is the change per elapsed millisecond (-1 while it runs out, a
// positive rate while it refills), so the value now is value + scale * (now - arrival).
struct MirrorTimerStart {
    std::uint32_t type = 0; // a MirrorTimerType, kept raw: the client stores only types below 3
    std::uint32_t value = 0, max = 0;
    std::int32_t scale = 0;
    std::uint8_t paused = 0;
    std::uint32_t spellId = 0; // the label comes from this spell when it has one, else <TYPE>_LABEL
};
[[nodiscard]] std::expected<MirrorTimerStart, std::string> parseStartMirrorTimer(std::span<const std::uint8_t> payload);

// SMSG_PAUSE_MIRROR_TIMER: GetUInt32 type, GetUInt8 paused. The client only passes it to the UI
// (MIRROR_TIMER_PAUSE); MirrorTimerFrame then stops updating its bar.
struct MirrorTimerPause {
    std::uint32_t type = 0;
    std::uint8_t paused = 0;
};
[[nodiscard]] std::expected<MirrorTimerPause, std::string> parsePauseMirrorTimer(std::span<const std::uint8_t> payload);

// SMSG_STOP_MIRROR_TIMER: GetUInt32 type. The client clears the slot (its type becomes 3, "none").
[[nodiscard]] std::expected<std::uint32_t, std::string> parseStopMirrorTimer(std::span<const std::uint8_t> payload);

} // namespace ow::net
