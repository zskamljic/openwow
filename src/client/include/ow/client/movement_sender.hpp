#pragma once

// Turns our own mover's state into the MSG_MOVE_* stream the server expects: a start/stop packet
// whenever a direction key, the walk toggle or the jump state changes, MSG_MOVE_SET_FACING for
// mouse turns, MSG_MOVE_SET_PITCH for a swimmer's steered pitch, and a heartbeat kHeartbeatMs after the last packet
// while moving or falling (not while only turning). Matches the original client's stream packet for packet in a capture
// of it walking, jumping, strafing and turning (docs/protocol/movement.md). Original counterpart: CMovement / the
// active mover's send path (docs/protocol/movement.md).

#include "ow/net/update_object.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace ow::client {

// The MovementInfo flags the server imposes on our mover (VehicleState::moverFlags).
inline constexpr std::uint32_t kServerMoverFlags = net::movement_flag::Root | net::movement_flag::PendingRoot |
                                                   net::movement_flag::CanFly | net::movement_flag::WaterWalking |
                                                   net::movement_flag::Hover;

// Our mover in network terms (filled from world::MoveState by the app).
struct MoverState {
    net::Vec3 position;
    float orientation = 0;
    bool forward = false, backward = false, strafeLeft = false, strafeRight = false;
    bool turnLeft = false, turnRight = false;
    bool walking = false;
    bool airborne = false; // jumping or falling
    // Swimming (T-0125): the swim state itself (its own start/stop packet), the vertical control, which the
    // movement info carries as Ascending/Descending, and the swim pitch (radians, positive up; T-0237).
    bool swimming = false, swimBackward = false;
    // Flying (T-0203): taking off sends CMSG_MOVE_SET_FLY; `rising`/`sinking` are its ascend and descend too, and
    // the pitch rides along as it does swimming.
    bool flying = false;
    bool rising = false, sinking = false;
    bool ascendReleased = false; // the ascend key let go while not ascending: MSG_MOVE_STOP_ASCEND alone
    bool fallReset = false;      // a rising jump met a ceiling this frame: CMSG_MOVE_FALL_RESET (world::MoveState)
    float pitch = 0;
    bool jumped = false; // the airborne phase started with a jump
    // Where our jump began: MSG_MOVE_JUMP's position (world::MoveState::takeoffPosition).
    std::optional<net::Vec3> takeoff;
    std::uint32_t airTimeMs = 0; // the current fall, or the last one after landing (sent as fallTime)
    float takeoffAngle = 0;      // direction of horizontal motion at take-off
    float takeoffSpeed = 0;      // horizontal speed at take-off (0 for a standing jump)
    // A knockback's jump block (SMSG_MOVE_KNOCK_BACK) as the server sent it, which every packet of that jump
    // carries; empty for our own jump (MovementSender::kJumpZSpeed and the take-off above).
    std::optional<net::MovementInfo::Jump> launch;
    // In the air, the directions that move us (the take-off's), which the flags carry instead of the
    // keys; key changes against them are sent as pending bits (movementInfo).
    bool motionForward = false, motionBackward = false, motionStrafeLeft = false, motionStrafeRight = false;
    bool fallingFar = false; // MovementFlag 0x2000 (world::MoveState::fallingFar)
    // Flags the server imposed on our mover (VehicleState::moverFlags): Root, CanFly, WaterWalking, Hover.
    // Merged into every MovementInfo we send, whatever the app's own state says.
    std::uint32_t serverFlags = 0;
    // MovementFlags2 the mover carries from its server state (a vehicle's NoJumping 0x2 and the like, from its create
    // block; docs/re/vehicles.md). Merged into every MovementInfo we send.
    std::uint16_t serverFlags2 = 0;
    // On a transport (T-0358): its block, which sets OnTransport (orig FUN_00987140); `position` and `orientation`
    // stay the world's. Facing changes are judged by the facing on the transport (the client's CMovement +0x20).
    std::optional<net::TransportInfo> transport;
};

class MovementSender {
public:
    static constexpr std::uint32_t kHeartbeatMs = 500;
    static constexpr std::uint32_t kFacingIntervalMs = 100;
    static constexpr float kFacingThreshold = 0.02f; // radians, also for the swim pitch
    // The client's jump speed, stored negative (downward is positive): float at 0x00AA33DC,
    // used by the jump start FUN_009883F0.
    static constexpr float kJumpZSpeed = -7.955547f;

    struct Packet {
        std::uint32_t opcode = 0;
        net::MovementInfo movement;
    };

    // Appends this frame's packets to `out` (in send order). `time` is the client clock in ms.
    void update(const MoverState& state, std::uint32_t time, std::vector<Packet>& out);

    // The MovementInfo for `state` at `time` (also used for acks).
    [[nodiscard]] static net::MovementInfo movementInfo(const MoverState& state, std::uint32_t time);

    // Forget the previous state (after a teleport): the next update sends nothing for the jump.
    void reset(const MoverState& state, std::uint32_t time);

private:
    // update()'s parts: one packet with `state` (and what was sent noted), the forward/strafe/turn key changes, and
    // the packets of a frame with no change (facing, pitch, heartbeat).
    void send(std::uint32_t opcode, const MoverState& state, std::uint32_t time, std::vector<Packet>& out);
    void sendKeyChanges(const MoverState& p, const MoverState& grounded, std::uint32_t time, std::vector<Packet>& out);
    void sendUnchanged(const MoverState& s, std::uint32_t time, std::vector<Packet>& out);
    void sendJumpAndSwim(const MoverState& p, const MoverState& s, std::uint32_t time, std::vector<Packet>& out);
    // MSG_MOVE_START_ASCEND or _DESCEND, with the horizontal keys as they were before this frame's changes.
    void sendVerticalStart(const MoverState& p, const MoverState& s, int vertical, std::uint32_t time,
                           std::vector<Packet>& out);
    // The facing a change is judged by: on a transport the one in its frame, else the world's.
    [[nodiscard]] static float facing(const MoverState& state);

    MoverState m_last;
    bool m_haveLast = false;
    std::uint32_t m_lastSend = 0;
    std::uint32_t m_lastFacingSend = 0;
    float m_sentOrientation = 0; // facing()
    float m_sentPitch = 0;       // the swim pitch the last packet carried
};

} // namespace ow::client
