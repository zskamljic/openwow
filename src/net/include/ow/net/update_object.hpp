#pragma once

// SMSG_UPDATE_OBJECT / SMSG_COMPRESSED_UPDATE_OBJECT parsing (3.3.5a).
// Format notes: docs/protocol/update-object.md. Field indices: ow/net/update_fields.hpp.

#include "ow/core/bytes.hpp"
#include "ow/net/move_speeds.hpp"
#include <array>

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ow::net {

enum class UpdateType : std::uint8_t {
    Values = 0,
    Movement = 1,
    CreateObject = 2,
    CreateObject2 = 3,
    OutOfRange = 4,
    NearObjects = 5,
};

enum class ObjectTypeId : std::uint8_t {
    Object = 0,
    Item = 1,
    Container = 2,
    Unit = 3,
    Player = 4,
    GameObject = 5,
    DynamicObject = 6,
    Corpse = 7,
};

// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace update_flag {
inline constexpr std::uint16_t Self = 0x0001;
inline constexpr std::uint16_t Transport = 0x0002;
inline constexpr std::uint16_t HasTarget = 0x0004;
inline constexpr std::uint16_t Unknown = 0x0008;
inline constexpr std::uint16_t LowGuid = 0x0010;
inline constexpr std::uint16_t Living = 0x0020;
inline constexpr std::uint16_t StationaryPosition = 0x0040;
inline constexpr std::uint16_t Vehicle = 0x0080;
inline constexpr std::uint16_t Position = 0x0100;
inline constexpr std::uint16_t Rotation = 0x0200;
} // namespace update_flag
// NOLINTEND(readability-identifier-naming)

// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace movement_flag {
inline constexpr std::uint32_t Forward = 0x00000001;
inline constexpr std::uint32_t Backward = 0x00000002;
inline constexpr std::uint32_t StrafeLeft = 0x00000004;
inline constexpr std::uint32_t StrafeRight = 0x00000008;
inline constexpr std::uint32_t TurnLeft = 0x00000010;
inline constexpr std::uint32_t TurnRight = 0x00000020;
inline constexpr std::uint32_t PitchUp = 0x00000040;
inline constexpr std::uint32_t PitchDown = 0x00000080;
inline constexpr std::uint32_t Walking = 0x00000100;
inline constexpr std::uint32_t OnTransport = 0x00000200;
// Gravity is off (SMSG_MOVE_GRAVITY_DISABLE, SMSG_SPLINE_MOVE_GRAVITY_DISABLE; orig 0x0098B310).
inline constexpr std::uint32_t DisableGravity = 0x00000400;
inline constexpr std::uint32_t Root = 0x00000800;
inline constexpr std::uint32_t Falling = 0x00001000;
inline constexpr std::uint32_t FallingFar = 0x00002000;
// A key changed in the air: noted, applied on landing (orig: 0x006EB3B0; AC's MOVEMENTFLAG_PENDING_*).
inline constexpr std::uint32_t PendingStop = 0x00004000;       // forward/backward released
inline constexpr std::uint32_t PendingStrafeStop = 0x00008000; // strafe released
inline constexpr std::uint32_t PendingForward = 0x00010000;
inline constexpr std::uint32_t PendingBackward = 0x00020000;
inline constexpr std::uint32_t PendingStrafeLeft = 0x00040000;
inline constexpr std::uint32_t PendingStrafeRight = 0x00080000;
// Rooted while falling: the root waits for the landing (orig: 0x0098C4F0; AC's MOVEMENTFLAG_PENDING_ROOT).
inline constexpr std::uint32_t PendingRoot = 0x00100000;
inline constexpr std::uint32_t MoveMask = Forward | Backward | StrafeLeft | StrafeRight;
inline constexpr std::uint32_t TurnMask = TurnLeft | TurnRight;
inline constexpr std::uint32_t Swimming = 0x00200000;
inline constexpr std::uint32_t Ascending = 0x00400000;  // Space while swimming
inline constexpr std::uint32_t Descending = 0x00800000; // the crouch key while swimming
// Allowed to fly (SMSG_MOVE_SET_CAN_FLY); Flying is the state the mover is in.
inline constexpr std::uint32_t CanFly = 0x01000000;
inline constexpr std::uint32_t Flying = 0x02000000;
inline constexpr std::uint32_t SplineElevation = 0x04000000;
inline constexpr std::uint32_t SplineEnabled = 0x08000000;
// Walking on water (SMSG_MOVE_WATER_WALK / SMSG_SPLINE_MOVE_WATER_WALK).
inline constexpr std::uint32_t WaterWalking = 0x10000000;
// Feather fall (SMSG_SPLINE_MOVE_FEATHER_FALL; orig 0x00987440).
inline constexpr std::uint32_t FallingSlow = 0x20000000;
// Hovering (SMSG_MOVE_SET_HOVER / SMSG_SPLINE_MOVE_SET_HOVER).
inline constexpr std::uint32_t Hover = 0x40000000;
inline constexpr std::uint16_t NoJumping2 = 0x0002;            // flags2: CMovement_Jump 0x009883F0 refuses the key
inline constexpr std::uint16_t AlwaysAllowPitching2 = 0x0020;  // flags2
inline constexpr std::uint16_t InterpolatedMovement2 = 0x0400; // flags2
// Can transition between swim and fly (SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY 0x33E, move event 0x38
// in CGUnit_ApplyMoveEvent 0x006ED0F0): with it a flier's collision query drops the liquids (T-0465).
inline constexpr std::uint16_t CanTransitionSwimAndFly2 = 0x4000;
} // namespace movement_flag
// NOLINTEND(readability-identifier-naming)

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

