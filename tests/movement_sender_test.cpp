#include "test_env.hpp"

#include "ow/client/movement_sender.hpp"
#include "ow/net/movement.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace ow;
using client::MovementSender;
using client::MoverState;
namespace op = net::opcode;
namespace mf = net::movement_flag;

namespace {

struct Harness {
    MovementSender sender;
    std::vector<MovementSender::Packet> out;

    std::vector<MovementSender::Packet> step(const MoverState& s, std::uint32_t time) {
        out.clear();
        sender.update(s, time, out);
        return out;
    }
};

} // namespace

TEST_CASE("movement sender: start, heartbeat every 500 ms, stop") {
    Harness h;
    MoverState s;
    s.position = {.x = 1, .y = 2, .z = 3};
    CHECK(h.step(s, 1000).empty()); // the first state is the baseline
    CHECK(h.step(s, 1100).empty()); // standing still sends nothing

    s.forward = true;
    auto p = h.step(s, 1200);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_START_FORWARD);
    CHECK(p[0].movement.flags == mf::Forward);
    CHECK(p[0].movement.time == 1200);
    CHECK(p[0].movement.position.z == doctest::Approx(3.0f));

    CHECK(h.step(s, 1699).empty());
    p = h.step(s, 1700);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_HEARTBEAT);

    s.forward = false;
    p = h.step(s, 1750);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_STOP);
    CHECK(p[0].movement.flags == 0);
    CHECK(h.step(s, 3000).empty()); // no heartbeats while standing
}

TEST_CASE("movement sender: forward to backward is one packet; strafes and turns have their own") {
    Harness h;
    MoverState s;
    (void)h.step(s, 0);
    s.forward = true;
    CHECK(h.step(s, 10)[0].opcode == op::MSG_MOVE_START_FORWARD);
    s.forward = false;
    s.backward = true;
    auto p = h.step(s, 20);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_START_BACKWARD);
    CHECK(p[0].movement.flags == mf::Backward);

    s.strafeLeft = true;
    p = h.step(s, 30);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_START_STRAFE_LEFT);
    CHECK(p[0].movement.flags == (mf::Backward | mf::StrafeLeft));
    s.strafeLeft = false;
    CHECK(h.step(s, 40)[0].opcode == op::MSG_MOVE_STOP_STRAFE);

    s.turnRight = true;
    CHECK(h.step(s, 50)[0].opcode == op::MSG_MOVE_START_TURN_RIGHT);
    s.turnRight = false;
    CHECK(h.step(s, 60)[0].opcode == op::MSG_MOVE_STOP_TURN);

    s.walking = true;
    p = h.step(s, 70);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_SET_WALK_MODE);
    CHECK((p[0].movement.flags & mf::Walking) != 0);
}

// orig: 0x0071F2C0 from CMovement_FallMove's restart (T-0319); the original's after a knockback met the abbey's
// entrance (capture 2026-11-10-095148, 77.213 s): flags 0x7001, fall time 0, zSpeed 0, the momentum kept, and the next
// heartbeat 500 ms after it.
TEST_CASE("movement sender: a ceiling's fall restart sends CMSG_MOVE_FALL_RESET (T-0319)") {
    Harness h;
    MoverState s;
    s.forward = true;
    (void)h.step(s, 0);
    s.airborne = s.jumped = true;
    s.motionForward = true;
    s.takeoffSpeed = 7.0f;
    REQUIRE(h.step(s, 100).size() == 1); // MSG_MOVE_JUMP
    s.airTimeMs = 0;
    s.fallingFar = true;
    s.fallReset = true;
    s.launch = net::MovementInfo::Jump{.zSpeed = 0.0f, .cosAngle = 1.0f, .sinAngle = 0.0f, .xySpeed = 7.0f};
    auto p = h.step(s, 300);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::CMSG_MOVE_FALL_RESET);
    CHECK(p[0].movement.flags == (mf::Forward | mf::Falling | mf::FallingFar));
    CHECK(p[0].movement.fallTime == 0);
    REQUIRE(p[0].movement.jump.has_value());
    CHECK(p[0].movement.jump->zSpeed == 0.0f);
    CHECK(p[0].movement.jump->xySpeed == doctest::Approx(7.0f));
    s.fallReset = false;
    s.airTimeMs = 400;
    CHECK(h.step(s, 700).empty());
    p = h.step(s, 800);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_HEARTBEAT);
}

