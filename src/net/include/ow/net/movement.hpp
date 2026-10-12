#pragma once

// The MSG_MOVE_* family, SMSG_MONSTER_MOVE and SMSG_DESTROY_OBJECT - the packets that move things
// once they are already in the world, as opposed to SMSG_UPDATE_OBJECT which creates them.
//
// orig: NetClient_HandleMove @ 0x00741B60 (the MSG_MOVE_* handler, shared by 60-odd opcodes),
//       Unit_ApplyMove @ 0x00740D30 (applies one movement), SMSG_DESTROY_OBJECT handler
//       @ 0x004D7610, SMSG_MONSTER_MOVE @ 0x0DD (see docs/protocol/opcodes.md).
//
// The client's MSG_MOVE_* handler reads a packed GUID and then hands the rest of the packet to
// the MovementInfo reader, so these carry *exactly* the same MovementInfo as a MOVEMENT update
// block - not a variant. That is why readMovementInfo is shared with update_object.hpp rather
// than reimplemented here.
//
// When the GUID is not a known object the client seeks its reader to the end and returns, which
// is how it discards a movement for something that has gone out of range. We return an error
// instead; see parseMove.

#include "ow/net/update_object.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

namespace opcode {
// Movement opcodes we receive. The full table is docs/protocol/opcodes.md; these are the ones
// owbot acts on. Values are from the 3.3.5a protocol.
inline constexpr std::uint32_t MSG_MOVE_START_FORWARD = 0x0B5;
inline constexpr std::uint32_t MSG_MOVE_START_BACKWARD = 0x0B6;
inline constexpr std::uint32_t MSG_MOVE_STOP = 0x0B7;
inline constexpr std::uint32_t MSG_MOVE_START_STRAFE_LEFT = 0x0B8;
inline constexpr std::uint32_t MSG_MOVE_START_STRAFE_RIGHT = 0x0B9;
inline constexpr std::uint32_t MSG_MOVE_STOP_STRAFE = 0x0BA;
inline constexpr std::uint32_t MSG_MOVE_JUMP = 0x0BB;
inline constexpr std::uint32_t MSG_MOVE_START_TURN_LEFT = 0x0BC;
inline constexpr std::uint32_t MSG_MOVE_START_TURN_RIGHT = 0x0BD;
inline constexpr std::uint32_t MSG_MOVE_STOP_TURN = 0x0BE;
inline constexpr std::uint32_t MSG_MOVE_START_PITCH_UP = 0x0BF;
inline constexpr std::uint32_t MSG_MOVE_START_PITCH_DOWN = 0x0C0;
inline constexpr std::uint32_t MSG_MOVE_STOP_PITCH = 0x0C1;
inline constexpr std::uint32_t MSG_MOVE_SET_RUN_MODE = 0x0C2;
inline constexpr std::uint32_t MSG_MOVE_SET_WALK_MODE = 0x0C3;
inline constexpr std::uint32_t MSG_MOVE_TELEPORT = 0x0C5;
inline constexpr std::uint32_t MSG_MOVE_FALL_LAND = 0x0C9;
inline constexpr std::uint32_t MSG_MOVE_START_SWIM = 0x0CA;
inline constexpr std::uint32_t SMSG_MONSTER_MOVE = 0x0DD;
inline constexpr std::uint32_t SMSG_MONSTER_MOVE_TRANSPORT = 0x2AE;
inline constexpr std::uint32_t MSG_MOVE_TIME_SKIPPED = 0x319;
inline constexpr std::uint32_t SMSG_DESTROY_OBJECT = 0x0AA;
inline constexpr std::uint32_t CMSG_MOVE_HEARTBEAT = 0x38E;

// True for any opcode whose payload is `packedGuid + MovementInfo`.
[[nodiscard]] bool isMoveOpcode(std::uint32_t op) noexcept;
} // namespace opcode

struct MovePacket {
    std::uint64_t guid = 0;
    MovementInfo movement;
};

// Parses a MSG_MOVE_* payload: packed GUID then MovementInfo, which must consume the packet
// exactly. The client tolerates a trailing byte; we do not, so a layout mismatch shows up as an
// error instead of as a position that is quietly wrong.
[[nodiscard]] std::expected<MovePacket, std::string> parseMove(std::span<const std::uint8_t> payload);

// SMSG_MONSTER_MOVE: packed GUID, MovementInfo, the nine speeds, and the spline. The spline is
// present when MovementInfo has the spline flag, as in a LIVING movement block.
struct MonsterMovePacket {
    std::uint64_t guid = 0;
    MovementInfo movement;
    std::array<float, 9> speeds{};
    std::optional<SplineInfo> spline;
};

[[nodiscard]] std::expected<MonsterMovePacket, std::string> parseMonsterMove(
    std::span<const std::uint8_t> payload);

// SMSG_DESTROY_OBJECT: a single packed GUID.
[[nodiscard]] std::expected<std::uint64_t, std::string> parseDestroyObject(
    std::span<const std::uint8_t> payload);

// A position with the server time it was valid at, so a reader can interpolate between updates.
struct TimedPosition {
    Vec3 position;
    float orientation = 0;
    std::uint32_t serverTime = 0; // ms since the epoch, as the server sends it
};

// Linear interpolation between movement updates, plus a small amount of prediction in the
// direction of travel. Remote objects are sent sparsely - roughly ten monster moves a second in
// Northshire - so without this they jump.
class MoveInterpolator {
public:
    // Records a new authoritative position. `now` is our own clock; `serverTime` is the
    // timestamp inside the packet.
    void update(const MovePacket& move, std::uint32_t now);

    // Estimated position at `now`, interpolating between the last two updates when we have them
    // and holding the last one otherwise.
    [[nodiscard]] TimedPosition at(std::uint32_t now) const;

    void reset();

    [[nodiscard]] std::size_t updates() const noexcept { return m_updates; }
    [[nodiscard]] std::uint32_t lastServerTime() const noexcept { return m_last.serverTime; }

private:
    TimedPosition m_last{};
    TimedPosition m_prev{};
    std::uint32_t m_lastLocalMs = 0;
    std::uint32_t m_prevLocalMs = 0;
    std::size_t m_updates = 0;
    bool m_havePrev = false;
};

// Builders for our own movement, so owbot can walk.
// orig: the client's own MSG_MOVE_* writers share the MovementInfo body with the readers.
[[nodiscard]] std::vector<std::uint8_t> buildMovePacket(std::uint64_t guid, const MovementInfo& movement);
[[nodiscard]] std::vector<std::uint8_t> buildHeartbeat(std::uint64_t guid,
                                                      std::uint32_t clientTime,
                                                      std::uint32_t serverTime);

} // namespace ow::net