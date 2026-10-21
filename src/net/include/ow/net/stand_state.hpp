#pragma once

// Sitting, sleeping, kneeling and standing up. The state itself is UNIT_FIELD_BYTES_1 byte 0, which
// the server sends in the ordinary update blocks; the client only asks for a change. See
// docs/re/stand-state.md.

#include <cstdint>
#include <vector>

namespace ow::net {

// CMSG_STANDSTATECHANGE: the stand state the player wants, as a u32 (0 stand, 1 sit, 3 sleep, 8 kneel;
// the chair heights come from the server). Orig: CGPlayer_C_RequestStandState @ 0x006DCB40 -
// PutUInt32(0x101), PutUInt32(state); AzerothCore reads `uint32 animstate`.
[[nodiscard]] std::vector<std::uint8_t> buildStandStateChange(std::uint8_t state);

} // namespace ow::net