TEST_CASE("movement sender: a running jump and the landing") {
    Harness h;
    MoverState s;
    s.forward = true;
    s.orientation = 1.0f;
    (void)h.step(s, 0);

    s.airborne = s.jumped = true;
    s.motionForward = true; // the take-off's direction
    s.takeoffAngle = 1.0f;
    s.takeoffSpeed = 7.0f;
    auto p = h.step(s, 100);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_JUMP);
    CHECK(p[0].movement.flags == (mf::Forward | mf::Falling));
    CHECK(p[0].movement.fallTime == 0);
    REQUIRE(p[0].movement.jump.has_value());
    CHECK(p[0].movement.jump->zSpeed == doctest::Approx(-7.955547f));
    CHECK(p[0].movement.jump->cosAngle == doctest::Approx(std::cos(1.0f)));
    CHECK(p[0].movement.jump->sinAngle == doctest::Approx(std::sin(1.0f)));
    CHECK(p[0].movement.jump->xySpeed == doctest::Approx(7.0f));
    // The packet survives the wire format (fall time and jump block are present).
    CHECK(net::parseMove(net::buildMovePacket(0x10, p[0].movement)).has_value());

    s.airTimeMs = 400;
    CHECK(h.step(s, 500).empty());
    s.airTimeMs = 600;
    p = h.step(s, 700);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_HEARTBEAT);
    CHECK(p[0].movement.fallTime == 600);

    s.airborne = s.jumped = false;
    s.airTimeMs = 799;
    p = h.step(s, 800);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_FALL_LAND);
    CHECK(p[0].movement.flags == mf::Forward);
    // The landing and every packet after it carry the last fall's time (as the original does).
    CHECK(p[0].movement.fallTime == 799);
    CHECK_FALSE(p[0].movement.jump.has_value());
    p = h.step(s, 1300);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_HEARTBEAT);
    CHECK(p[0].movement.fallTime == 799);
}

TEST_CASE("movement sender: turning on the spot sends no heartbeats") {
    Harness h;
    MoverState s;
    (void)h.step(s, 0);
    s.turnLeft = true;
    CHECK(h.step(s, 10)[0].opcode == op::MSG_MOVE_START_TURN_LEFT);
    s.orientation = 3.0f; // the facing changes while turning; no SET_FACING either
    CHECK(h.step(s, 600).empty());
    CHECK(h.step(s, 900).empty());
    s.turnLeft = false;
    auto p = h.step(s, 950);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_STOP_TURN);
    CHECK(p[0].movement.orientation == doctest::Approx(3.0f));
}

TEST_CASE("movement sender: forward and jump on the same frame: START_FORWARD on the ground, then JUMP") {
    Harness h;
    MoverState s;
    s.airTimeMs = 812; // the previous fall
    (void)h.step(s, 0);
    s.forward = s.airborne = s.jumped = s.motionForward = true;
    s.airTimeMs = 0;
    auto p = h.step(s, 10);
    REQUIRE(p.size() == 2);
    CHECK(p[0].opcode == op::MSG_MOVE_START_FORWARD);
    CHECK(p[0].movement.flags == mf::Forward);
    CHECK(p[0].movement.fallTime == 812);
    CHECK(p[1].opcode == op::MSG_MOVE_JUMP);
    CHECK(p[1].movement.flags == (mf::Forward | mf::Falling));
    CHECK(p[1].movement.fallTime == 0);
}

TEST_CASE("movement sender: walking off a ledge sends nothing until the heartbeat or the landing") {
    // The original: START_BACKWARD, then FALL_LAND 265 ms later with nothing in between
    // (a capture of it backing off a small ledge in Northshire).
    Harness h;
    MoverState s;
    s.backward = true;
    (void)h.step(s, 0);
    s.airborne = s.motionBackward = true;
    CHECK(h.step(s, 50).empty());
    s.airTimeMs = 450;
    auto p = h.step(s, 500); // the heartbeat while falling carries Falling and a zero jump speed
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_HEARTBEAT);
    CHECK(p[0].movement.flags == (mf::Backward | mf::Falling));
    CHECK(ow::test::requireValue(p[0].movement.jump).zSpeed == 0.0f);
    s.airborne = false;
    CHECK(h.step(s, 600)[0].opcode == op::MSG_MOVE_FALL_LAND);
}

