#include "test_env.hpp"

#include "ow/object/object_manager.hpp"

#include "ow/net/movement.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>

// Pins the dead reckoning and the monster-move splines the client draws every other unit from:
// Object::applyMonsterMove, Object::estimate and ObjectManager::applyMove/applyMonsterMove. All
// inputs are built straight from the net structs (net::MovementInfo / net::MonsterMove), the way
// the parsers produce them.
//
// Speeds are the client defaults (ow/net/move_speeds.hpp): walk 2.5, run 7.0, runBack 4.5,
// swim 4.722222, swimBack 2.5, turnRate pi.

using namespace ow::object;

namespace {

constexpr std::uint64_t kUnit = 0x0000000000000007;
constexpr float kRightAngle = std::numbers::pi_v<float> / 2; // facing +y

// A heartbeat heard moving at the given flags.
ow::net::MovementInfo heartbeat(float orientation = 0.0f, float x = 0.0f, float y = 0.0f, float z = 0.0f,
                                std::uint32_t flags = ow::net::movement_flag::Forward) {
    ow::net::MovementInfo movement;
    movement.flags = flags;
    movement.position = {.x = x, .y = y, .z = z};
    movement.orientation = orientation;
    return movement;
}

// A two-point straight-line monster move: from (0, 0, 0) to (dx, dy, dz) over `duration` ms, with
// the facing variant of `type` attached (spot coordinates / target guid are invented).
ow::net::MonsterMove straightMove(float dx, float dy, float dz, std::uint32_t duration,
                                  ow::net::MonsterMoveType type = ow::net::MonsterMoveType::Normal) {
    ow::net::MonsterMove move;
    move.guid = kUnit;
    move.type = type;
    move.duration = duration;
    move.facingSpot = {.x = dx, .y = dy, .z = dz};
    move.facingTarget = 1;
    move.path = {{.x = 0.0f, .y = 0.0f, .z = 0.0f}, {.x = dx, .y = dy, .z = dz}};
    return move;
}

} // namespace

TEST_CASE("object: f32 reads a stored float bit pattern and bounds-checks the index") {
    Object unit(kUnit, ow::net::ObjectTypeId::Unit);

    float pi = std::numbers::pi_v<float>;
    std::uint32_t bits = 0;
    static_assert(sizeof bits == sizeof pi);
    std::memcpy(&bits, &pi, sizeof bits);
    unit.applyValues({{10, bits}});
    CHECK(unit.f32(10) == pi);
    CHECK(unit.f32(11) == 0.0f); // untouched field reads 0
    CHECK(unit.valuesVersion() == 1);

    // Beyond the unit's field count: dropped with a warning, but the version bumps anyway.
    unit.applyValues({{0xFFFF, 42}});
    CHECK(unit.f32(0xFFFF) == 0.0f);
    CHECK(unit.valuesVersion() == 2);
}

TEST_CASE("object: dead reckoning moves a forward heartbeat at run speed x elapsed time") {
    Object unit(kUnit, ow::net::ObjectTypeId::Unit); // run 7.0 from the defaults

    unit.applyMovement(heartbeat(/*orientation*/ 0.0f, /*x*/ 100.0f, /*y*/ 200.0f, /*z*/ 30.0f), 1000);
    CHECK(unit.estimate(1000).position.x == doctest::Approx(100.0f)); // nothing elapsed yet: not moving

    auto const half = unit.estimate(1500); // 7.0 * 0.5 s
    CHECK(half.position.x == doctest::Approx(103.5f));
    CHECK(half.position.y == doctest::Approx(200.0f));
    CHECK(half.position.z == doctest::Approx(30.0f));
    CHECK(half.moving);
    CHECK(!half.backward);
    CHECK(!half.walking);

    // The extrapolation caps at kMaxExtrapolationMs (2 s): a packet lost for a minute must not
    // let the unit wander beyond that in one stride.
    CHECK(unit.estimate(1000 + Object::kMaxExtrapolationMs).position.x == doctest::Approx(114.0f));
    CHECK(unit.estimate(1000 + 60 * 1000).position.x == doctest::Approx(114.0f));
}

