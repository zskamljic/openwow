#include "ow/client/movement_sender.hpp"

#include "ow/net/movement.hpp"

#include <cmath>
#include <numbers>

namespace ow::client {

namespace {

int direction(bool positive, bool negative) {
    if (positive) {
        return 1;
    }
    if (negative) {
        return -1;
    }
    return 0;
}

constexpr std::uint32_t flagIf(bool on, std::uint32_t flag) { return on ? flag : 0; }

std::uint32_t directionOpcode(int d, std::uint32_t positive, std::uint32_t negative, std::uint32_t stop) {
    if (d > 0) {
        return positive;
    }
    if (d < 0) {
        return negative;
    }
    return stop;
}

float angleDelta(float a, float b) {
    float const d = std::remainder(a - b, 2.0f * std::numbers::pi_v<float>);
    return std::abs(d);
}

// In the air the flags carry the take-off's directions, and a key that differs from them is a pending
// bit (orig: start 0x00988A20 / 0x00988B00, stop 0x0098C8D0 and the strafe stop; captures in
// docs/protocol/movement.md). Released: a pending stop; another direction while moving: a pending start.
std::uint32_t pendingFlags(int keys, int motion, bool movingAtAll, std::uint32_t stop, std::uint32_t positive,
                           std::uint32_t negative) {
    if (keys == motion) {
        return 0;
    }
    if (keys == 0) {
        return motion != 0 ? stop : 0;
    }
    if (!movingAtAll) {
        return 0;
    }
    return keys > 0 ? positive : negative;
}

} // namespace

net::MovementInfo MovementSender::movementInfo(const MoverState& s, std::uint32_t time) {
    using namespace net::movement_flag;
    net::MovementInfo m;
    const bool air = s.airborne;
    // In the air the flags say the motion the take-off carries on, on the ground the keys.
    if (air) {
        m.flags |= flagIf(s.motionForward, Forward) | flagIf(s.motionBackward, Backward) |
                   flagIf(s.motionStrafeLeft, StrafeLeft) | flagIf(s.motionStrafeRight, StrafeRight);
    } else {
        m.flags |= flagIf(s.forward, Forward) | flagIf(s.backward, Backward) | flagIf(s.strafeLeft, StrafeLeft) |
                   flagIf(s.strafeRight, StrafeRight);
    }
    if (air) {
        const bool moving = (m.flags & MoveMask) != 0;
        m.flags |= pendingFlags(direction(s.forward, s.backward), direction(s.motionForward, s.motionBackward), moving,
                                PendingStop, PendingForward, PendingBackward);
        m.flags |=
            pendingFlags(direction(s.strafeLeft, s.strafeRight), direction(s.motionStrafeLeft, s.motionStrafeRight),
                         moving, PendingStrafeStop, PendingStrafeLeft, PendingStrafeRight);
        if (s.fallingFar) {
            m.flags |= FallingFar;
        }
    }
    m.flags |= flagIf(s.turnLeft, TurnLeft) | flagIf(s.turnRight, TurnRight) | flagIf(s.walking, Walking) |
               flagIf(s.swimming, Swimming) | flagIf(s.flying, Flying);
    // Vertical control while swimming or flying: the flags say it, the position carries the motion itself (AC's
    // Object::UpdatePosition with MOVEMENTFLAG_SWIMMING).
    m.flags |= flagIf(s.rising, Ascending) | flagIf(s.sinking, Descending);
    m.flags |= s.serverFlags; // what the server imposed: Root, CanFly, WaterWalking, Hover
    m.flags2 |= s.serverFlags2;
    // orig CMovement_SetRoot 0x0098C4F0: a rooted mover carries no direction or turn keys.
    if ((m.flags & Root) != 0) {
        m.flags &= ~(MoveMask | TurnMask);
    }
    m.time = time;
    m.position = s.position;
    m.orientation = s.orientation;
    // orig FUN_00987140: OnTransport and the block come from the transport GUID alone (FUN_006E90E0 masks the flag
    // out of the CMovement's own flags first).
    if (s.transport) {
        m.flags |= OnTransport;
        m.transport = s.transport;
        if (s.transport->time2) {
            m.flags2 |= net::movement_flag::InterpolatedMovement2;
        }
    }
    if (s.swimming || s.flying) {
        m.pitch = s.pitch;
    }
    // The original keeps sending the last fall's duration after landing, until the next fall.
    m.fallTime = s.airTimeMs;
    if (s.airborne) {
        m.flags |= Falling;
        // orig: FUN_00988370 stores the jump speed; FUN_00987EF0 the (cos, sin) direction of motion.
        m.jump = net::MovementInfo::Jump{
            .zSpeed = s.jumped ? kJumpZSpeed : 0.0f,
            .cosAngle = std::cos(s.takeoffAngle),
            .sinAngle = std::sin(s.takeoffAngle),
            .xySpeed = s.takeoffSpeed,
        };
        // orig FUN_006E9FF0: a knockback's direction and speeds are stored as the packet gave them.
        if (s.jumped && s.launch) {
            m.jump = *s.launch;
        }
    }
    return m;
}

void MovementSender::sendJumpAndSwim(const MoverState& p, const MoverState& s, std::uint32_t time,
                                     std::vector<Packet>& out) {
    using namespace net::opcode;
    // Walking off a ledge sends nothing until the next heartbeat or the landing (as the original).
    // At the take-off position: the frame that starts our jump has moved us already (MoverState::takeoff). On a
    // transport the offset is the frame's end still.
    const bool jumped = !p.airborne && s.airborne && s.jumped;
    if (jumped) {
        MoverState jump = s;
        jump.position = s.takeoff.value_or(s.position);
        send(MSG_MOVE_JUMP, jump, time, out);
    }
    // Swimming has its own start/stop packets (0x0CA/0x0CB), sent as the state flips like every other direction.
    // The jump out of the water leaves it with MSG_MOVE_JUMP alone: its flags say Swimming is over.
    if (p.swimming != s.swimming && !(jumped && p.swimming)) {
        send(s.swimming ? MSG_MOVE_START_SWIM : MSG_MOVE_STOP_SWIM, s, time, out);
    }
}

void MovementSender::reset(const MoverState& state, std::uint32_t time) {
    m_last = state;
    m_haveLast = true;
    m_lastSend = m_lastFacingSend = time;
    m_sentOrientation = facing(state);
    m_sentPitch = state.swimming || state.flying ? state.pitch : 0.0f;
}

float MovementSender::facing(const MoverState& state) {
    return state.transport ? state.transport->orientation : state.orientation;
}

void MovementSender::send(std::uint32_t opcode, const MoverState& state, std::uint32_t time, std::vector<Packet>& out) {
    out.push_back({.opcode = opcode, .movement = movementInfo(state, time)});
    m_lastSend = time;
    m_sentOrientation = facing(state);
    m_sentPitch = state.swimming || state.flying ? state.pitch : 0.0f;
}

void MovementSender::sendKeyChanges(const MoverState& p, const MoverState& grounded, std::uint32_t time,
                                    std::vector<Packet>& out) {
    using namespace net::opcode;
    const MoverState& s = grounded; // the keys are this frame's: grounded differs only in the air and vertical flags
    if (const int d = direction(s.forward, s.backward); d != direction(p.forward, p.backward)) {
        send(directionOpcode(d, MSG_MOVE_START_FORWARD, MSG_MOVE_START_BACKWARD, MSG_MOVE_STOP), grounded, time, out);
    }
    if (const int d = direction(s.strafeLeft, s.strafeRight); d != direction(p.strafeLeft, p.strafeRight)) {
        send(directionOpcode(d, MSG_MOVE_START_STRAFE_LEFT, MSG_MOVE_START_STRAFE_RIGHT, MSG_MOVE_STOP_STRAFE),
             grounded, time, out);
    }
    if (const int d = direction(s.turnLeft, s.turnRight); d != direction(p.turnLeft, p.turnRight)) {
        // A start carries the facing the turn starts from (the original: START_TURN_LEFT at 334 degrees,
        // STOP_TURN at 41), not the one this frame's turning has already reached.
        MoverState turn = grounded;
        if (d != 0) {
            turn.orientation = p.orientation;
        }
        send(directionOpcode(d, MSG_MOVE_START_TURN_LEFT, MSG_MOVE_START_TURN_RIGHT, MSG_MOVE_STOP_TURN), turn, time,
             out);
    }
}

void MovementSender::sendUnchanged(const MoverState& s, std::uint32_t time, std::vector<Packet>& out) {
    using namespace net::opcode;
    // Turning on the spot sends no heartbeats (only START_TURN and STOP_TURN), as the original.
    const bool turning = s.turnLeft || s.turnRight;
    // Rising and sinking move us; swimming or flying with no key held does not: the original sends no
    // heartbeat idle in the water, at the surface or under it, nor hovering in the air (T-0203).
    const bool moving = s.forward || s.backward || s.strafeLeft || s.strafeRight || s.airborne || s.rising || s.sinking;
    if (!turning && angleDelta(facing(s), m_sentOrientation) > kFacingThreshold &&
        time - m_lastFacingSend >= kFacingIntervalMs) {
        send(MSG_MOVE_SET_FACING, s, time, out);
        m_lastFacingSend = time;
    } else if ((s.swimming || s.flying) && s.pitch != m_sentPitch &&
               (s.pitch == 0.0f || std::abs(s.pitch - m_sentPitch) > kFacingThreshold) &&
               time - m_lastFacingSend >= kFacingIntervalMs) {
        // A steered swim pitch, sent as the facing is (the client's 0x006EE460 queues it; T-0237). Levelling
        // it is always sent, however small the step.
        send(MSG_MOVE_SET_PITCH, s, time, out);
        m_lastFacingSend = time;
    } else if (moving && time - m_lastSend >= kHeartbeatMs) {
        send(MSG_MOVE_HEARTBEAT, s, time, out);
    }
}

void MovementSender::sendVerticalStart(const MoverState& p, const MoverState& s, int vertical, std::uint32_t time,
                                       std::vector<Packet>& out) {
    using namespace net::opcode;
    MoverState start = s;
    start.forward = p.forward;
    start.backward = p.backward;
    start.strafeLeft = p.strafeLeft;
    start.strafeRight = p.strafeRight;
    send(vertical > 0 ? MSG_MOVE_START_ASCEND : MSG_MOVE_START_DESCEND, start, time, out);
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

    // Falling into the water ends the fall with MSG_MOVE_START_SWIM alone (below), no FALL_LAND (the original's
    // fall back after its jump out of the water, capture 2026-11-02-204223).
    if (p.airborne && !s.airborne && !s.swimming) {
        send(MSG_MOVE_FALL_LAND, grounded, time, out);
    }
    if (p.walking != s.walking) {
        send(s.walking ? MSG_MOVE_SET_WALK_MODE : MSG_MOVE_SET_RUN_MODE, grounded, time, out);
    }
    // Taking off (T-0203): CMSG_MOVE_SET_FLY first, with Flying but not yet the ascend, then the ascend.
    if (!p.flying && s.flying) {
        MoverState takeoff = s;
        takeoff.rising = takeoff.sinking = false;
        send(CMSG_MOVE_SET_FLY, takeoff, time, out);
    }
    // Up and down while swimming or flying (the original, T-0203): a start goes before the horizontal keys' packets,
    // a stop after them, and the descend's stop is MSG_MOVE_STOP_ASCEND too (there is no stop-descend opcode). Only
    // within one medium, and at take-off: entering the water the original sends just MSG_MOVE_START_SWIM, and
    // leaving it with a jump just MSG_MOVE_JUMP; the flags carry the rest.
    const int vertical = direction(s.rising, s.sinking);
    const bool sameMedium = (p.swimming && s.swimming) || s.flying;
    const bool verticalChanged = sameMedium && vertical != direction(p.rising, p.sinking);
    // Each packet says the state as it stands at its step (the original's START_DESCEND has no Forward yet, its STOP
    // still has Descending).
    if (verticalChanged && vertical != 0) {
        sendVerticalStart(p, s, vertical, time, out);
    } else if (verticalChanged) {
        grounded.rising = p.rising;
        grounded.sinking = p.sinking;
    }
    sendKeyChanges(p, grounded, time, out);
    if ((verticalChanged && vertical == 0) || (s.ascendReleased && (s.swimming || s.flying))) {
        send(MSG_MOVE_STOP_ASCEND, s, time, out);
    }
    sendJumpAndSwim(p, s, time, out);
    // orig: 0x0071F2C0 sends it only when the last movement packet built had Falling (CGUnit_C_BuildMovePacket
    // 0x0071EF80 keeps that in +0xA30 & 0x80). The restart needs a rising jump, and each of ours has told the server
    // already (MSG_MOVE_JUMP, the knockback's ack, the jump out of the water), so the test always passes here. It
    // stands for a packet like any other: the next heartbeat is 500 ms after it (capture 2026-11-10-095148, 77.21 s
    // then 77.71 s).
    if (s.fallReset && s.airborne) {
        send(CMSG_MOVE_FALL_RESET, s, time, out);
    }
    if (out.size() == before) {
        sendUnchanged(s, time, out);
    }
    m_last = s;
}

} // namespace ow::client
