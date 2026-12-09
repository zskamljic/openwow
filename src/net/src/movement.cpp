#include "ow/net/movement.hpp"

#include "ow/core/bytes.hpp"
#include "packed_guid_packet.hpp"
#include "packet_end.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace ow::net {

namespace {

KnockBack readKnockBack(core::ByteReader& r) {
    return KnockBack{
        .cosAngle = r.getOr<float>(1),
        .sinAngle = r.getOr<float>(0),
        .horizontalSpeed = r.getOr<float>(0),
        .verticalSpeed = r.getOr<float>(0),
    };
}

} // namespace

std::expected<MovePacket, std::string> parseMove(std::span<const std::uint8_t> payload, std::uint32_t op) {
    core::ByteReader r(payload);
    MovePacket out;
    out.guid = readPackedGuid(r);
    out.movement = readMovementInfo(r);
    if (op == opcode::MSG_MOVE_KNOCK_BACK) {
        out.knockBack = readKnockBack(r);
    }
    // ok() catches a payload that ran out - without it a truncated packet parses into silently
    // zeroed fields. remaining() catches the opposite: bytes the layout does not account for,
    // which is what a wrong layout looks like. The client checks neither, because it seeks to
    // the end instead, so both of these are ours to be stricter about.
    return finishPacket(r, out, "movement");
}

namespace {

// orig: FUN_007152B0. Sign-extends 11/11/10-bit fields, scales by 0.25 and subtracts from `middle`.
Vec3 unpackOffset(std::uint32_t packed, const Vec3& middle) {
    const auto field = [&](int shift, int bits) {
        const auto raw = static_cast<std::int32_t>(packed << (32 - shift - bits)) >> (32 - bits);
        return static_cast<float>(raw) * 0.25f;
    };
    return Vec3{.x = middle.x - field(0, 11), .y = middle.y - field(11, 11), .z = middle.z - field(22, 10)};
}

constexpr std::uint32_t kMaxSplinePoints = 1000; // bound for a hostile count; real paths are short

} // namespace

std::expected<MonsterMove, std::string> parseMonsterMove(std::span<const std::uint8_t> payload, bool transport) {
    core::ByteReader r(payload);
    MonsterMove m;
    m.guid = readPackedGuid(r);
    if (transport) {
        m.transport = readPackedGuid(r);
        m.seat = r.getOr<std::uint8_t>(0);
    }
    r.skip(1); // u8 handed to FUN_0074B9B0; always 0 in captures
    m.start = readVec3(r);
    m.splineId = r.getOr<std::uint32_t>(0);
    m.type = static_cast<MonsterMoveType>(r.getOr<std::uint8_t>(0));
    switch (m.type) {
    case MonsterMoveType::Normal:
    case MonsterMoveType::Stop: break;
    case MonsterMoveType::FacingSpot: m.facingSpot = readVec3(r); break;
    case MonsterMoveType::FacingTarget: m.facingTarget = r.getOr<std::uint64_t>(0); break;
    case MonsterMoveType::FacingAngle: m.facingAngle = r.getOr<float>(0); break;
    default: return std::unexpected(std::format("unknown monster move type {}", std::to_underlying(m.type)));
    }
    if (m.type == MonsterMoveType::Stop) {
        m.path = {m.start};
    } else {
        m.flags = r.getOr<std::uint32_t>(0);
        if ((m.flags & spline_flag::Animation) != 0u) {
            m.animation = r.getOr<std::uint8_t>(0);
            m.animationDelay = r.getOr<std::uint32_t>(0);
        }
        m.duration = r.getOr<std::uint32_t>(0);
        if ((m.flags & spline_flag::Parabolic) != 0u) {
            m.verticalAcceleration = r.getOr<float>(0);
            m.effectStartTime = r.getOr<std::uint32_t>(0);
        }
        const auto count = r.getOr<std::uint32_t>(0);
        if (count == 0 || count > kMaxSplinePoints) {
            return std::unexpected(std::format("monster move with {} points", count));
        }
        m.path.reserve(count + 1);
        m.path.push_back(m.start);
        if ((m.flags & (spline_flag::Flying | spline_flag::Catmullrom)) != 0u) {
            for (std::uint32_t i = 0; i < count; ++i) {
                m.path.push_back(readVec3(r));
            }
        } else {
            const Vec3 destination = readVec3(r);
            const Vec3 middle{
                .x = (m.start.x + destination.x) * 0.5f,
                .y = (m.start.y + destination.y) * 0.5f,
                .z = (m.start.z + destination.z) * 0.5f,
            };
            for (std::uint32_t i = 1; i < count; ++i) {
                m.path.push_back(unpackOffset(r.getOr<std::uint32_t>(0), middle));
            }
            m.path.push_back(destination);
        }
    }
    return finishPacket(r, std::move(m), "monster move");
}