TEST_CASE("object: backward, strafe and swimming pick the right speed field") {
    SUBCASE("backward walks back at runBack") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        unit.applyMovement(heartbeat(0.0f, 0.0f, 0.0f, 0.0f, ow::net::movement_flag::Backward), 1000);
        auto const e = unit.estimate(2000); // 4.5 * 1 s, opposite the facing
        CHECK(e.position.x == doctest::Approx(-4.5f));
        CHECK(e.backward);
    }

    SUBCASE("strafe left is +y along the facing, normalized diagonal motion") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        unit.applyMovement(
            heartbeat(0.0f, 0.0f, 0.0f, 0.0f, ow::net::movement_flag::Forward | ow::net::movement_flag::StrafeLeft),
            1000);
        auto const e = unit.estimate(2000); // forward and strafe normalized so the pace is run 7.0
        CHECK(e.position.x == doctest::Approx(7.0f / std::sqrt(2.0f)));
        CHECK(e.position.y == doctest::Approx(7.0f / std::sqrt(2.0f)));
    }

    SUBCASE("swimming is the swim speed") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        unit.applyMovement(
            heartbeat(0.0f, 0.0f, 0.0f, 0.0f, ow::net::movement_flag::Forward | ow::net::movement_flag::Swimming),
            1000);
        CHECK(unit.estimate(2000).position.x == doctest::Approx(4.722222f));
    }

    SUBCASE("walking is the walk speed") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        unit.applyMovement(
            heartbeat(0.0f, 0.0f, 0.0f, 0.0f, ow::net::movement_flag::Forward | ow::net::movement_flag::Walking), 1000);
        auto const e = unit.estimate(2000);
        CHECK(e.walking);
        CHECK(e.position.x == doctest::Approx(2.5f)); // 2.5 * 1 s
    }
}

TEST_CASE("object: turning turns in place; moving while turning starts from the arrival facing") {
    Object unit(kUnit, ow::net::ObjectTypeId::Unit); // turnRate pi

    unit.applyMovement(heartbeat(/*orientation*/ 0.0f, 0.0f, 0.0f, 0.0f, ow::net::movement_flag::TurnLeft), 1000);
    auto e = unit.estimate(1000 + 500); // pi * 0.5 s
    CHECK(e.orientation == doctest::Approx(kRightAngle).epsilon(0.001f));
    CHECK(!e.moving);

    // The comment in estimate() says the curve is ignored: the direction is the facing the packet
    // arrived with, while the orientation keeps turning. One second turns a right angle back
    // (pi e 3.141594 in the defaults) while the position walks 7 yards along +x.
    unit.applyMovement(
        heartbeat(0.0f, 0.0f, 0.0f, 0.0f, ow::net::movement_flag::Forward | ow::net::movement_flag::TurnLeft), 1000);
    e = unit.estimate(2000);
    CHECK(e.position.x == doctest::Approx(7.0f));
    CHECK(e.position.y == doctest::Approx(0.0f));
    CHECK(e.orientation == doctest::Approx(3.141594f).epsilon(0.001f));
}

TEST_CASE("object: a stop heartbeat freezes, a root stops the motion but keeps the facing") {
    SUBCASE("a stop packet (a heartbeat with no movement flags)") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        unit.applyMovement(heartbeat(0.0f, 10.0f, 20.0f, 5.0f), 1000);    // was moving
        unit.applyMovement(heartbeat(0.0f, 13.5f, 20.0f, 5.0f, 0), 1500); // and now stands
        auto const e = unit.estimate(10 * 1000);
        CHECK(e.position.x == doctest::Approx(13.5f));
        CHECK(!e.moving);
    }

    SUBCASE("a root") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        unit.applyMovement(
            heartbeat(0.5f, 10.0f, 20.0f, 5.0f, ow::net::movement_flag::Forward | ow::net::movement_flag::Root), 1000);
        auto const e = unit.estimate(2000);
        CHECK(e.position.x == doctest::Approx(10.0f));
        CHECK(!e.moving);
    }
}

