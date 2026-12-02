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

glm::mat4 rotationX(float a) {
    const float c = std::cos(a);
    const float s = std::sin(a);
    return {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, c, s, 0.0f}, {0.0f, -s, c, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
}

glm::mat4 rotationZ(float a) {
    const float c = std::cos(a);
    const float s = std::sin(a);
    return {{c, s, 0.0f, 0.0f}, {-s, c, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
}

// Takes +x towards +z, so it lifts the direction Rz(-facing) gives for a caster facing +y (0x004C3380).
glm::mat4 rotationYUp(float a) {
    const float c = std::cos(a);
    const float s = std::sin(a);
    return {{c, 0.0f, s, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {-s, 0.0f, c, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
}

// The model-local frame CM2Model_SetLocalTransform writes (row-major in the client), transposed for GLM columns.
glm::mat4 clientAimFrame(float facing, const glm::vec3& up) {
    const glm::vec3 forward(std::cos(facing), std::sin(facing), 0.0f);
    const glm::vec3 row0 = glm::cross(glm::normalize(glm::cross(up, forward)), up);
    const glm::vec3 row1 = glm::normalize(glm::cross(up, forward));
    return {{row0.x, row0.y, row0.z, 0.0f},
            {row1.x, row1.y, row1.z, 0.0f},
            {up.x, up.y, up.z, 0.0f},
            {0.0f, 0.0f, 0.0f, 1.0f}};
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

TEST_CASE("missile trajectory: the $AIM transform turns the direction and the pitch") {
    constexpr float kHalfPi = std::numbers::pi_v<float> / 2;
    constexpr float kTilt = std::numbers::pi_v<float> / 6;
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    // A tilt about x takes +y towards +z; asin of the turned z is the packet's new pitch (0x0088D9B0).
    const auto tilted = aimDirection(up, rotationX(kTilt), 0.0f);
    REQUIRE(tilted.has_value());
    CHECK(tilted->x == doctest::Approx(0.0f));
    CHECK(tilted->y == doctest::Approx(std::cos(kTilt)));
    CHECK(tilted->z == doctest::Approx(std::sin(kTilt)));

    // The client right-multiplies Rz(-facing) first: a world +y direction at facing +pi/2 becomes +x, which a
    // rotation about y then lifts towards +z (0x004C3290/0x004C1F00).
    const auto withFacing = aimDirection(up, rotationYUp(kTilt), kHalfPi);
    REQUIRE(withFacing.has_value());
    CHECK(withFacing->x == doctest::Approx(std::cos(kTilt)));
    CHECK(withFacing->y == doctest::Approx(0.0f));
    CHECK(withFacing->z == doctest::Approx(std::sin(kTilt)));

    // The renderer's combined instance transform is unit facing * model local transform. With an identity local
    // transform it is a pure yaw, which the raw [2][2] guard skips; with a tilt it gives the same turn as above, and
    // the translation (kept only to mirror unit+0xF4) has no effect.
    glm::mat4 instance = rotationZ(kHalfPi) * rotationYUp(kTilt);
    instance[3] = glm::vec4(1800.0f, 790.0f, 30.0f, 1.0f);
    const auto throughInstance = aimDirection(up, instance, kHalfPi);
    REQUIRE(throughInstance.has_value());
    CHECK(throughInstance->x == doctest::Approx(0.0f));
    CHECK(throughInstance->y == doctest::Approx(std::cos(kTilt)));
    CHECK(throughInstance->z == doctest::Approx(std::sin(kTilt)));
    CHECK_FALSE(aimDirection(up, rotationZ(kHalfPi), kHalfPi).has_value());

    // Raw [2][2] >= 1 skips the turn: a pure yaw's bottom corner is exactly 1, and a scaled transform exceeds it.
    CHECK_FALSE(aimDirection(up, rotationZ(kHalfPi), 0.0f).has_value());
    CHECK_FALSE(aimDirection(up, glm::mat4(2.0f), 0.0f).has_value());
}

TEST_CASE("missile trajectory: the live ForsakenCatapult frame reproduces the observed Launch pitch") {
    // hooks 12, Owtwo's catapult at (1994.0236, 770.4730, 40.3573): CM2Model_SetLocalTransform's yaw and up,
    // and the solve's logged pitch. The up is rounded in the log, hence the 2e-4 tolerance.
    constexpr float kFacing = 4.727990f;
    const glm::vec3 up(0.073502f, -0.072847f, 0.994631f);
    const auto frame = clientAimFrame(kFacing, up);
    CHECK(frame[2][2] < 1.0f);
    CHECK(frame[0][2] == doctest::Approx(-0.07379f).epsilon(0.001f));

    const glm::vec3 direction(std::cos(kFacing), std::sin(kFacing), 0.0f);
    const auto turned = aimDirection(direction, frame, kFacing);
    REQUIRE(turned.has_value());
    CHECK(std::asin(turned->z) == doctest::Approx(-0.073857f).epsilon(0.005f));
}

TEST_CASE("missile trajectory: the solve uses the $AIM turn only when the caller opens the gate") {
    auto m = trajTest();
    m.pitchMin = 0.0f;
    m.pitchMax = 0.0f;
    m.speedMin = 10.0f;
    m.speedMax = 10.0f;
    m.maxDuration = 1.0f;
    constexpr float kTilt = std::numbers::pi_v<float> / 6;
    TrajectoryCaster caster;
    caster.source = {0.0f, 0.0f, 1.0f};
    caster.facing = std::numbers::pi_v<float> / 2;
    caster.aimTransform = rotationYUp(kTilt);
    const auto half = [] { return 0.5f; };
    // 10 steps of 0.1 s at gravity*0.01 = 19.29*0.01 lose (0.5 * 19.29 * 0.01 * 10*10) in z.
    constexpr float kDrop = 9.645f;

    const auto plain = solveTrajectory(m, caster, Plane{-1000.0f}, half);
    CHECK(plain.pitch == doctest::Approx(0.0f));
    CHECK(plain.dest.x == doctest::Approx(0.0f));
    CHECK(plain.dest.y == doctest::Approx(10.0f));
    CHECK(plain.dest.z == doctest::Approx(1.0f - kDrop));

    caster.aimOrientation = true;
    const auto aimed = solveTrajectory(m, caster, Plane{-1000.0f}, half);
    CHECK(aimed.pitch == doctest::Approx(kTilt));
    CHECK(aimed.dest.x == doctest::Approx(10.0f * std::cos(kTilt)));
    CHECK(aimed.dest.y == doctest::Approx(0.0f));
    CHECK(aimed.dest.z == doctest::Approx(1.0f + 10.0f * std::sin(kTilt) - kDrop));
}

TEST_CASE("missile trajectory: SpellVisual's attachment index to the M2 attachment") {
    CHECK(missileAttachmentId(3) == 21u); // SpellLeftHand
    CHECK(missileAttachmentId(6) == 23u);
    CHECK(missileAttachmentId(12) == 38u);
    CHECK_FALSE(missileAttachmentId(-1));
    CHECK_FALSE(missileAttachmentId(13));
}