PathPosition evaluatePath(const MonsterMove& move, std::uint32_t elapsedMs) {
    const auto& path = move.path;
    PathPosition out;
    if (path.empty()) {
        return out;
    }
    out.position = path.back();
    out.finished = true;
    if (path.size() < 2 || elapsedMs >= move.duration) {
        if (path.size() >= 2) {
            const Vec3& a = path[path.size() - 2];
            out.facing = std::atan2(out.position.y - a.y, out.position.x - a.x);
        }
        return out;
    }
    const auto length = [](const Vec3& a, const Vec3& b) {
        return std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
    };
    float total = 0;
    for (std::size_t i = 1; i < path.size(); ++i) {
        total += length(path[i - 1], path[i]);
    }
    float along = total * static_cast<float>(elapsedMs) / static_cast<float>(move.duration);
    out.finished = false;
    for (std::size_t i = 1; i < path.size(); ++i) {
        const Vec3& a = path[i - 1];
        const Vec3& b = path[i];
        const float segment = length(a, b);
        if (along <= segment || i + 1 == path.size()) {
            const float t = segment > 0 ? std::clamp(along / segment, 0.0f, 1.0f) : 1.0f;
            out.position = Vec3{.x = a.x + (b.x - a.x) * t, .y = a.y + (b.y - a.y) * t, .z = a.z + (b.z - a.z) * t};
            if (segment > 0) {
                out.facing = std::atan2(b.y - a.y, b.x - a.x);
            }
            return out;
        }
        along -= segment;
    }
    return out;
}

std::expected<ForcedMove, std::string> parseForcedMove(std::uint32_t op, std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ForcedMove f;
    f.guid = readPackedGuid(r);
    f.counter = r.getOr<std::uint32_t>(0);
    switch (op) {
    case opcode::MSG_MOVE_TELEPORT_ACK: f.movement = readMovementInfo(r); break;
    case opcode::SMSG_FORCE_RUN_SPEED_CHANGE:
        r.skip(1); // orig: when non-zero the speed is also stored in a global (0x00CA11A4)
        f.speed = r.getOr<float>(0);
        break;
    case opcode::SMSG_FORCE_RUN_BACK_SPEED_CHANGE:
    case opcode::SMSG_FORCE_SWIM_SPEED_CHANGE:
    case opcode::SMSG_FORCE_WALK_SPEED_CHANGE: f.speed = r.getOr<float>(0); break;
    case opcode::SMSG_MOVE_SET_COLLISION_HGT: f.height = r.getOr<float>(0); break;
    case opcode::SMSG_MOVE_KNOCK_BACK: f.knockBack = readKnockBack(r); break;
    default: break;
    }
    if (!r.ok()) {
        return std::unexpected("truncated forced move");
    }
    return f;
}

