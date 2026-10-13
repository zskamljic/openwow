#include "ow/net/movement.hpp"

#include "ow/net/byte_buffer.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace ow::net {

namespace opcode {

bool isMoveOpcode(std::uint32_t op) noexcept {
    // Every opcode registered with NetClient_HandleMove @ 0x00741B60.
    switch (op) {
    case 0x0B5:
    case 0x0B6:
    case 0x0B7:
    case 0x0B8:
    case 0x0B9:
    case 0x0BA:
    case 0x0BB:
    case 0x0BC:
    case 0x0BD:
    case 0x0BE:
    case 0x0BF:
    case 0x0C0:
    case 0x0C1:
    case 0x0C2:
    case 0x0C3:
    case 0x0C5:
    case 0x0C9:
    case 0x0CA:
    case 0x0CB:
    case 0x0D9:
    case 0x0DA:
    case 0x0DB:
    case 0x0EC:
    case 0x0ED:
    case 0x0EE:
    case 0x0F1:
    case 0x0F7:
    case 0x2B0:
    case 0x2B1:
    case 0x341:
    case 0x342:
    case 0x34A:
    case 0x359:
    case 0x35A:
    case 0x3A7:
    case 0x3AD:
    case 0x4D2: return true;
    default: return false;
    }
}

} // namespace opcode

std::expected<MovePacket, std::string> parseMove(std::span<const std::uint8_t> payload) {
    ByteReader r(payload);
    MovePacket out;
    out.guid = readPackedGuid(r);
    out.movement = readMovementInfo(r);
    // ok() catches a payload that ran out - without it a truncated packet parses into silently
    // zeroed fields. remaining() catches the opposite: bytes the layout does not account for,
    // which is what a wrong layout looks like. The client checks neither, because it seeks to
    // the end instead, so both of these are ours to be stricter about.
    if (!r.ok()) return std::unexpected("truncated movement");
    if (r.remaining() != 0) return std::unexpected("trailing bytes after movement");
    return out;
}

namespace {

Vec3 readVec3(ByteReader& r) {
    Vec3 v;
    v.x = r.getOr<float>(0);
    v.y = r.getOr<float>(0);
    v.z = r.getOr<float>(0);
    return v;
}

// orig: FUN_007152B0. Sign-extends 11/11/10-bit fields, scales by 0.25 and subtracts from `middle`.
Vec3 unpackOffset(std::uint32_t packed, const Vec3& middle) {
    const auto field = [&](int shift, int bits) {
        const auto raw = static_cast<std::int32_t>(packed << (32 - shift - bits)) >> (32 - bits);
        return static_cast<float>(raw) * 0.25f;
    };
    return Vec3{middle.x - field(0, 11), middle.y - field(11, 11), middle.z - field(22, 10)};
}

constexpr std::uint32_t kMaxSplinePoints = 1000; // bound for a hostile count; real paths are short

} // namespace

std::expected<MonsterMove, std::string> parseMonsterMove(std::span<const std::uint8_t> payload, bool transport) {
    ByteReader r(payload);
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
        if (m.flags & spline_flag::Animation) {
            m.animation = r.getOr<std::uint8_t>(0);
            m.animationDelay = r.getOr<std::uint32_t>(0);
        }
        m.duration = r.getOr<std::uint32_t>(0);
        if (m.flags & spline_flag::Parabolic) {
            m.verticalAcceleration = r.getOr<float>(0);
            m.effectStartTime = r.getOr<std::uint32_t>(0);
        }
        const auto count = r.getOr<std::uint32_t>(0);
        if (count == 0 || count > kMaxSplinePoints)
            return std::unexpected(std::format("monster move with {} points", count));
        m.path.reserve(count + 1);
        m.path.push_back(m.start);
        if (m.flags & (spline_flag::Flying | spline_flag::Catmullrom)) {
            for (std::uint32_t i = 0; i < count; ++i) m.path.push_back(readVec3(r));
        } else {
            const Vec3 destination = readVec3(r);
            const Vec3 middle{(m.start.x + destination.x) * 0.5f, (m.start.y + destination.y) * 0.5f,
                              (m.start.z + destination.z) * 0.5f};
            for (std::uint32_t i = 1; i < count; ++i) m.path.push_back(unpackOffset(r.getOr<std::uint32_t>(0), middle));
            m.path.push_back(destination);
        }
    }
    if (!r.ok()) return std::unexpected("truncated monster move");
    if (r.remaining() != 0) return std::unexpected("trailing bytes after monster move");
    return m;
}