TEST_CASE("movement sender: mouse turns while standing send SET_FACING, throttled") {
    Harness h;
    MoverState s;
    (void)h.step(s, 0);
    s.orientation = 0.5f;
    auto p = h.step(s, 150);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_SET_FACING);
    CHECK(p[0].movement.orientation == doctest::Approx(0.5f));
    s.orientation = 0.6f;
    CHECK(h.step(s, 200).empty()); // within 100 ms of the last one
    CHECK(h.step(s, 250)[0].opcode == op::MSG_MOVE_SET_FACING);
    s.orientation = 0.6f + 0.01f; // below the threshold
    CHECK(h.step(s, 400).empty());
    // A full turn is no turn.
    s.orientation = 0.61f + 2.0f * std::numbers::pi_v<float>;
    CHECK(h.step(s, 600).empty());
}

TEST_CASE("movement sender: swimming has its own start and stop packets") {
    // T-0125: MSG_MOVE_START_SWIM (0x0CA) when the swim state flips, the Swimming flag with it, and
    // the vertical control as Ascending/Descending - the server reads the motion from the position
    // and the intent from the flags (AC's Object::UpdatePosition).
    Harness h;
    MoverState s;
    h.step(s, 0);

    MoverState swimming = s;
    swimming.swimming = true;
    swimming.rising = true;
    auto out = h.step(swimming, 100);
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_START_SWIM);
    CHECK((out.front().movement.flags & mf::Swimming) != 0);
    CHECK((out.front().movement.flags & mf::Ascending) != 0);

    // A steered swim pitch is MSG_MOVE_SET_PITCH with the pitch in the movement info (T-0237), at most every
    // 100 ms like the facing; no PitchUp/PitchDown flag, which are the pitch keys'.
    MoverState pitched = swimming;
    pitched.pitch = 0.4f;
    out = h.step(pitched, 200);
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_SET_PITCH);
    CHECK(out.front().movement.pitch == 0.4f);
    CHECK((out.front().movement.flags & (mf::PitchUp | mf::PitchDown)) == 0);
    pitched.pitch = 0.41f; // below the threshold
    CHECK(h.step(pitched, 300).empty());

    // Levelling is sent however small the step.
    MoverState level = pitched;
    level.pitch = 0.0f;
    out = h.step(level, 400);
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_SET_PITCH);
    CHECK(out.front().movement.pitch == 0.0f);

    // Sinking is a packet of its own, MSG_MOVE_START_DESCEND with Descending (the original in Lake Everstill,
    // capture 2026-11-02-204223 at 298.679 s: flags 0x00A00000; T-0203), and the heartbeats carry the flag.
    MoverState sinking = level;
    sinking.sinking = true;
    sinking.rising = false;
    out = h.step(sinking, 500);
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_START_DESCEND);
    CHECK((out.front().movement.flags & mf::Descending) != 0);
    out = h.step(sinking, 1000); // past the 500 ms heartbeat
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_HEARTBEAT);
    CHECK((out.front().movement.flags & mf::Descending) != 0);
    CHECK((out.front().movement.flags & mf::Ascending) == 0);

    // Leaving the water: STOP_SWIM, and nothing of the swim flags left on it.
    MoverState ashore = sinking;
    ashore.swimming = false;
    ashore.sinking = false;
    out = h.step(ashore, 1100);
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_STOP_SWIM);
    const auto left = out.front().movement.flags;
    CHECK((left & mf::Swimming) == 0);
    CHECK((left & mf::Ascending) == 0);
    CHECK((left & mf::Descending) == 0);
    CHECK((left & mf::PitchDown) == 0);
}