std::optional<ForcedFlagChange> forcedFlagChange(std::uint32_t op) {
    using namespace movement_flag;
    switch (op) {
    case opcode::SMSG_MOVE_SET_CAN_FLY:
        return ForcedFlagChange{.set = CanFly, .clear = 0, .ackOpcode = opcode::CMSG_MOVE_SET_CAN_FLY_ACK};
    case opcode::SMSG_MOVE_UNSET_CAN_FLY:
        // orig 0x0098C240 also drops Flying, Ascending, Descending and the pitch keys; our mover never
        // flies (no flight movement yet), so only the two flags it can hold are cleared here.
        return ForcedFlagChange{.set = 0, .clear = CanFly | Flying, .ackOpcode = opcode::CMSG_MOVE_SET_CAN_FLY_ACK};
    case opcode::SMSG_MOVE_WATER_WALK:
        return ForcedFlagChange{.set = WaterWalking, .clear = 0, .ackOpcode = opcode::CMSG_MOVE_WATER_WALK_ACK};
    case opcode::SMSG_MOVE_LAND_WALK:
        return ForcedFlagChange{.set = 0, .clear = WaterWalking, .ackOpcode = opcode::CMSG_MOVE_WATER_WALK_ACK};
    case opcode::SMSG_MOVE_SET_HOVER:
        // orig 0x00987460: setting hover also drops SplineElevation (0x04000000).
        return ForcedFlagChange{.set = Hover, .clear = SplineElevation, .ackOpcode = opcode::CMSG_MOVE_HOVER_ACK};
    case opcode::SMSG_MOVE_UNSET_HOVER:
        return ForcedFlagChange{.set = 0, .clear = Hover, .ackOpcode = opcode::CMSG_MOVE_HOVER_ACK};
    // orig 0x007307A0 -> 0x006EF150: packed guid, u32 counter, nothing else; set queues move event 0x38
    // (CMovement+0x48 |= 0x4000), clear event 0x39 (&= ~0x4000), both acked with 0x340 and 1.0f / 0.0f.
    case opcode::SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY:
        return ForcedFlagChange{
            .set = 0,
            .clear = 0,
            .ackOpcode = opcode::CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK,
            .set2 = CanTransitionSwimAndFly2,
            .clear2 = 0,
        };
    case opcode::SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY:
        return ForcedFlagChange{
            .set = 0,
            .clear = 0,
            .ackOpcode = opcode::CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK,
            .set2 = 0,
            .clear2 = CanTransitionSwimAndFly2,
        };
    default: return std::nullopt;
    }
}

