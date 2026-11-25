// The movement animation and the model yaw of a unit (ow::world::unit_motion, docs/re/unit-motion.md). The
// expected values follow from the client's code: 0x00717050 (the animation), 0x0071E180 (the shuffle),
// 0x0073DAB0 and 0x00719660 (the yaw and the twist).

#include "ow/world/player.hpp"
#include "ow/world/unit_motion.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace ow::world;
using namespace ow::world::moveFlag;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kWalk = 2.5f, kRun = 7.0f;

float wrapped(float a) { return std::remainder(a, 2.0f * kPi); }

// Runs `frames` updates of 1/60 s each at `facing`, advancing the clock; returns the last result.
struct Driver {
    UnitModelYaw yaw;
    UnitModelYaw::Input in{.hasSpine = true, .hasHead = true, .self = true};
    std::uint32_t nowMs = 1000;
    UnitModelYaw::Result step(int frames = 1) {
        UnitModelYaw::Result r;
        for (int i = 0; i < frames; ++i) {
            in.dt = 1.0f / 60.0f;
            in.nowMs = nowMs;
            r = yaw.update(in);
            nowMs += 17;
        }
        return r;
    }
};

// MotionState with one field set (T-0396).
MotionState spline(std::uint32_t flags) {
    MotionState s;
    s.splineFlags = flags;
    return s;
}
MotionState flags2(std::uint16_t flags) {
    MotionState s;
    s.flags2 = flags;
    return s;
}
MotionState stealthed() {
    MotionState s;
    s.creeping = true;
    return s;
}

} // namespace

TEST_CASE("unit motion: the movement animation the flags pick") {
    CHECK_FALSE(moveAnimation(0, kRun, kWalk).has_value());
    CHECK_FALSE(moveAnimation(kTurnLeft, kRun, kWalk).has_value()); // turning is not moving
    CHECK(moveAnimation(kForward, kRun, kWalk) == anim::kRun);
    CHECK(moveAnimation(kForward | kWalking, kWalk, kWalk) == anim::kWalk); // not more than twice the walk speed
    CHECK(moveAnimation(kStrafeLeft, kRun, kWalk) == anim::kRun);           // a strafe runs
    CHECK(moveAnimation(kForward | kStrafeRight, kRun, kWalk) == anim::kRun);
    CHECK(moveAnimation(kBackward | kStrafeLeft, kRun, kWalk) == anim::kWalkBackwards);
    CHECK(moveAnimation(kForward, 11.5f, kWalk) == anim::kSprint); // faster than 11 yards a second
    CHECK(moveAnimation(kForward, 11.0f, kWalk) == anim::kRun);
    // Swimming (and flying): the strafe bits pick the side, else backwards or forwards.
    CHECK(moveAnimation(kSwimming | kForward, 0.0f, 0.0f) == anim::kSwim);
    CHECK(moveAnimation(kSwimming | kBackward, 0.0f, 0.0f) == anim::kSwimBackwards);
    CHECK(moveAnimation(kSwimming | kForward | kStrafeLeft, 0.0f, 0.0f) == anim::kSwimLeft);
    CHECK(moveAnimation(kSwimming | kBackward | kStrafeRight, 0.0f, 0.0f) == anim::kSwimRight);
}

TEST_CASE("unit motion: the shuffle while turning in place") {
    CHECK_FALSE(turnAnimation(0, TurnInPlace::None).has_value());
    CHECK(turnAnimation(kTurnLeft, TurnInPlace::None) == anim::kShuffleLeft);
    CHECK(turnAnimation(kTurnRight, TurnInPlace::None) == anim::kShuffleRight);
    CHECK(turnAnimation(0, TurnInPlace::Left) == anim::kShuffleLeft);
    CHECK(turnAnimation(0, TurnInPlace::Right) == anim::kShuffleRight);
    CHECK_FALSE(turnAnimation(kTurnLeft | kSwimming, TurnInPlace::None).has_value());
    CHECK_FALSE(turnAnimation(kTurnLeft | kFlying, TurnInPlace::None).has_value());
}