TEST_CASE("movement sender: the jump out of the water and the fall back in (T-0318)") {
    // The original in Lake Everstill (capture 2026-11-02-204223, 297.1 s to 306.2 s): MSG_MOVE_JUMP alone with
    // flags 0x1000 (no STOP_SWIM, no STOP_ASCEND), MSG_MOVE_START_SWIM alone on falling back in (no FALL_LAND), and
    // MSG_MOVE_STOP_ASCEND when the key that jumped is let go, though nothing ascends any more.
    Harness h;
    MoverState s;
    s.swimming = true;
    h.step(s, 0);
    MoverState rising = s;
    rising.rising = true;
    REQUIRE(h.step(rising, 100).front().opcode == op::MSG_MOVE_START_ASCEND);

    MoverState jumped = s;
    jumped.swimming = false;
    jumped.airborne = jumped.jumped = true;
    jumped.position.z = 54.48f;  // after the jump frame's move
    jumped.takeoff = s.position; // where it jumped
    jumped.takeoff->z = 54.33f;
    auto out = h.step(jumped, 200);
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_JUMP);
    CHECK(out.front().movement.flags == mf::Falling);
    CHECK(out.front().movement.position.z == 54.33f);

    MoverState back = s;
    back.airTimeMs = 908;
    out = h.step(back, 1100);
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_START_SWIM);
    CHECK(out.front().movement.flags == mf::Swimming);
    CHECK(out.front().movement.fallTime == 908);

    MoverState released = back;
    released.ascendReleased = true;
    out = h.step(released, 1600);
    REQUIRE(out.size() == 1);
    CHECK(out.front().opcode == op::MSG_MOVE_STOP_ASCEND);
    CHECK(out.front().movement.flags == mf::Swimming);
}

// The original's packets for keys changed in the air (captures/2026-10-21-185848.owpk, Owbot in Northshire;
// docs/protocol/movement.md "In the air"): the flags keep the take-off's direction, the key change is a
// pending bit, applied on landing.
TEST_CASE("movement sender: in the air, a released key is a pending stop and the motion goes on") {
    Harness h;
    MoverState s;
    s.forward = true;
    (void)h.step(s, 0);
    s.airborne = s.jumped = s.motionForward = true;
    s.takeoffSpeed = 7.0f;
    CHECK(h.step(s, 600)[0].opcode == op::MSG_MOVE_JUMP);
    s.forward = false; // scenario A: released 0.24 s into the jump
    auto p = h.step(s, 840);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_STOP);
    CHECK(p[0].movement.flags == (mf::Forward | mf::Falling | mf::PendingStop)); // 0x5001
    p = h.step(s, 1340);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_HEARTBEAT);
    CHECK(p[0].movement.flags == (mf::Forward | mf::Falling | mf::PendingStop));
    s.airborne = s.motionForward = false; // landed: the stop is applied
    p = h.step(s, 1430);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_FALL_LAND);
    CHECK(p[0].movement.flags == 0);

    // Scenario D: backward pressed while running forward in the air nets to nothing: also a pending stop.
    s = {};
    s.forward = true;
    (void)h.step(s, 2000);
    s.airborne = s.jumped = s.motionForward = true;
    (void)h.step(s, 2600);
    s.forward = false; // forward and backward held: the controller's axis nets them to neither
    p = h.step(s, 2840);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_STOP);
    CHECK(p[0].movement.flags == (mf::Forward | mf::Falling | mf::PendingStop));
}

TEST_CASE("movement sender: in the air, a new direction while moving is a pending start") {
    // Scenario C: strafe left pressed in a running jump: START_STRAFE_LEFT 0x41001, landing 0x5.
    Harness h;
    MoverState s;
    s.forward = true;
    (void)h.step(s, 0);
    s.airborne = s.jumped = s.motionForward = true;
    (void)h.step(s, 600);
    s.strafeLeft = true;
    auto p = h.step(s, 840);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_START_STRAFE_LEFT);
    CHECK(p[0].movement.flags == (mf::Forward | mf::Falling | mf::PendingStrafeLeft));
    s.airborne = s.motionForward = false;
    p = h.step(s, 1470);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_FALL_LAND);
    CHECK(p[0].movement.flags == (mf::Forward | mf::StrafeLeft));
}

TEST_CASE("movement sender: a standing jump's first key starts the motion at once") {
    // Scenario B: START_FORWARD 0x1001 with no pending bit; the controller makes the motion the key's.
    Harness h;
    MoverState s;
    (void)h.step(s, 0);
    s.airborne = s.jumped = true;
    (void)h.step(s, 10);
    s.forward = s.motionForward = true;
    s.takeoffSpeed = 2.5f;
    const auto p = h.step(s, 260);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_START_FORWARD);
    CHECK(p[0].movement.flags == (mf::Forward | mf::Falling));
    CHECK(ow::test::requireValue(p[0].movement.jump).xySpeed == doctest::Approx(2.5f));
}

