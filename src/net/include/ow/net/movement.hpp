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

#include "ow/net/opcodes.hpp"
#include "ow/net/update_object.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// A knockback (orig FUN_0072D1B0 for SMSG_MOVE_KNOCK_BACK, FUN_007187F0 for MSG_MOVE_KNOCK_BACK): f32 cos, f32 sin
// of the direction to fly in, f32 horizontal speed, f32 vertical speed (the jump block's sign: negative is up).
struct KnockBack {
    float cosAngle = 1, sinAngle = 0;
    float horizontalSpeed = 0, verticalSpeed = 0;
};

struct MovePacket {
    std::uint64_t guid = 0;
    MovementInfo movement;
    std::optional<KnockBack> knockBack; // MSG_MOVE_KNOCK_BACK only
};

// Parses a MSG_MOVE_* payload: packed GUID then MovementInfo, which must consume the packet
// exactly. The client tolerates a trailing byte; we do not, so a layout mismatch shows up as an
// error instead of as a position that is quietly wrong. MSG_MOVE_KNOCK_BACK (another unit thrown; AzerothCore relays
// the unit's ack) has a KnockBack after the MovementInfo (orig Unit_ApplyMove 0x00740D30 case 0xF1 -> FUN_007187F0).
[[nodiscard]] std::expected<MovePacket, std::string> parseMove(std::span<const std::uint8_t> payload,
                                                               std::uint32_t opcode = 0);

// SMSG_MONSTER_MOVE(_TRANSPORT): a server-driven spline for a unit (creature paths, charges,
// knockbacks, the player's own flight paths). Not a MovementInfo: the layout is read by
// FUN_0073C8E0 (called from the opcode handler 0x0073F590):
//   packedGuid, [0x2AE: packedGuid transport, u8 seat], u8 unknown, Vec3 start, u32 splineId,
//   u8 type, [type 2: Vec3 | 3: u64 | 4: float facing], and unless type == 1 (stop):
//   u32 flags, [flags & Animation: u8 anim, u32 delay], u32 duration,
//   [flags & Parabolic: float verticalAcceleration, u32 effectStartTime], u32 count, points.
// Points: with Flying or Catmullrom set, `count` full Vec3s. Otherwise the destination as a Vec3
// followed by count-1 packed offsets (FUN_007152B0: x, y signed 11 bits, z signed 10 bits,
// 0.25 yards each) that are subtracted from the midpoint of start and destination.
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace spline_flag {
inline constexpr std::uint32_t Parabolic = 0x00000800;
inline constexpr std::uint32_t Flying = 0x00002000;
inline constexpr std::uint32_t Catmullrom = 0x00040000;
inline constexpr std::uint32_t Cyclic = 0x00080000;
inline constexpr std::uint32_t Animation = 0x00200000;
} // namespace spline_flag
// NOLINTEND(readability-identifier-naming)

enum class MonsterMoveType : std::uint8_t { Normal = 0, Stop = 1, FacingSpot = 2, FacingTarget = 3, FacingAngle = 4 };

struct MonsterMove {
    std::uint64_t guid = 0;
    std::optional<std::uint64_t> transport; // SMSG_MONSTER_MOVE_TRANSPORT
    std::uint8_t seat = 0;
    Vec3 start;
    std::uint32_t splineId = 0;
    MonsterMoveType type = MonsterMoveType::Normal;
    std::optional<Vec3> facingSpot;
    std::optional<std::uint64_t> facingTarget;
    std::optional<float> facingAngle;
    std::uint32_t flags = 0;
    std::optional<std::uint8_t> animation;
    std::uint32_t animationDelay = 0;
    std::uint32_t duration = 0; // ms for the whole path
    float verticalAcceleration = 0;
    std::uint32_t effectStartTime = 0;
    // The whole path, start first, with the packed offsets already expanded. Two or more points
    // unless type == Stop.
    std::vector<Vec3> path;
};

[[nodiscard]] std::expected<MonsterMove, std::string> parseMonsterMove(std::span<const std::uint8_t> payload,
                                                                       bool transport = false);

// Position along a monster move `elapsedMs` after it started: linear by distance along the
// path, clamped to the end. Catmull-Rom paths are evaluated as polylines (close enough at the
// spacing the server uses; TODO: the client's spline evaluator, FUN_006EB680).
struct PathPosition {
    Vec3 position;
    float facing = 0; // direction of travel
    bool finished = false;
};
[[nodiscard]] PathPosition evaluatePath(const MonsterMove& move, std::uint32_t elapsedMs);