TEST_CASE("unit motion: a strafe turns the model towards it, the spine and head back to the facing") {
    Driver d;
    d.step(10);
    d.in.flags = kStrafeLeft;
    auto r = d.step(60);
    // A quarter turn left, short of the ~pi/2 the yaw may lag the facing (0x00A34BBC).
    CHECK(r.yaw == doctest::Approx(1.5704f).epsilon(1e-3));
    CHECK(r.spineTwist == doctest::Approx(-kPi / 4.0f).epsilon(1e-3)); // at most pi/4 each
    CHECK(r.headTwist == doctest::Approx(-kPi / 4.0f).epsilon(1e-3));
    CHECK(r.turn == TurnInPlace::None); // moving

    // An eighth right. 0x0073DAB0 halves the spine's share unless the unit is the active player (0x00CA1238) and
    // g_clickToMoveAction is not 0xD (none): our player's spine takes all of it only on a click-to-move.
    d.in.flags = kForward | kStrafeRight;
    r = d.step(60);
    CHECK(r.yaw == doctest::Approx(-kPi / 4.0f).epsilon(1e-3));
    CHECK(r.spineTwist == doctest::Approx(kPi / 8.0f).epsilon(1e-3));
    CHECK(r.headTwist == doctest::Approx(kPi / 8.0f).epsilon(1e-3));
    d.in.clickToMove = true;
    r = d.step(1);
    CHECK(r.spineTwist == doctest::Approx(kPi / 4.0f).epsilon(1e-3));
    CHECK(r.headTwist == doctest::Approx(0.0f).epsilon(1e-3));
    d.in.clickToMove = false;

    d.in.flags = kBackward | kStrafeLeft; // backwards-left: the model's back to the motion, an eighth right
    r = d.step(60);
    CHECK(r.yaw == doctest::Approx(-kPi / 4.0f).epsilon(1e-3));

    d.in.self = false; // another unit's spine takes half the lag, the head the rest
    r = d.step(1);
    CHECK(r.spineTwist == doctest::Approx(kPi / 8.0f).epsilon(1e-3));
    CHECK(r.headTwist == doctest::Approx(kPi / 8.0f).epsilon(1e-3));

    d.in.flags = kForward; // running straight: back to the facing
    r = d.step(60);
    CHECK(r.yaw == doctest::Approx(0.0f).epsilon(1e-3));
    CHECK(r.spineTwist == 0.0f);
}

TEST_CASE("unit motion: no lag without the key bones, dead, or swimming") {
    Driver d;
    d.in.hasSpine = d.in.hasHead = false;
    d.in.flags = kStrafeLeft;
    CHECK(d.step(30).yaw == 0.0f);
    d.in.hasSpine = d.in.hasHead = true;
    d.in.flags = kStrafeLeft | kSwimming;
    CHECK(d.step(30).yaw == 0.0f);
    d.in.flags = kStrafeLeft;
    d.in.alive = false;
    CHECK(d.step(30).yaw == 0.0f);
}

