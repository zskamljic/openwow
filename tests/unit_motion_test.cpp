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

    d.in.flags = kForward | kStrafeRight; // an eighth right; our player's spine takes all of it
    r = d.step(60);
    CHECK(r.yaw == doctest::Approx(-kPi / 4.0f).epsilon(1e-3));
    CHECK(r.spineTwist == doctest::Approx(kPi / 4.0f).epsilon(1e-3));
    CHECK(r.headTwist == doctest::Approx(0.0f).epsilon(1e-3));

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
    CHECK(r.spineTwist == doctest::Approx(0.5727f).epsilon(1e-3)); // the upper body is already there
    r = d.step(1);                                                 // as much again: the clock restarts every frame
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