TEST_CASE("object: the heartbeat's own timestamp is ignored; our clock is when it arrived") {
    Object unit(kUnit, ow::net::ObjectTypeId::Unit);
    auto movement = heartbeat(0.0f, 100.0f, 200.0f, 30.0f);
    movement.time = 10 * 60 * 1000; // the sender's stamp, nowhere near our clock
    unit.applyMovement(movement, 1000);
    // 0.1 s after the arrival, not after 10 minutes of the sender's time.
    CHECK(unit.estimate(1100).position.x == doctest::Approx(100.0f + 0.7f));

    // A clock behind the arrival is no time at all (it used to wrap in the unsigned subtraction and
    // stride the full 2 s cap forward; review of T-0171).
    CHECK(unit.estimate(500).position.x == doctest::Approx(100.0f));
}

TEST_CASE("object: a monster move follows its points in order and stops at the end") {
    Object unit(kUnit, ow::net::ObjectTypeId::Unit);
    ow::net::MonsterMove move;
    move.guid = kUnit;
    move.start = {.x = 0.0f, .y = 0.0f, .z = 0.0f};
    move.duration = 10 * 1000;
    move.path = {
        move.start,
        {.x = 30.0f, .y = 0.0f, .z = 0.0f},
        {.x = 30.0f, .y = 40.0f, .z = 0.0f},
    }; // an L shape, 70 yards

    unit.applyMonsterMove(move, 1000);

    auto const atStart = unit.estimate(1000);
    CHECK(atStart.position.x == doctest::Approx(0.0f));
    CHECK(atStart.position.y == doctest::Approx(0.0f));
    CHECK(atStart.moving);                               // the spline is under way from the first frame
    CHECK(atStart.orientation == doctest::Approx(0.0f)); // heading down the first leg (+x)

    // Halfway along (35 of 70 yards): the first leg (30 yards) is done, 5 yards into the second.
    auto const half = unit.estimate(1000 + 5000);
    CHECK(half.position.x == doctest::Approx(30.0f));
    CHECK(half.position.y == doctest::Approx(5.0f));
    CHECK(half.moving);
    CHECK(half.orientation == doctest::Approx(kRightAngle).epsilon(0.001f)); // the second leg runs +y

    // Past the duration: parked at the end, facing the last leg, no longer moving.
    auto const done = unit.estimate(1000 + 12 * 1000);
    CHECK(done.position.x == doctest::Approx(30.0f));
    CHECK(done.position.y == doctest::Approx(40.0f));
    CHECK(!done.moving);
    CHECK(done.orientation == doctest::Approx(kRightAngle).epsilon(0.001f));

    // A clock before the move's arrival is its start, not its end (it used to wrap to a huge elapsed).
    CHECK(unit.estimate(500).position.x == doctest::Approx(0.0f));
    CHECK(unit.estimate(500).position.y == doctest::Approx(0.0f));
}

TEST_CASE("object: a slow spline means the walking animation, a flying one never does") {
    SUBCASE("2.1 yards over 1 s is under 0.6 * run: walking") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        unit.applyMonsterMove(straightMove(2.1f, 0.0f, 0.0f, 1000), 0);
        CHECK(unit.estimate(100).walking);
    }

    SUBCASE("7 yards over 1 s is run pace: running") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        unit.applyMonsterMove(straightMove(7.0f, 0.0f, 0.0f, 1000), 0);
        CHECK(!unit.estimate(100).walking);
    }

    SUBCASE("flying never walks, however slow") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        auto move = straightMove(1.0f, 0.0f, 0.0f, 1000); // slow, but in the air
        move.flags = ow::net::spline_flag::Flying;
        unit.applyMonsterMove(move, 0);
        CHECK(!unit.estimate(100).walking);
        CHECK(unit.estimate(100).moving);
    }
}