TEST_CASE("unit motion: a new facing while standing: the legs catch up, shuffling") {
    Driver d;
    d.step(10);
    d.in.facing = 1.0f;
    auto r = d.step(1);
    CHECK(r.turn == TurnInPlace::Left); // a frame's 17 ms * 0.001 * pi * 8 = 0.43 rad
    CHECK(r.yaw == doctest::Approx(0.4273f).epsilon(1e-3));
    // The upper body is already there: the spine half of the 0.5727 lag (no click-to-move), the head the rest.
    CHECK(r.spineTwist == doctest::Approx(0.5727f / 2.0f).epsilon(1e-3));
    CHECK(r.spineTwist + r.headTwist == doctest::Approx(0.5727f).epsilon(1e-3));
    r = d.step(1); // as much again: the clock restarts every frame
    CHECK(r.turn == TurnInPlace::Left);
    CHECK(r.yaw == doctest::Approx(0.8545f).epsilon(1e-3));
    r = d.step(1); // the rest
    CHECK(r.turn == TurnInPlace::Left);
    CHECK(r.yaw == doctest::Approx(1.0f).epsilon(1e-4));
    r = d.step(1);
    CHECK(r.turn == TurnInPlace::None);
    CHECK(r.spineTwist == 0.0f);

    d.in.facing = 0.5f; // the other way
    CHECK(d.step(1).turn == TurnInPlace::Right);

    d.in.standing = false; // sitting: catching up is not turning
    d.in.facing = 1.5f;
    r = d.step(1);
    CHECK(r.turn == TurnInPlace::None);
    CHECK(r.yaw == doctest::Approx(1.0f).epsilon(1e-3)); // though the legs do catch up: 0.5727 + 0.4273
}

namespace {

// Half a turn left by keys at the turn rate, one second; returns the largest lag of the yaw on the way.
float turnHalfByKeys(Driver& d) {
    d.step(10);
    d.in.flags = kTurnLeft;
    float maxLag = 0.0f;
    for (int i = 0; i < 60; ++i) {
        d.in.facing = wrapped(d.in.facing + kPi / 60.0f);
        maxLag = std::max(maxLag, std::abs(wrapped(d.in.facing - d.step(1).yaw)));
    }
    return maxLag;
}

} // namespace

TEST_CASE("unit motion: turning by keys holds the legs back at most a quarter turn") {
    Driver d;
    const float maxLag = turnHalfByKeys(d);
    CHECK(maxLag <= kPi / 2.0f + 1e-4f);
    CHECK(maxLag == doctest::Approx(kPi / 2.0f).epsilon(1e-3));
}

TEST_CASE("unit motion: released, the legs catch up the frame after, shuffling") {
    Driver d;
    turnHalfByKeys(d);
    d.in.flags = 0;
    auto r = d.step(1);
    CHECK(std::abs(wrapped(d.in.facing - r.yaw)) == doctest::Approx(kPi / 2.0f).epsilon(1e-3));
    CHECK(r.turn == TurnInPlace::None);
    r = d.step(1);
    CHECK(r.turn == TurnInPlace::Left);
    r = d.step(4);
    CHECK(std::abs(wrapped(d.in.facing - r.yaw)) < 1e-4f);
}

TEST_CASE("unit motion: a flying spline, stealth and the hover idle (T-0396)") {
    const MotionState flyingSpline = spline(splineFlag::kFlying);
    const MotionState creeping = stealthed();
    // 0x00717050: after the swim set, a spline with Flying (not NoSpline, 0x004F5290) plays Fly.
    CHECK(moveAnimation(kForward, kRun, kWalk, flyingSpline) == anim::kFly);
    CHECK(moveAnimation(kBackward, kRun, kWalk, flyingSpline) == anim::kFly); // before the backward test
    CHECK(moveAnimation(kSwimming | kForward, 0.0f, 0.0f, flyingSpline) == anim::kSwim);
    const MotionState noSpline = spline(splineFlag::kFlying | splineFlag::kNoSpline);
    CHECK(moveAnimation(kForward, kRun, kWalk, noSpline) == anim::kRun);
    CHECK(moveAnimation(kForward, kRun, kWalk, spline(0)) == anim::kRun);
    CHECK_FALSE(moveAnimation(0, kRun, kWalk, flyingSpline).has_value()); // still only with movement flags
    // Stealthed: StealthWalk after the backward test, at any speed.
    CHECK(moveAnimation(kForward, kRun, kWalk, creeping) == anim::kStealthWalk);
    CHECK(moveAnimation(kForward, 12.0f, kWalk, creeping) == anim::kStealthWalk);
    CHECK(moveAnimation(kBackward, kRun, kWalk, creeping) == anim::kWalkBackwards);

    // 0x0071E340's tail with 0x0071C6C0.
    CHECK(idleAnimation(0) == anim::kStand);
    CHECK(idleAnimation(kSwimming) == anim::kSwimIdle);
    CHECK(idleAnimation(kFlying, creeping) == anim::kSwimIdle);
    CHECK(idleAnimation(0, creeping) == anim::kStealthStand);
    CHECK(idleAnimation(kHover) == anim::kHover);
    CHECK(idleAnimation(kDisableGravity) == anim::kHover);
    CHECK(idleAnimation(0, flags2(0x4)) == anim::kHover);
    CHECK(idleAnimation(0, flyingSpline) == anim::kHover);
    // A falling spline skips the flags2 and DisableGravity tests; only Hover is left.
    const MotionState fallingSpline = spline(splineFlag::kFalling);
    CHECK(idleAnimation(kDisableGravity, fallingSpline) == anim::kStand);
    CHECK(idleAnimation(kHover, fallingSpline) == anim::kHover);
}