TEST_CASE("movement sender: a long fall carries FallingFar") {
    // A fall 60 yards down after a teleport: heartbeats 0x3000 from 500 ms on, the landing 0x0.
    Harness h;
    MoverState s;
    (void)h.step(s, 0);
    s.airborne = s.fallingFar = true;
    s.airTimeMs = 500;
    auto p = h.step(s, 500);
    REQUIRE(p.size() == 1);
    CHECK(p[0].movement.flags == (mf::Falling | mf::FallingFar));
    s.airborne = s.fallingFar = false;
    p = h.step(s, 2489);
    REQUIRE(p.size() == 1);
    CHECK(p[0].movement.flags == 0);
}

TEST_CASE("movement sender: a turn starts from the facing before it") {
    Harness h;
    MoverState s;
    s.orientation = 1.0f;
    (void)h.step(s, 0);
    s.turnLeft = true;
    s.orientation = 1.3f; // this frame's turning
    auto p = h.step(s, 100);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_START_TURN_LEFT);
    CHECK(p[0].movement.orientation == doctest::Approx(1.0f));
    s.turnLeft = false;
    s.orientation = 2.0f;
    p = h.step(s, 600);
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_STOP_TURN);
    CHECK(p[0].movement.orientation == doctest::Approx(2.0f));
}

// Flying and the vertical packets, from the original (capture 2026-11-02-204223, T-0203): taking off sends
// CMSG_MOVE_SET_FLY then MSG_MOVE_START_ASCEND at once; a descend's start goes before a forward start, its stop
// (MSG_MOVE_STOP_ASCEND - there is no stop-descend) after the MSG_MOVE_STOP; hovering sends no heartbeats.
TEST_CASE("movement sender: flying takes off with SET_FLY, then ascends and descends in the original's order") {
    Harness h;
    MoverState s;
    h.step(s, 0);

    MoverState up = s;
    up.flying = true;
    up.rising = true;
    auto out = h.step(up, 100);
    REQUIRE(out.size() == 2);
    CHECK(out[0].opcode == op::CMSG_MOVE_SET_FLY);
    CHECK((out[0].movement.flags & (mf::Flying | mf::Ascending)) == mf::Flying); // 0x03000000, not yet ascending
    CHECK(out[1].opcode == op::MSG_MOVE_START_ASCEND);
    CHECK((out[1].movement.flags & (mf::Flying | mf::Ascending)) == (mf::Flying | mf::Ascending));

    MoverState hover = up;
    hover.rising = false;
    out = h.step(hover, 200);
    REQUIRE(out.size() == 1);
    CHECK(out[0].opcode == op::MSG_MOVE_STOP_ASCEND);
    CHECK((out[0].movement.flags & mf::Flying) != 0);
    CHECK(h.step(hover, 900).empty()); // hovering: no heartbeat
    CHECK(h.step(hover, 1500).empty());

    MoverState down = hover;
    down.sinking = true;
    down.forward = true;
    out = h.step(down, 1600);
    REQUIRE(out.size() == 2);
    CHECK(out[0].opcode == op::MSG_MOVE_START_DESCEND);
    CHECK((out[0].movement.flags & mf::Forward) == 0); // 0x03800000: the forward start comes next
    CHECK(out[1].opcode == op::MSG_MOVE_START_FORWARD);

    out = h.step(hover, 1700);
    REQUIRE(out.size() == 2);
    CHECK(out[0].opcode == op::MSG_MOVE_STOP);
    CHECK((out[0].movement.flags & mf::Descending) != 0); // 0x03800000: still descending
    CHECK(out[1].opcode == op::MSG_MOVE_STOP_ASCEND);
    CHECK((out[1].movement.flags & mf::Descending) == 0);
}

TEST_CASE("movement sender: swimming idle sends no heartbeats") {
    Harness h;
    MoverState s;
    s.swimming = true;
    h.step(s, 0);
    CHECK(h.step(s, 600).empty());
    CHECK(h.step(s, 1200).empty());
    MoverState rising = s;
    rising.rising = true;
    auto out = h.step(rising, 1300);
    REQUIRE(out.size() == 1);
    CHECK(out[0].opcode == op::MSG_MOVE_START_ASCEND);
    out = h.step(rising, 1900);
    REQUIRE(out.size() == 1);
    CHECK(out[0].opcode == op::MSG_MOVE_HEARTBEAT);
}