// Server messages to our own mover that must be acknowledged (handler 0x00732450 ->
// FUN_007307A0): packed GUID, u32 counter, then per opcode a MovementInfo (MSG_MOVE_TELEPORT_ACK),
// a speed (SMSG_FORCE_*_SPEED_CHANGE; the run speed one has an extra u8 first), a float height (0x516),
// a knockback or nothing (root, hover, water walk and can-transition-between-swim-and-fly 0x33E/0x33F, T-0465).
struct ForcedMove {
    std::uint64_t guid = 0;
    std::uint32_t counter = 0;
    std::optional<MovementInfo> movement; // MSG_MOVE_TELEPORT_ACK
    std::optional<float> speed;           // the speed changes
    std::optional<float> height;          // SMSG_MOVE_SET_COLLISION_HGT
    std::optional<KnockBack> knockBack;   // SMSG_MOVE_KNOCK_BACK
};
[[nodiscard]] std::expected<ForcedMove, std::string> parseForcedMove(std::uint32_t opcode,
                                                                     std::span<const std::uint8_t> payload);

// The state SMSG_MOVE_SET/UNSET_CAN_FLY, SMSG_MOVE_WATER_WALK/LAND_WALK, SMSG_MOVE_SET/UNSET_HOVER and
// SMSG_MOVE_SET/UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY impose on *our* mover, and the ack opcode the
// server expects for it (orig: Unit_HandleForcedMove 0x007307A0 -> 0x006EF060 / 0x006EED70 / 0x006EEEF0 /
// 0x006EF150, which queue the change; the ack goes out once it is applied). Empty for any other opcode.
// The last pair is MovementFlags2 rather than MovementFlags: 0x33E/0x33F set/clear 0x4000 there.
struct ForcedFlagChange {
    std::uint32_t set = 0;
    std::uint32_t clear = 0;
    std::uint32_t ackOpcode = 0;
    std::uint16_t set2 = 0;
    std::uint16_t clear2 = 0;
};
[[nodiscard]] std::optional<ForcedFlagChange> forcedFlagChange(std::uint32_t opcode);

// The same changes for *any* unit, from the SMSG_SPLINE_MOVE_* set (Unit_ApplySplineMoveFlag
// 0x00740BA0): no counter and no ack. Returns `flags` as the client's CMovement setter for `opcode`
// leaves them; some depend on the state (a falling unit is only marked to root on landing, only a
// unit that may fly starts flying). `flags` unchanged for any other opcode.
[[nodiscard]] std::uint32_t splineMoveFlags(std::uint32_t opcode, std::uint32_t flags, std::uint16_t flags2);

// The opcodes the two above answer for, in opcode order (Session registers a handler for each).
inline constexpr std::array kForcedFlagOpcodes{
    opcode::SMSG_MOVE_WATER_WALK,
    opcode::SMSG_MOVE_LAND_WALK,
    opcode::SMSG_MOVE_SET_HOVER,
    opcode::SMSG_MOVE_UNSET_HOVER,
    opcode::SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY,
    opcode::SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY,
    opcode::SMSG_MOVE_SET_CAN_FLY,
    opcode::SMSG_MOVE_UNSET_CAN_FLY,
};
inline constexpr std::array kSplineMoveStateOpcodes{
    opcode::SMSG_SPLINE_MOVE_UNROOT,          opcode::SMSG_SPLINE_MOVE_FEATHER_FALL,
    opcode::SMSG_SPLINE_MOVE_NORMAL_FALL,     opcode::SMSG_SPLINE_MOVE_SET_HOVER,
    opcode::SMSG_SPLINE_MOVE_UNSET_HOVER,     opcode::SMSG_SPLINE_MOVE_WATER_WALK,
    opcode::SMSG_SPLINE_MOVE_LAND_WALK,       opcode::SMSG_SPLINE_MOVE_START_SWIM,
    opcode::SMSG_SPLINE_MOVE_STOP_SWIM,       opcode::SMSG_SPLINE_MOVE_SET_RUN_MODE,
    opcode::SMSG_SPLINE_MOVE_SET_WALK_MODE,   opcode::SMSG_SPLINE_MOVE_ROOT,
    opcode::SMSG_SPLINE_MOVE_SET_FLYING,      opcode::SMSG_SPLINE_MOVE_UNSET_FLYING,
    opcode::SMSG_SPLINE_MOVE_GRAVITY_DISABLE, opcode::SMSG_SPLINE_MOVE_GRAVITY_ENABLE,
};

// SMSG_SPLINE_MOVE_*: a packed GUID and nothing else; the opcode says what changes (splineMoveFlags).
struct SplineMoveState {
    std::uint64_t guid = 0;
    std::uint32_t opcode = 0;
};
[[nodiscard]] std::expected<SplineMoveState, std::string> parseSplineMove(std::uint32_t opcode,
                                                                          std::span<const std::uint8_t> payload);

// SMSG_DISMOUNT (0x3AC, handler 0x00741A40): the unit's packed GUID and nothing else. The handler
// clears unit state at CGUnit_C +0x9C0 (not understood yet) and touches no movement flags; AzerothCore
// sends it from Unit::Dismount.
[[nodiscard]] std::expected<std::uint64_t, std::string> parseDismount(std::span<const std::uint8_t> payload);