// orig: the CMovement setters Unit_ApplySplineMoveFlag (0x00740BA0) calls, one per opcode.
std::uint32_t splineMoveFlags(std::uint32_t op, std::uint32_t flags, std::uint16_t flags2) {
    using namespace movement_flag;
    switch (op) {
    case opcode::SMSG_SPLINE_MOVE_ROOT: // 0x0098C4F0
        if ((flags & Root) != 0) {
            return flags;
        }
        // A falling unit roots when it lands. The client tests CMovement +0xBC (the active
        // server-spline state pointer, T-0297: docs/protocol/movement.md); we have no per-unit
        // spline flag here and still use OnTransport as a proxy, which is not the client's test.
        if ((flags & Falling) != 0 && (flags & OnTransport) == 0) {
            return flags | PendingRoot;
        }
        // Rooted: no keys, no pending key changes, no swim ascend/descend.
        return (flags | Root) &
               ~(MoveMask | TurnMask | PitchUp | PitchDown | PendingStop | PendingStrafeStop | PendingForward |
                 PendingBackward | PendingStrafeLeft | PendingStrafeRight | PendingRoot | Ascending | Descending);
    case opcode::SMSG_SPLINE_MOVE_UNROOT: return flags & ~(Root | PendingRoot); // 0x0098C550
    case opcode::SMSG_SPLINE_MOVE_FEATHER_FALL: return flags | FallingSlow;     // 0x00987440
    case opcode::SMSG_SPLINE_MOVE_NORMAL_FALL: return flags & ~FallingSlow;
    case opcode::SMSG_SPLINE_MOVE_SET_HOVER: return (flags & ~SplineElevation) | Hover; // 0x00987460
    case opcode::SMSG_SPLINE_MOVE_UNSET_HOVER: return flags & ~Hover;
    case opcode::SMSG_SPLINE_MOVE_WATER_WALK: return flags | WaterWalking; // 0x009873F0
    case opcode::SMSG_SPLINE_MOVE_LAND_WALK: return flags & ~WaterWalking;
    case opcode::SMSG_SPLINE_MOVE_START_SWIM: return (flags & ~(Flying | SplineElevation)) | Swimming; // 0x00989660
    case opcode::SMSG_SPLINE_MOVE_STOP_SWIM: // 0x0098BFF0: the pitch keys stay when pitching is always allowed
        if ((flags2 & AlwaysAllowPitching2) != 0) {
            return flags & ~(Swimming | Ascending | Descending);
        }
        return flags & ~(Swimming | Ascending | Descending | PitchUp | PitchDown);
    case opcode::SMSG_SPLINE_MOVE_SET_RUN_MODE: return flags & ~Walking; // 0x0098B0E0
    case opcode::SMSG_SPLINE_MOVE_SET_WALK_MODE: return flags | Walking;
    case opcode::SMSG_SPLINE_MOVE_SET_FLYING: // 0x00989890: only a unit that may fly, and not about to root
        if ((flags & CanFly) == 0 || (flags & PendingRoot) != 0) {
            return flags;
        }
        return (flags & ~(Swimming | Falling | FallingFar | SplineElevation)) | Flying;
    case opcode::SMSG_SPLINE_MOVE_UNSET_FLYING: // 0x0098C240
        return flags & ~(Flying | Ascending | Descending | PitchUp | PitchDown);
    case opcode::SMSG_SPLINE_MOVE_GRAVITY_DISABLE: return flags | DisableGravity; // 0x0098B310
    case opcode::SMSG_SPLINE_MOVE_GRAVITY_ENABLE: return flags & ~DisableGravity;
    default: return flags;
    }
}

std::expected<SplineMoveState, std::string> parseSplineMove(std::uint32_t op, std::span<const std::uint8_t> payload) {
    if (std::ranges::find(kSplineMoveStateOpcodes, op) == kSplineMoveStateOpcodes.end()) {
        return std::unexpected("not a spline move state packet");
    }
    core::ByteReader r(payload);
    const SplineMoveState out{.guid = readPackedGuid(r), .opcode = op};
    return finishPacket(r, out, "spline move state");
}

std::expected<std::uint64_t, std::string> parseDismount(std::span<const std::uint8_t> payload) {
    return parsePackedGuidPacket(payload, "dismount");
}

std::expected<ClientControl, std::string> parseClientControlUpdate(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ClientControl c;
    c.guid = readPackedGuid(r);
    c.allow = r.getOr<std::uint8_t>(0) != 0;
    return finishPacket(r, c, "client control update");
}

std::expected<PlayerVehicleData, std::string> parsePlayerVehicleData(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    PlayerVehicleData d;
    d.guid = readPackedGuid(r);
    d.vehicleId = r.getOr<std::uint32_t>(0);
    return finishPacket(r, d, "player vehicle data");
}

std::expected<DestroyObject, std::string> parseDestroyObject(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    DestroyObject d;
    d.guid = r.getOr<std::uint64_t>(0);
    d.died = r.getOr<std::uint8_t>(0) != 0;
    return finishPacket(r, d, "destroy object");
}

// ---------------------------------------------------------------- builders

void writePackedGuid(core::ByteWriter& w, std::uint64_t guid) {
    std::uint8_t mask = 0;
    for (int i = 0; i < 8; ++i) {
        if (((guid >> (8 * i)) & 0xFF) != 0u) {
            mask |= static_cast<std::uint8_t>(1u << i);
        }
    }
    w.put(mask);
    for (int i = 0; i < 8; ++i) {
        if ((mask & (1u << i)) != 0u) {
            w.put(static_cast<std::uint8_t>((guid >> (8 * i)) & 0xFF));
        }
    }
}