TEST_CASE("unit motion: what stops the shuffle (0x0071DE90, 0x0071C720)") {
    CHECK_FALSE(turnAnimation(kTurnLeft | kHover, TurnInPlace::None).has_value());
    CHECK_FALSE(turnAnimation(kTurnLeft | kDisableGravity, TurnInPlace::None).has_value());
    CHECK_FALSE(turnAnimation(kTurnLeft, TurnInPlace::None, flags2(0x4)).has_value());
    CHECK_FALSE(turnAnimation(kTurnLeft, TurnInPlace::None, spline(splineFlag::kFlying)).has_value());
    // A falling spline: DisableGravity no longer stops it, swimming still does.
    const MotionState fallingSpline = spline(splineFlag::kFalling);
    CHECK(turnAnimation(kTurnLeft | kDisableGravity, TurnInPlace::None, fallingSpline) == anim::kShuffleLeft);
    CHECK_FALSE(turnAnimation(kTurnLeft | kSwimming, TurnInPlace::None, fallingSpline).has_value());
    // The playing animation's BehaviorID: emotes, spell casts, ranged loads/holds/attacks.
    for (const std::uint32_t b : {
             60U, 74U, 76U,  84U,  113U, 136U, 178U, 195U, 2U,   32U,  53U,
             54U, 46U, 105U, 109U, 49U,  106U, 110U, 107U, 111U, 112U,
         }) {
        CAPTURE(b);
        CHECK(animationHoldsTurn(b));
        CHECK_FALSE(turnAnimation(kTurnRight, TurnInPlace::None, {}, b).has_value());
    }
    for (const std::uint32_t b : {0U, 4U, 5U, 11U, 12U, 75U, 79U, 51U, 108U, kNoBehavior}) {
        CAPTURE(b);
        CHECK_FALSE(animationHoldsTurn(b));
    }
    CHECK(turnAnimation(kTurnRight, TurnInPlace::None, {}, kNoBehavior) == anim::kShuffleRight);
}

TEST_CASE("unit motion: no catch-up shuffle for our player while looting") {
    Driver d;
    d.step(10);
    d.in.looting = true;
    d.in.facing = 1.0f;
    const auto r = d.step(1);
    CHECK(r.turn == TurnInPlace::None);
    CHECK(r.yaw == doctest::Approx(0.4273f).epsilon(1e-3)); // the legs still catch up
    d.in.self = false;                                      // another unit's loot state is not read
    d.in.facing = 2.0f;
    CHECK(d.step(1).turn == TurnInPlace::Left);
}

