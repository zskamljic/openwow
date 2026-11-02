#include "ow/client/movement_sender.hpp"

#include "ow/net/movement.hpp"

#include <cmath>
#include <numbers>

namespace ow::client {

namespace {

int direction(bool positive, bool negative) { return positive ? 1 : negative ? -1 : 0; }

float angleDelta(float a, float b) {
    float d = std::remainder(a - b, 2.0f * std::numbers::pi_v<float>);
    return std::abs(d);
}

// In the air the flags carry the take-off's directions, and a key that differs from them is a pending
// bit (orig: start 0x00988A20 / 0x00988B00, stop 0x0098C8D0 and the strafe stop; captures in
// docs/protocol/movement.md). Released: a pending stop; another direction while moving: a pending start.
std::uint32_t pendingFlags(int keys, int motion, bool movingAtAll, std::uint32_t stop, std::uint32_t positive,
                           std::uint32_t negative) {
    if (keys == motion) return 0;
    if (keys == 0) return motion != 0 ? stop : 0;
    return movingAtAll ? (keys > 0 ? positive : negative) : 0;
}

} // namespace

net::MovementInfo MovementSender::movementInfo(const MoverState& s, std::uint32_t time) {
    using namespace net::movement_flag;
    net::MovementInfo m;
    const bool air = s.airborne;
    if (air ? s.motionForward : s.forward) m.flags |= Forward;
    if (air ? s.motionBackward : s.backward) m.flags |= Backward;
    if (air ? s.motionStrafeLeft : s.strafeLeft) m.flags |= StrafeLeft;
    if (air ? s.motionStrafeRight : s.strafeRight) m.flags |= StrafeRight;
    if (air) {
        const bool moving = (m.flags & MoveMask) != 0;
        m.flags |= pendingFlags(direction(s.forward, s.backward), direction(s.motionForward, s.motionBackward), moving,
                                PendingStop, PendingForward, PendingBackward);
        m.flags |=
            pendingFlags(direction(s.strafeLeft, s.strafeRight), direction(s.motionStrafeLeft, s.motionStrafeRight),
                         moving, PendingStrafeStop, PendingStrafeLeft, PendingStrafeRight);
        if (s.fallingFar) m.flags |= FallingFar;
    }
    if (s.turnLeft) m.flags |= TurnLeft;
    if (s.turnRight) m.flags |= TurnRight;
    if (s.walking) m.flags |= Walking;
    if (s.swimming) {
        m.flags |= Swimming;
    }
    // Vertical control while swimming: the server reads it from the flags, the position carries the
    // motion itself (AC's Object::UpdatePosition with MOVEMENTFLAG_SWIMMING).
    if (s.rising) m.flags |= Ascending;
    if (s.sinking) m.flags |= Descending;
    m.flags |= s.serverFlags; // what the server imposed: Root, CanFly, WaterWalking, Hover
    // orig CMovement_SetRoot 0x0098C4F0: a rooted mover carries no direction or turn keys.
    if ((m.flags & Root) != 0) {
        m.flags &= ~(MoveMask | TurnMask);
    }
    m.time = time;
    m.position = s.position;
    m.orientation = s.orientation;
    if (s.swimming) {
        m.pitch = s.pitch;
    }
    // The original keeps sending the last fall's duration after landing, until the next fall.
    m.fallTime = s.airTimeMs;
    if (s.airborne) {
        m.flags |= Falling;
        // orig: FUN_00988370 stores the jump speed; FUN_00987EF0 the (cos, sin) direction of motion.
        m.jump = net::MovementInfo::Jump{s.jumped ? kJumpZSpeed : 0.0f, std::cos(s.takeoffAngle),
                                         std::sin(s.takeoffAngle), s.takeoffSpeed};
    }
    return m;
}

void MovementSender::reset(const MoverState& state, std::uint32_t time) {
    m_last = state;
    m_haveLast = true;
    m_lastSend = m_lastFacingSend = time;
    m_sentOrientation = state.orientation;
    m_sentPitch = state.swimming ? state.pitch : 0.0f;
}

void MovementSender::update(const MoverState& s, std::uint32_t time, std::vector<Packet>& out) {
    using namespace net::opcode;
    if (!m_haveLast) {
        reset(s, time);
        return;
    }
    const MoverState& p = m_last;
    const std::size_t before = out.size();
    // Key changes on the frame of a take-off are sent before the jump, so they still describe the
    // mover on the ground (the original sends START_FORWARD without Falling, then MSG_MOVE_JUMP).
    MoverState grounded = s;
    if (!p.airborne && s.airborne) {
        grounded.airborne = grounded.jumped = false;
        grounded.airTimeMs = p.airTimeMs;
    }
    const auto emitAs = [&](std::uint32_t op, const MoverState& state) {
        out.push_back({op, movementInfo(state, time)});
        m_lastSend = time;
        m_sentOrientation = state.orientation;
        m_sentPitch = state.swimming ? state.pitch : 0.0f;
    };
    const auto emit = [&](std::uint32_t op) { emitAs(op, grounded); };

    if (p.airborne && !s.airborne) emit(MSG_MOVE_FALL_LAND);
    if (p.walking != s.walking) emit(s.walking ? MSG_MOVE_SET_WALK_MODE : MSG_MOVE_SET_RUN_MODE);
    if (const int d = direction(s.forward, s.backward); d != direction(p.forward, p.backward))
        emit(d > 0 ? MSG_MOVE_START_FORWARD : d < 0 ? MSG_MOVE_START_BACKWARD : MSG_MOVE_STOP);
    if (const int d = direction(s.strafeLeft, s.strafeRight); d != direction(p.strafeLeft, p.strafeRight))
        emit(d > 0 ? MSG_MOVE_START_STRAFE_LEFT : d < 0 ? MSG_MOVE_START_STRAFE_RIGHT : MSG_MOVE_STOP_STRAFE);
    if (const int d = direction(s.turnLeft, s.turnRight); d != direction(p.turnLeft, p.turnRight)) {
        // A start carries the facing the turn starts from (the original: START_TURN_LEFT at 334 degrees,
        // STOP_TURN at 41), not the one this frame's turning has already reached.
        MoverState turn = grounded;
        if (d != 0) turn.orientation = p.orientation;
        emitAs(d > 0 ? MSG_MOVE_START_TURN_LEFT : d < 0 ? MSG_MOVE_START_TURN_RIGHT : MSG_MOVE_STOP_TURN, turn);
    }
    // Walking off a ledge sends nothing until the next heartbeat or the landing (as the original).
    if (!p.airborne && s.airborne && s.jumped) emitAs(MSG_MOVE_JUMP, s);
    // Swimming has its own start/stop packets (0x0CA/0x0CB), sent as the state flips like every other direction.
    if (p.swimming != s.swimming) {
        emitAs(s.swimming ? MSG_MOVE_START_SWIM : MSG_MOVE_STOP_SWIM, s);
    }

    if (out.size() == before) {
        // Turning on the spot sends no heartbeats (only START_TURN and STOP_TURN), as the original.
        const bool turning = s.turnLeft || s.turnRight;
        // Swimming counts as moving even with no key held: the character drifts up and down at the
        // surface, and the server only learns the depth from the heartbeats.
        const bool moving = s.forward || s.backward || s.strafeLeft || s.strafeRight || s.airborne || s.swimming;
        if (!turning && angleDelta(s.orientation, m_sentOrientation) > kFacingThreshold &&
            time - m_lastFacingSend >= kFacingIntervalMs) {
            emitAs(MSG_MOVE_SET_FACING, s);
            m_lastFacingSend = time;
        } else if (s.swimming && s.pitch != m_sentPitch &&
                   (s.pitch == 0.0f || std::abs(s.pitch - m_sentPitch) > kFacingThreshold) &&
                   time - m_lastFacingSend >= kFacingIntervalMs) {
            // A steered swim pitch, sent as the facing is (the client's 0x006EE460 queues it; T-0237). Levelling
            // it is always sent, however small the step.
            emitAs(MSG_MOVE_SET_PITCH, s);
            m_lastFacingSend = time;
        } else if (moving && time - m_lastSend >= kHeartbeatMs) {
            emitAs(MSG_MOVE_HEARTBEAT, s);
        }
    }
    m_last = s;
}

} // namespace ow::client