PathPosition evaluatePath(const MonsterMove& move, std::uint32_t elapsedMs) {
    const auto& path = move.path;
    PathPosition out;
    if (path.empty()) return out;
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
    for (std::size_t i = 1; i < path.size(); ++i) total += length(path[i - 1], path[i]);
    float along = total * static_cast<float>(elapsedMs) / static_cast<float>(move.duration);
    out.finished = false;
    for (std::size_t i = 1; i < path.size(); ++i) {
        const Vec3 &a = path[i - 1], &b = path[i];
        const float segment = length(a, b);
        if (along <= segment || i + 1 == path.size()) {
            const float t = segment > 0 ? std::clamp(along / segment, 0.0f, 1.0f) : 1.0f;
            out.position = Vec3{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
            if (segment > 0) out.facing = std::atan2(b.y - a.y, b.x - a.x);
            return out;
        }
        along -= segment;
    }
    return out;
}

std::expected<ForcedMove, std::string> parseForcedMove(std::uint32_t op, std::span<const std::uint8_t> payload) {
    ByteReader r(payload);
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
    default: break;
    }
    if (!r.ok()) return std::unexpected("truncated forced move");
    return f;
}

std::expected<DestroyObject, std::string> parseDestroyObject(std::span<const std::uint8_t> payload) {
    ByteReader r(payload);
    DestroyObject d;
    d.guid = r.getOr<std::uint64_t>(0);
    d.died = r.getOr<std::uint8_t>(0) != 0;
    if (!r.ok()) return std::unexpected("truncated destroy object");
    if (r.remaining() != 0) return std::unexpected("trailing bytes after destroy object");
    return d;
}

// ---------------------------------------------------------------- builders

void writePackedGuid(ByteWriter& w, std::uint64_t guid) {
    std::uint8_t mask = 0;
    for (int i = 0; i < 8; ++i) {
        if ((guid >> (8 * i)) & 0xFF) mask |= static_cast<std::uint8_t>(1u << i);
    }
    w.put(mask);
    for (int i = 0; i < 8; ++i) {
        if (mask & (1u << i)) w.put(static_cast<std::uint8_t>((guid >> (8 * i)) & 0xFF));
    }
}

void writeMovementInfo(ByteWriter& w, const MovementInfo& m) {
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
    if (m.flags & movement_flag::OnTransport) {
        const TransportInfo& t = m.transport.value_or(TransportInfo{});
        writePackedGuid(w, t.guid);
        w.put(t.offset.x);
        w.put(t.offset.y);
        w.put(t.offset.z);
        w.put(t.orientation);
        w.put(t.time);
        w.put(t.seat);
        if (t.time2) w.put(*t.time2);
    }
    if ((m.flags & (movement_flag::Swimming | movement_flag::Flying)) ||
        (m.flags2 & movement_flag::AlwaysAllowPitching2)) {
        w.put(m.pitch.value_or(0.0f));
    }
    w.put(m.fallTime);
    if (m.flags & movement_flag::Falling) {
        const MovementInfo::Jump& j = m.jump.value_or(MovementInfo::Jump{});
        w.put(j.zSpeed);
        w.put(j.cosAngle);
        w.put(j.sinAngle);
        w.put(j.xySpeed);
    }
    if (m.flags & movement_flag::SplineElevation) w.put(m.splineElevation.value_or(0.0f));
}

std::vector<std::uint8_t> buildMovePacket(std::uint64_t guid, const MovementInfo& movement) {
    ByteWriter w;
    writePackedGuid(w, guid);
    writeMovementInfo(w, movement);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildTeleportAck(std::uint64_t guid, std::uint32_t counter, std::uint32_t time) {
    ByteWriter w;
    writePackedGuid(w, guid);
    w.put(counter);
    w.put(time);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildSpeedChangeAck(std::uint64_t guid, std::uint32_t counter, const MovementInfo& movement,
                                              float speed) {
    ByteWriter w;
    writePackedGuid(w, guid);
    w.put(counter);
    writeMovementInfo(w, movement);
    w.put(speed);
    return std::move(w).data();
}

} // namespace ow::net