std::vector<std::uint8_t> buildPackedGuid(std::uint64_t guid) {
    core::ByteWriter w;
    writePackedGuid(w, guid);
    return std::move(w).data();
}

void writeMovementInfo(core::ByteWriter& w, const MovementInfo& m) {
    w.put(m.flags);
    w.put(m.flags2);
    w.put(m.time);
    w.put(m.position.x);
    w.put(m.position.y);
    w.put(m.position.z);
    w.put(m.orientation);
    // The optional fields are decided by the same flags readMovementInfo tests, not by whether
    // the optional is engaged. Otherwise a MovementInfo with pitch set but the flying flag clear
    // would serialise a field the parser will not read back, and the two would silently disagree.
    if ((m.flags & movement_flag::OnTransport) != 0u) {
        const TransportInfo& t = m.transport.value_or(TransportInfo{});
        writePackedGuid(w, t.guid);
        w.put(t.offset.x);
        w.put(t.offset.y);
        w.put(t.offset.z);
        w.put(t.orientation);
        w.put(t.time);
        w.put(t.seat);
        if (t.time2) {
            w.put(*t.time2);
        }
    }
    if (((m.flags & (movement_flag::Swimming | movement_flag::Flying)) != 0u) ||
        ((m.flags2 & movement_flag::AlwaysAllowPitching2) != 0)) {
        w.put(m.pitch.value_or(0.0f));
    }
    w.put(m.fallTime);
    if ((m.flags & movement_flag::Falling) != 0u) {
        const MovementInfo::Jump& j = m.jump.value_or(MovementInfo::Jump{});
        w.put(j.zSpeed);
        w.put(j.cosAngle);
        w.put(j.sinAngle);
        w.put(j.xySpeed);
    }
    if ((m.flags & movement_flag::SplineElevation) != 0u) {
        w.put(m.splineElevation.value_or(0.0f));
    }
}

std::vector<std::uint8_t> buildMovePacket(std::uint64_t guid, const MovementInfo& movement) {
    core::ByteWriter w;
    writePackedGuid(w, guid);
    writeMovementInfo(w, movement);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildSplineDone(std::uint64_t guid, const MovementInfo& movement, std::uint32_t splineId) {
    core::ByteWriter w;
    writePackedGuid(w, guid);
    writeMovementInfo(w, movement);
    w.put(splineId);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildMoveAck(std::uint64_t guid, std::uint32_t counter, const MovementInfo& movement) {
    core::ByteWriter w;
    writePackedGuid(w, guid);
    w.put(counter);
    writeMovementInfo(w, movement);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildGuid64(std::uint64_t guid) {
    core::ByteWriter w;
    w.put(guid);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildFarSight(bool on) {
    core::ByteWriter w;
    w.put(static_cast<std::uint8_t>(on ? 1 : 0));
    return std::move(w).data();
}

std::vector<std::uint8_t> buildTeleportAck(std::uint64_t guid, std::uint32_t counter, std::uint32_t time) {
    core::ByteWriter w;
    writePackedGuid(w, guid);
    w.put(counter);
    w.put(time);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildSpeedChangeAck(std::uint64_t guid, std::uint32_t counter, const MovementInfo& movement,
                                              float speed) {
    core::ByteWriter w;
    writePackedGuid(w, guid);
    w.put(counter);
    writeMovementInfo(w, movement);
    w.put(speed);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildMoveFlagAck(std::uint64_t guid, std::uint32_t counter, const MovementInfo& movement,
                                           bool applied) {
    core::ByteWriter w;
    writePackedGuid(w, guid);
    w.put(counter);
    writeMovementInfo(w, movement);
    w.put(applied ? 1.0f : 0.0f); // the original writes a float, not a bool
    return std::move(w).data();
}

} // namespace ow::net
