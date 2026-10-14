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
    s.position = {1, 2, 3};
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

TEST_CASE("movement sender: a running jump and the landing") {
    Harness h;
    MoverState s;
    s.forward = true;
    s.orientation = 1.0f;
    (void)h.step(s, 0);

    s.airborne = s.jumped = true;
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
    s.forward = s.airborne = s.jumped = true;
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
    s.airborne = true;
    CHECK(h.step(s, 50).empty());
    s.airTimeMs = 450;
    auto p = h.step(s, 500); // the heartbeat while falling carries Falling and a zero jump speed
    REQUIRE(p.size() == 1);
    CHECK(p[0].opcode == op::MSG_MOVE_HEARTBEAT);
    CHECK(p[0].movement.flags == (mf::Backward | mf::Falling));
    CHECK(p[0].movement.jump->zSpeed == 0.0f);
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