TEST_CASE("object: facing angle, spot and target pin the orientation as the server says") {
    SUBCASE("facing angle: applied at once, and once the path is done again") {
        Object unit(kUnit, ow::net::ObjectTypeId::Unit);
        auto move = straightMove(10.0f, 0.0f, 0.0f, 1000, ow::net::MonsterMoveType::FacingAngle);
        move.facingAngle = 1.0f;
        unit.applyMonsterMove(move, 0);
        CHECK(unit.orientation() == doctest::Approx(1.0f));                              // set immediately on apply
        CHECK(unit.estimate(100).orientation == doctest::Approx(0.0f).epsilon(0.0001f)); // mid-flight: travel direction
        CHECK(unit.estimate(2000).orientation == doctest::Approx(1.0f));                 // done: the server's angle
    }

    SUBCASE("facing spot and facing target leave the orientation to the travel direction") {
        const auto types = {ow::net::MonsterMoveType::FacingSpot, ow::net::MonsterMoveType::FacingTarget};
        for (const auto type : types) {
            Object unit(kUnit, ow::net::ObjectTypeId::Unit);
            // Second segment along +y, so travel facing is 0 then one right angle.
            ow::net::MonsterMove move;
            move.guid = kUnit;
            move.type = type;
            move.duration = 1000;
            move.path = {
                {.x = 0.0f, .y = 0.0f, .z = 0.0f},
                {.x = 10.0f, .y = 0.0f, .z = 0.0f},
                {.x = 10.0f, .y = 10.0f, .z = 0.0f},
            };
            unit.applyMonsterMove(move, 0);
            // Neither the spot nor the target guid steers our estimate; the original client turns
            // the model toward it once the move is done - we face the travel direction. Pinned
            // as-is.
            CHECK(unit.estimate(2000).orientation == doctest::Approx(kRightAngle).epsilon(0.001f));
        }
    }
}

TEST_CASE("object: a newer monster move replaces the one under way") {
    Object unit(kUnit, ow::net::ObjectTypeId::Unit);
    unit.applyMonsterMove(straightMove(70.0f, 0.0f, 0.0f, 10 * 1000), 0);
    CHECK(unit.estimate(1000).position.x == doctest::Approx(7.0f));

    // The server reroutes the unit mid-path: position snaps to the new start, the old spline dies.
    auto second = straightMove(10.0f, 0.0f, 0.0f, 1000);
    second.start = {.x = 50.0f, .y = 0.0f, .z = 0.0f};
    second.path = {second.start, {.x = 60.0f, .y = 0.0f, .z = 0.0f}};
    unit.applyMonsterMove(second, 10 * 1000);

    CHECK(unit.estimate(10 * 1000).position.x == doctest::Approx(50.0f));        // at the new start
    CHECK(unit.estimate(10 * 1000 + 500).position.x == doctest::Approx(55.0f));  // 500 ms into it
    CHECK(unit.estimate(10 * 1000 + 2000).position.x == doctest::Approx(60.0f)); // finished
}

TEST_CASE("object: a stop monster move cancels the spline") {
    Object unit(kUnit, ow::net::ObjectTypeId::Unit);
    unit.applyMonsterMove(straightMove(70.0f, 0.0f, 0.0f, 10 * 1000), 0);

    ow::net::MonsterMove stop;
    stop.guid = kUnit;
    stop.start = {.x = 5.0f, .y = 5.0f, .z = 0.0f};
    stop.type = ow::net::MonsterMoveType::Stop;
    unit.applyMonsterMove(stop, 1000);

    auto const e = unit.estimate(10 * 1000);
    CHECK(e.position.x == doctest::Approx(5.0f));
    CHECK(e.position.y == doctest::Approx(5.0f));
    CHECK(!e.moving);
    CHECK(e.orientation == doctest::Approx(0.0f)); // the travel direction no longer applies
}

TEST_CASE("object: a heartbeat replaces the monster move and takes over the dead reckoning") {
    Object unit(kUnit, ow::net::ObjectTypeId::Unit);
    unit.applyMonsterMove(straightMove(70.0f, 0.0f, 0.0f, 10 * 1000), 0);

    // Whatever interrupted the spline (say the server forced a position): from then on the unit
    // dead-reckons from the heartbeat.
    unit.applyMovement(heartbeat(0.0f, 3.0f, 0.0f, 0.0f), 2000);
    CHECK(unit.estimate(3000).position.x == doctest::Approx(10.0f)); // 3 + 7 * 1 s
}