// Reads three consecutive floats. This and core::readVec3At (the offset-based twin used by the
// file formats) are the only vec3 readers in the tree; there used to be three copies.
[[nodiscard]] Vec3 readVec3(core::ByteReader& r);

struct TransportInfo {
    std::uint64_t guid = 0;
    Vec3 offset;
    float orientation = 0;
    std::uint32_t time = 0;
    std::uint8_t seat = 0;
    std::optional<std::uint32_t> time2;
};

struct MovementInfo {
    std::uint32_t flags = 0;
    std::uint16_t flags2 = 0;
    std::uint32_t time = 0;
    Vec3 position;
    float orientation = 0;
    std::optional<TransportInfo> transport;
    std::optional<float> pitch;
    std::uint32_t fallTime = 0;
    struct Jump {
        // Wire order. zSpeed counts downward as positive (a jump starts at -7.955547). The
        // direction is cos first: a falling heartbeat facing 3.1415901 carries -1.0 then 2.5e-6
        // (captures/2026-10-11-185601.owpk, 341.301 s). AzerothCore names these the other way round.
        float zSpeed = 0, cosAngle = 0, sinAngle = 0, xySpeed = 0;
    };
    std::optional<Jump> jump;
    std::optional<float> splineElevation;
};

struct SplineInfo {
    std::uint32_t flags = 0;
    std::optional<float> finalAngle;
    std::optional<std::uint64_t> finalTarget;
    std::optional<Vec3> finalPoint;
    std::uint32_t timePassed = 0, duration = 0, id = 0;
    float durationMod = 1, durationModNext = 1, verticalAcceleration = 0;
    std::uint32_t effectStartTime = 0;
    std::vector<Vec3> points;
    std::uint8_t mode = 0;
    Vec3 finalDestination;
};

struct MovementBlock {
    std::uint16_t updateFlags = 0;
    // UPDATEFLAG_LIVING
    std::optional<MovementInfo> movement;
    MoveSpeeds speeds{}; // nine floats; see ow/net/move_speeds.hpp for the field order
    std::optional<SplineInfo> spline;
    // UPDATEFLAG_POSITION / UPDATEFLAG_STATIONARY_POSITION
    std::optional<std::uint64_t> positionTransportGuid;
    std::optional<Vec3> position;
    std::optional<Vec3> transportOffset;
    float orientation = 0;
    float corpseOrientation = 0;
    // misc
    // UPDATEFLAG_UNKNOWN (0x8) and UPDATEFLAG_LOWGUID (0x10): the client reads both into its create record
    // and never looks at them again (docs/protocol/update-object.md "Flags 0x8 and 0x10"). AzerothCore sends
    // 0 for the first and the GUID's counter for the second (guessed constants for units and players).
    std::optional<std::uint32_t> unknown;
    std::optional<std::uint32_t> lowGuid;
    std::optional<std::uint64_t> target;
    std::optional<std::uint32_t> transportTime;
    std::optional<std::uint32_t> vehicleId;
    float vehicleFacing = 0;
    std::optional<std::uint64_t> rotation;
};

// Sparse set of changed 32-bit field values, in index order.
using ValuesUpdate = std::vector<std::pair<std::uint16_t, std::uint32_t>>;

struct UpdateBlock {
    UpdateType type = UpdateType::Values;
    std::uint64_t guid = 0;
    ObjectTypeId objectType = ObjectTypeId::Object; // create blocks only
    std::optional<MovementBlock> movement;          // create and movement blocks
    ValuesUpdate values;                            // create and values blocks
    std::vector<std::uint64_t> guids;               // out-of-range / near-object blocks
};

// Parses an SMSG_UPDATE_OBJECT payload. Requires the payload to be consumed exactly.
std::expected<std::vector<UpdateBlock>, std::string> parseUpdateObject(std::span<const std::uint8_t> payload);

// The pieces an update block is built from, exposed because the MSG_MOVE_* and SMSG_MONSTER_MOVE
// packets carry exactly the same MovementInfo (orig: FUN_00741B60 reads a packed GUID and then
// hands the rest to the MovementInfo reader). Keep them here so the two paths cannot drift apart.
std::uint64_t readPackedGuid(core::ByteReader& r);
MovementInfo readMovementInfo(core::ByteReader& r);
SplineInfo readSpline(core::ByteReader& r);

// The packed rotation of UPDATEFLAG_ROTATION (gameobjects): a unit quaternion with w >= 0 in 64
// bits - x in bits 42..63 (22-bit signed, /2^21), y in 21..41 and z in 0..20 (21-bit signed, /2^20);
// w is implied. orig: the packer FUN_004F43B0 (it flips the sign so w >= 0); unpack is its inverse.
struct Quaternion {
    float x = 0, y = 0, z = 0, w = 1;
};
Quaternion unpackRotation(std::uint64_t packed);
std::uint64_t packRotation(const Quaternion& q);

// Parses either update packet: SMSG_UPDATE_OBJECT as is, SMSG_COMPRESSED_UPDATE_OBJECT inflated first.
std::expected<std::vector<UpdateBlock>, std::string> parseUpdatePacket(std::uint32_t opcode,
                                                                       std::span<const std::uint8_t> payload);

// Inflates an SMSG_COMPRESSED_UPDATE_OBJECT payload (u32 size + zlib) into an UPDATE_OBJECT payload.
std::expected<std::vector<std::uint8_t>, std::string> inflateUpdateObject(std::span<const std::uint8_t> payload);

} // namespace ow::net
