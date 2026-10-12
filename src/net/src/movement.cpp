#include "ow/net/movement.hpp"

#include "ow/net/byte_buffer.hpp"

#include <algorithm>
#include <cmath>

namespace ow::net {

namespace opcode {

bool isMoveOpcode(std::uint32_t op) noexcept {
    switch (op) {
        case MSG_MOVE_START_FORWARD:
        case MSG_MOVE_START_BACKWARD:
        case MSG_MOVE_STOP:
        case MSG_MOVE_START_STRAFE_LEFT:
        case MSG_MOVE_START_STRAFE_RIGHT:
        case MSG_MOVE_STOP_STRAFE:
        case MSG_MOVE_JUMP:
        case MSG_MOVE_START_TURN_LEFT:
        case MSG_MOVE_START_TURN_RIGHT:
        case MSG_MOVE_STOP_TURN:
        case MSG_MOVE_START_PITCH_UP:
        case MSG_MOVE_START_PITCH_DOWN:
        case MSG_MOVE_STOP_PITCH:
        case MSG_MOVE_SET_RUN_MODE:
        case MSG_MOVE_SET_WALK_MODE:
        case MSG_MOVE_TELEPORT:
        case MSG_MOVE_FALL_LAND:
        case MSG_MOVE_START_SWIM:
            return true;
        default:
            return false;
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

std::expected<MonsterMovePacket, std::string> parseMonsterMove(std::span<const std::uint8_t> payload) {
    ByteReader r(payload);
    MonsterMovePacket out;
    out.guid = readPackedGuid(r);
    out.movement = readMovementInfo(r);
    for (auto& s : out.speeds) s = r.getOr<float>(0);
    if (out.movement.flags & movement_flag::SplineEnabled) out.spline = readSpline(r);
    if (!r.ok()) return std::unexpected("truncated monster move");
    if (r.remaining() != 0) return std::unexpected("trailing bytes after monster move");
    return out;
}

std::expected<std::uint64_t, std::string> parseDestroyObject(std::span<const std::uint8_t> payload) {
    ByteReader r(payload);
    const auto guid = readPackedGuid(r);
    if (!r.ok()) return std::unexpected("truncated destroy object");
    if (r.remaining() != 0) return std::unexpected("trailing bytes after destroy object");
    return guid;
}

// ---------------------------------------------------------------- interpolation

namespace {

float lerp(float a, float b, float t) { return a + (b - a) * t; }

Vec3 lerp(const Vec3& a, const Vec3& b, float t) { return Vec3{lerp(a.x, b.x, t), lerp(a.y, b.y, t), lerp(a.z, b.z, t)}; }

} // namespace

void MoveInterpolator::update(const MovePacket& move, std::uint32_t now) {
    m_prev = m_last;
    m_prevLocalMs = m_lastLocalMs;
    m_havePrev = m_updates > 0;
    m_last = TimedPosition{move.movement.position, move.movement.orientation, move.movement.time};
    m_lastLocalMs = now;
    ++m_updates;
}

void MoveInterpolator::reset() {
    m_last = {};
    m_prev = {};
    m_lastLocalMs = 0;
    m_prevLocalMs = 0;
    m_updates = 0;
    m_havePrev = false;
}

TimedPosition MoveInterpolator::at(std::uint32_t now) const {
    if (m_updates == 0) return {};

    if (!m_havePrev) return m_last;
    const std::int64_t span = static_cast<std::int64_t>(m_lastLocalMs) - m_prevLocalMs;
    // Two updates in the same millisecond give no interval to interpolate over.
    if (span <= 0) return m_last;

    // The two updates bracket [m_prevLocalMs, m_lastLocalMs]. Inside that window we interpolate;
    // outside it we hold the nearest one. Never extrapolate: a clock jump or a long gap would
    // otherwise put an object on the far side of the world.
    const std::int64_t since = static_cast<std::int64_t>(now) - m_lastLocalMs;
    if (since > 0) return m_last;
    if (since < -span) return m_prev;

    const float t = 1.0f + static_cast<float>(static_cast<double>(since) / static_cast<double>(span));
    TimedPosition out;
    out.position = lerp(m_prev.position, m_last.position, t);
    out.orientation = lerp(m_prev.orientation, m_last.orientation, t);
    out.serverTime = m_last.serverTime;
    return out;
}

// ---------------------------------------------------------------- builders

namespace {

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
        w.put(j.sinAngle);
        w.put(j.cosAngle);
        w.put(j.xySpeed);
    }
    if (m.flags & movement_flag::SplineElevation) w.put(m.splineElevation.value_or(0.0f));
}

} // namespace

std::vector<std::uint8_t> buildMovePacket(std::uint64_t guid, const MovementInfo& movement) {
    ByteWriter w;
    writePackedGuid(w, guid);
    writeMovementInfo(w, movement);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildHeartbeat(std::uint64_t guid, std::uint32_t clientTime,
                                         std::uint32_t serverTime) {
    ByteWriter w;
    writePackedGuid(w, guid);
    w.put(clientTime);
    w.put(serverTime);
    return std::move(w).data();
}

} // namespace ow::net