TEST_CASE("manager: applyMove and applyMonsterMove land on objects the manager created") {
    ow::net::UpdateBlock create;
    create.type = ow::net::UpdateType::CreateObject2;
    create.guid = kUnit;
    create.objectType = ow::net::ObjectTypeId::Unit;
    ObjectManager manager;
    manager.apply(create);

    CHECK(manager.applyMove(kUnit, heartbeat(0.0f, 100.0f, 0.0f, 0.0f), 0));
    CHECK(manager.find(kUnit)->estimate(500).position.x == doctest::Approx(103.5f));

    CHECK(manager.applyMonsterMove(straightMove(21.0f, 0.0f, 0.0f, 1000), 1000));
    CHECK(manager.find(kUnit)->estimate(1500).position.x == doctest::Approx(10.5f));
    CHECK(manager.stats().moved == 2);
    CHECK(manager.stats().unknownGuid == 0);

    // Unknown guids count as unknown, not as moves.
    ow::net::MonsterMove ghost = straightMove(21.0f, 0.0f, 0.0f, 1000);
    ghost.guid = 0xDEAD;
    CHECK(!manager.applyMonsterMove(ghost, 1000));
    CHECK(!manager.applyMove(0xDEAD, heartbeat(), 1000));
    CHECK(manager.stats().unknownGuid == 2);
    CHECK(manager.stats().moved == 2);

    // ... and so do moves for something we destroyed.
    manager.destroy(kUnit);
    CHECK(!manager.applyMove(kUnit, heartbeat(), 1000));
    CHECK(manager.stats().destroyed == 1);
    CHECK(manager.find(kUnit) == nullptr);
}

TEST_CASE("object: the server's spline move states set and clear flags on the unit") {
    namespace mf = ow::net::movement_flag;
    namespace op = ow::net::opcode;
    const auto flagsOf = [](const Object& o) { return ow::test::requireValue(o.movement()).flags; };
    Object unit(kUnit, ow::net::ObjectTypeId::Unit);
    // A unit the server never sent a movement block for still has a movement state: the flags land on
    // one built from where it stands (the client's CMovement always exists).
    unit.applySplineMoveState(op::SMSG_SPLINE_MOVE_ROOT);
    REQUIRE(unit.movement().has_value());
    CHECK(flagsOf(unit) == mf::Root);
    unit.applySplineMoveState(op::SMSG_SPLINE_MOVE_WATER_WALK);
    unit.applySplineMoveState(op::SMSG_SPLINE_MOVE_UNROOT);
    CHECK(flagsOf(unit) == mf::WaterWalking);

    // A later movement block carries the unit's whole flag set, as the server sends it; the state we
    // applied is not merged into it (a spline state is what the next block then reports).
    unit.applyMovement(heartbeat(0.0f, 1.0f, 2.0f, 3.0f), 1000);
    CHECK(flagsOf(unit) == mf::Forward);
    unit.applySplineMoveState(op::SMSG_SPLINE_MOVE_SET_HOVER);
    CHECK(flagsOf(unit) == (mf::Forward | mf::Hover));
}

TEST_CASE("object: a transport's time is the create block's time run on by the local clock") {
    // CGGameObject_C_Ctor (0x00714250) keeps GO+0x200 = transport time - now; the handlers add now again.
    Object go(kUnit, ow::net::ObjectTypeId::GameObject);
    CHECK_FALSE(go.transportTimeBase().has_value());

    ow::net::MovementBlock block;
    block.transportTime = 14228;
    go.applyMovement(block, 1000);
    CHECK(go.transportTime(1000) == 14228);
    CHECK(go.transportTime(1250) == 14478);

    // The server's clock may be behind ours (the base is negative) or wrap past 2^32.
    block.transportTime = 500;
    go.applyMovement(block, 0xFFFFFF00U);
    CHECK(go.transportTime(0xFFFFFF00U) == 500);
    CHECK(go.transportTime(0x00000010U) == 500 + 0x110);
}
