#include "ow/app/missile_trajectory.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>
#include <optional>

using namespace ow::app;

namespace {

// TrajTest's row (SpellMissile 61: pitch 40..50 degrees, speed 30..40, gravity 19.29, no spread).
SpellMissile trajTest() {
    SpellMissile m;
    m.id = 61;
    m.flags = 1;
    m.pitchMin = 0.698132f;
    m.pitchMax = 0.872665f;
    m.speedMin = 30.0f;
    m.speedMax = 40.0f;
    m.gravity = 19.29f;
    return m;
}

// The ground: the plane z = `height`.
struct Plane {
    float height = 0.0f;
    std::optional<float> operator()(const glm::vec3& a, const glm::vec3& b) const {
        if ((a.z - height) * (b.z - height) > 0.0f || a.z == b.z) {
            return std::nullopt;
        }
        return (a.z - height) / (a.z - b.z);
    }
};

} // namespace

TEST_CASE("missile trajectory: the middle of the row's ranges, stepped to the ground") {
    const auto m = trajTest();
    TrajectoryCaster caster;
    caster.source = {0.0f, 0.0f, 1.0f};
    caster.base = {0.0f, 0.0f, 0.5f};
    caster.facing = std::numbers::pi_v<float> / 2; // +y
    const auto half = [] { return 0.5f; };         // every jitter at its middle: none
    const Plane ground;
    const auto t = solveTrajectory(m, caster, ground, half);
    CHECK(t.pitch == doctest::Approx(0.7853985f));
    CHECK(t.speed == doctest::Approx(35.0f));
    CHECK(t.source.z == doctest::Approx(1.0f));
    // Steps of 0.1 s: the height after n steps is 1 + n*v*sin(p)*0.1 - g*0.01*n^2/2, the velocity having lost g*0.01/2
    // before the first. It reaches 0 between step 25 and 26 (the analytic flight is 2.61 s).
    CHECK(t.time == doctest::Approx(2.6).epsilon(0.02));
    CHECK(std::abs(t.dest.x) < 1e-3f);
    CHECK(t.dest.y == doctest::Approx(35.0f * std::cos(0.7853985f) * t.time).epsilon(0.001));
    CHECK(t.dest.z == doctest::Approx(0.0f).epsilon(1e-3));
}

TEST_CASE("missile trajectory: a wall at the caster, the duration, the vehicle's aim") {
    auto m = trajTest();
    TrajectoryCaster caster;
    caster.source = {0.0f, 0.0f, 1.0f};
    caster.base = {0.0f, 0.0f, 3.0f};
    const auto half = [] { return 0.5f; };
    // The source is under the ground the line from the base crosses: it lands where it starts.
    const auto blocked = solveTrajectory(m, caster, Plane{2.0f}, half);
    CHECK(blocked.time == 0.0f);
    CHECK(blocked.dest == blocked.source);

    // 1.15 s of flight at most: 11 steps, the end of the last one.
    m.maxDuration = 1.15f;
    caster.base = caster.source;
    const auto shortFlight = solveTrajectory(m, caster, Plane{-1000.0f}, half);
    CHECK(shortFlight.time == doctest::Approx(1.1f));

    // Vehicle.dbc flags 0x10 | 0x40: the aim angle, held to the vehicle's limits; 0x800: the power picks the speed.
    caster.vehicleFlags = 0x10 | 0x40 | 0x800;
    caster.vehiclePitchMin = 0.1f;
    caster.vehiclePitchMax = 0.3f;
    caster.aimAngle = 0.9f;
    caster.aimPower = 0.25f;
    const auto aimed = solveTrajectory(m, caster, Plane{-1000.0f}, half);
    CHECK(aimed.pitch == doctest::Approx(0.3f));
    CHECK(aimed.speed == doctest::Approx(32.5f));
}

TEST_CASE("missile trajectory: the spread and jitter ranges") {
    auto m = trajTest();
    m.pitchSpreadMin = -0.1f;
    m.pitchSpreadMax = 0.1f;
    const TrajectoryCaster caster;
    const auto low = solveTrajectory(m, caster, Plane{-1000.0f}, [] { return 0.0f; });
    CHECK(low.pitch == doctest::Approx(0.7853985f - 0.1f - 0.01f));
    CHECK(low.speed == doctest::Approx(35.0f - 0.01f));
    CHECK(low.source.x == doctest::Approx(-0.1f));
    CHECK(low.source.z == doctest::Approx(-0.01f));
}

TEST_CASE("missile trajectory: SpellVisual's attachment index to the M2 attachment") {
    CHECK(missileAttachmentId(3) == 21u); // SpellLeftHand
    CHECK(missileAttachmentId(6) == 23u);
    CHECK(missileAttachmentId(12) == 38u);
    CHECK_FALSE(missileAttachmentId(-1));
    CHECK_FALSE(missileAttachmentId(13));
}