// SMSG_CLIENT_CONTROL_UPDATE (0x159, handler 0x0072D0B0): the unit's packed GUID and a byte, whether we control it
// now (docs/re/vehicles.md).
struct ClientControl {
    std::uint64_t guid = 0;
    bool allow = false;
};
[[nodiscard]] std::expected<ClientControl, std::string> parseClientControlUpdate(std::span<const std::uint8_t> payload);
// SMSG_PLAYER_VEHICLE_DATA (0x4A7, handler 0x00716DB0): a player's packed GUID and the Vehicle.dbc id it now is (0:
// none; a vehicle mount such as the Traveler's Tundra Mammoth).
struct PlayerVehicleData {
    std::uint64_t guid = 0;
    std::uint32_t vehicleId = 0;
};
[[nodiscard]] std::expected<PlayerVehicleData, std::string>
parsePlayerVehicleData(std::span<const std::uint8_t> payload);

// SMSG_DESTROY_OBJECT: a full (not packed) u64 GUID and a u8 that is set when the object died
// (orig: handler 0x004D7610 - GetUInt64, GetUInt8; a set flag on a unit plays its death).
struct DestroyObject {
    std::uint64_t guid = 0;
    bool died = false;
};
[[nodiscard]] std::expected<DestroyObject, std::string> parseDestroyObject(std::span<const std::uint8_t> payload);

// Builders for our own movement. Layouts confirmed against the original client's packets
// (captures/2026-10-11-185601.owpk): a MSG_MOVE_* is packedGuid + MovementInfo; the teleport
// ack is packedGuid, u32 counter, u32 time; a speed change ack is packedGuid, u32 counter,
// MovementInfo, float speed.
void writePackedGuid(core::ByteWriter& w, std::uint64_t guid);
// A body that is only a packed guid (CMSG_DELETEEQUIPMENT_SET, CMSG_QUERY_INSPECT_ACHIEVEMENTS).
[[nodiscard]] std::vector<std::uint8_t> buildPackedGuid(std::uint64_t guid);
void writeMovementInfo(core::ByteWriter& w, const MovementInfo& movement);
[[nodiscard]] std::vector<std::uint8_t> buildMovePacket(std::uint64_t guid, const MovementInfo& movement);
// CMSG_MOVE_SPLINE_DONE (0x2C9): packed guid, MovementInfo, u32 the spline's id (as the original sends it at
// the end of a Charge, captures/2026-10-21-203621.owpk; docs/protocol/movement.md).
[[nodiscard]] std::vector<std::uint8_t> buildSplineDone(std::uint64_t guid, const MovementInfo& movement,
                                                        std::uint32_t splineId);
// The acks that carry nothing after the MovementInfo: CMSG_FORCE_MOVE_ROOT_ACK / UNROOT_ACK (0x0E9 / 0x0EB),
// CMSG_MOVE_KNOCK_BACK_ACK (0x0F0; orig FUN_006EF860 case 0x22 -> FUN_007413F0): packed guid, u32 counter,
// MovementInfo.
[[nodiscard]] std::vector<std::uint8_t> buildMoveAck(std::uint64_t guid, std::uint32_t counter,
                                                     const MovementInfo& movement);
[[nodiscard]] std::vector<std::uint8_t> buildTeleportAck(std::uint64_t guid, std::uint32_t counter, std::uint32_t time);
// CMSG_SET_ACTIVE_MOVER (0x26A) and CMSG_SPELLCLICK (0x3F8): a plain u64 GUID.
[[nodiscard]] std::vector<std::uint8_t> buildGuid64(std::uint64_t guid);
// CMSG_FAR_SIGHT (0x27A): one byte, 1 when our view moved to PLAYER_FARSIGHT's unit, 0 when it came back.
[[nodiscard]] std::vector<std::uint8_t> buildFarSight(bool on);
[[nodiscard]] std::vector<std::uint8_t> buildSpeedChangeAck(std::uint64_t guid, std::uint32_t counter,
                                                            const MovementInfo& movement, float speed);
// CMSG_MOVE_SET_CAN_FLY_ACK (0x345), CMSG_MOVE_WATER_WALK_ACK (0x2D0), CMSG_MOVE_HOVER_ACK
// (0x0F6) and CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK (0x340): packed guid, u32 counter,
// MovementInfo, then a float that is 1.0 when the server is setting the flag and 0.0 when it is clearing
// it (captures/2026-10-11-185601.owpk: the two can-fly set acks end 00 00 80 3f, all 45 clear acks
// 00 00 00 00). 0x340 shares the layout statically: CGUnit_C_OnMoveEvent 0x007413F0 ->
// CGUnit_C_BuildMovePacket 0x0071EF80, with 0x340 in the counter/MovementInfo/float opcode sets
// 0x00990370 / 0x00990420 / 0x007151F0 (T-0465). AzerothCore reads the float as a u32 `isApplied`.
[[nodiscard]] std::vector<std::uint8_t> buildMoveFlagAck(std::uint64_t guid, std::uint32_t counter,
                                                         const MovementInfo& movement, bool applied);

} // namespace ow::net