TEST_CASE("unit motion: Vehicle flags 0x200 and 0x1000 and a boarding passenger keep the yaw on the facing (T-0543)") {
    // 0x0073DAB0's first test: no lag, no strafe turn, no twist, and so no catch-up shuffle.
    for (const std::uint32_t flags : {vehicleFlag::kNoModelLag, vehicleFlag::kPitchSpine}) {
        CAPTURE(flags);
        Driver d;
        d.in.vehicleFlags = flags;
        d.in.flags = kStrafeLeft;
        CHECK(d.step(30).yaw == 0.0f);
        d.in.flags = 0;
        d.in.facing = 1.0f;
        const auto r = d.step(1);
        CHECK(r.yaw == 1.0f);
        CHECK(r.spineTwist == 0.0f);
        CHECK(r.headTwist == 0.0f);
        CHECK(r.turn == TurnInPlace::None);
    }
    Driver boarding;
    boarding.in.boarding = true;
    boarding.in.facing = 1.0f;
    CHECK(boarding.step(1).yaw == 1.0f);
    // Other Vehicle flags lag as any unit (Stampy's Vehicle 121: 0x4008E002).
    Driver other;
    other.in.vehicleFlags = 0x4008E002;
    other.in.flags = kStrafeLeft;
    CHECK(other.step(30).yaw > 1.0f);
}

TEST_CASE("unit motion: Vehicle flag 0x200 turns key bone 4 about y by minus the pitch (T-0543)") {
    Driver d;
    d.in.vehicleFlags = vehicleFlag::kPitchSpine;
    d.in.pitch = 0.3f;
    CHECK(d.step(1).spinePitch == doctest::Approx(-0.3f));
    d.in.pitch = 0.0f;
    CHECK(d.step(1).spinePitch == 0.0f);
    d.in.vehicleFlags = vehicleFlag::kNoModelLag; // without 0x200 the pitch is not read
    d.in.pitch = 0.3f;
    CHECK(d.step(1).spinePitch == 0.0f);
}

TEST_CASE("unit motion: the vehicle kit and landing animations stop the shuffle (0x007571C0, T-0543)") {
    MotionState kit;
    kit.vehicle = VehicleKitState{.flags = vehicleFlag::kSpellHoldsTurn};
    CHECK(turnAnimation(kTurnLeft, TurnInPlace::None, kit) == anim::kShuffleLeft); // no spell kit plays
    kit.spellKit = true;
    CHECK(vehicleKitHoldsTurn(kit));
    CHECK_FALSE(turnAnimation(kTurnLeft, TurnInPlace::None, kit).has_value());
    kit.vehicle->flags = vehicleFlag::kNoModelLag; // a spell kit holds only with 0x10000
    CHECK_FALSE(vehicleKitHoldsTurn(kit));
    kit.vehicle->seatAnimation = true; // a seat animation on the whole model holds with any flags
    CHECK(vehicleKitHoldsTurn(kit));
    MotionState noKit;
    noKit.spellKit = true; // and without a kit nothing of it is read
    CHECK_FALSE(vehicleKitHoldsTurn(noKit));
    CHECK(turnAnimation(kTurnLeft, TurnInPlace::None, noKit) == anim::kShuffleLeft);
    // +0xA38 & 0x40000C: JumpEnd 39, Birth 127, Submerge 201 playing.
    for (const std::uint32_t b : {39U, 127U, 201U}) {
        CAPTURE(b);
        CHECK_FALSE(turnAnimation(kTurnRight, TurnInPlace::None, {}, b).has_value());
    }
    CHECK(turnAnimation(kTurnRight, TurnInPlace::None, {}, 38U) == anim::kShuffleRight); // Jump
}

TEST_CASE("unit motion: a playing JumpEnd or Settle stays when idle (0x0071E340, T-0543)") {
    CHECK_FALSE(idleAnimation(0, {}, 39U).has_value());         // +0xA38 0x4
    CHECK_FALSE(idleAnimation(0, {}, 0x1D0U).has_value());      // Settle is the idle itself
    CHECK_FALSE(idleAnimation(kSwimming, {}, 39U).has_value()); // before the SwimIdle test
    CHECK(idleAnimation(0, {}, 127U) == anim::kStand);          // Birth is not among them
    CHECK(idleAnimation(kSwimming, {}, kNoBehavior) == anim::kSwimIdle);
}
