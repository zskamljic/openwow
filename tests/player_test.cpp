#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/net/move_speeds.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/player.hpp"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

using namespace ow::world;
using ow::formats::kChunkVertices;
using ow::formats::kUnitSize;

TEST_CASE("terrain: height interpolation on a chunk") {
    std::array<float, 3> pos{100.0f, 200.0f, 10.0f};
    std::array<float, kChunkVertices> h{};
    // A plane z = 0.5 * row + 0.25 * col (in units) is reproduced exactly by the 4-triangle split.
    for (int i = 0; i < kChunkVertices; ++i) {
        const int rem = i % 17;
        const bool inner = rem >= 9;
        const int whole = i / 17; // the vertex row, 9 outer and 8 inner vertices each
        const float row = static_cast<float>(whole) + (inner ? 0.5f : 0.0f);
        const float col = static_cast<float>(inner ? rem - 9 : rem) + (inner ? 0.5f : 0.0f);
        h[static_cast<std::size_t>(i)] = 0.5f * row + 0.25f * col;
    }
    for (float const row : {0.0f, 0.3f, 1.5f, 3.9f, 7.99f, 8.0f}) {
        for (float const col : {0.0f, 0.7f, 2.5f, 6.1f, 8.0f}) {
            const auto z = ow::formats::terrainHeight(pos, h, 0, pos[0] - row * kUnitSize, pos[1] - col * kUnitSize);
            REQUIRE(z.has_value());
            CHECK(*z == doctest::Approx(10.0f + 0.5f * row + 0.25f * col).epsilon(1e-4));
        }
    }
    // Outside the chunk / in a hole.
    CHECK_FALSE(ow::formats::terrainHeight(pos, h, 0, pos[0] + 1.0f, pos[1]).has_value());
    CHECK_FALSE(ow::formats::terrainHeight(pos, h, 0x1, pos[0] - 1.0f, pos[1] - 1.0f).has_value());
    // A raised inner vertex: the centre of its cell takes exactly that height.
    h.fill(0.0f);
    h[9] = 4.0f; // inner vertex of cell (0, 0)
    CHECK(ow::test::requireValue(ow::formats::terrainHeight(pos, h, 0, pos[0] - 0.5f * kUnitSize,
                                                            pos[1] - 0.5f * kUnitSize)) == doctest::Approx(14.0f));
    CHECK(ow::test::requireValue(ow::formats::terrainHeight(pos, h, 0, pos[0], pos[1])) == doctest::Approx(10.0f));
}

TEST_CASE("terrain: MCNR interpolation on a chunk") {
    std::array<float, 3> pos{100.0f, 200.0f, 10.0f};
    using Normal = std::array<std::int8_t, 3>;
    std::array<Normal, kChunkVertices> normals{};
    for (auto& n : normals) {
        n = {0, 0, 127};
    }
    const auto x = pos[0] - 3.5f * kUnitSize;
    const auto y = pos[1] - 4.5f * kUnitSize;
    const auto flat = ow::formats::terrainNormal(pos, normals, 0, x, y);
    REQUIRE(flat.has_value());
    CHECK((*flat)[0] == doctest::Approx(0.0f));
    CHECK((*flat)[1] == doctest::Approx(0.0f));
    CHECK((*flat)[2] == doctest::Approx(1.0f));

    // The inner vertex of cell (3, 4) points along +x; at the cell centre it owns the whole weight.
    normals[(3 * 17) + 9 + 4] = {127, 0, 0};
    const auto tilted = ow::formats::terrainNormal(pos, normals, 0, x, y);
    REQUIRE(tilted.has_value());
    CHECK((*tilted)[0] == doctest::Approx(1.0f));
    CHECK((*tilted)[1] == doctest::Approx(0.0f));
    CHECK((*tilted)[2] == doctest::Approx(0.0f));

    CHECK_FALSE(ow::formats::terrainNormal(pos, normals, 0, pos[0] + 1.0f, pos[1]).has_value());
    CHECK_FALSE(ow::formats::terrainNormal(pos, normals, 0x40, x, y).has_value());
}

TEST_CASE("terrain: heights at the vertices of a real chunk" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto adt = ow::formats::parseAdt(*fs.read(ow::formats::adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());
    for (const auto& c : adt->chunks) {
        if (c.holes != 0) {
            continue;
        }
        for (int i = 0; i < kChunkVertices; i += 7) {
            const auto p = c.vertexPosition(i);
            const auto z = c.heightAt(p[0], p[1]);
            REQUIRE(z.has_value());
            CHECK(*z == doctest::Approx(p[2]).epsilon(1e-4));
        }
    }
}

namespace {

// No keys held (a named value: readability-trailing-comma misreads a `{}` argument before a comma).
const PlayerInput kNoKeys{};

// Triangles in world coordinates, served to the controller as World::collisionTriangles does.
struct TestWorld {
    struct Triangle {
        glm::dvec3 a, b, c;
    };
    std::vector<Triangle> triangles;

    // A quad a-b-c-d, wound so that its normal points along `outward`.
    void quad(glm::dvec3 a, glm::dvec3 b, glm::dvec3 c, glm::dvec3 d, const glm::dvec3& outward) {
        if (glm::dot(glm::cross(b - a, c - a), outward) < 0.0) {
            std::swap(b, d);
        }
        triangles.push_back({.a = a, .b = b, .c = c});
        triangles.push_back({.a = a, .b = c, .c = d});
    }
    void floor(double z, double x0 = -50.0, double x1 = 50.0) {
        quad({x0, -50, z}, {x1, -50, z}, {x1, 50, z}, {x0, 50, z}, {0, 0, 1});
    }
    // A solid axis-aligned block: its six faces.
    void block(const glm::dvec3& lo, const glm::dvec3& hi) {
        quad({lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, {0, 0, 1});
        quad({lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z}, {0, 0, -1});
        quad({lo.x, lo.y, lo.z}, {lo.x, hi.y, lo.z}, {lo.x, hi.y, hi.z}, {lo.x, lo.y, hi.z}, {-1, 0, 0});
        quad({hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {hi.x, lo.y, hi.z}, {1, 0, 0});
        quad({lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z}, {0, -1, 0});
        quad({lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, {0, 1, 0});
    }
    // A ramp rising along +x from (x0, z0) at `degrees`, with a plateau after it.
    void ramp(double x0, double z0, double length, double degrees) {
        const double top = z0 + length * std::tan(glm::radians(degrees));
        quad({x0, -50, z0}, {x0 + length, -50, top}, {x0 + length, 50, top}, {x0, 50, z0}, {0, 0, 1});
        floor(top, x0 + length, 50.0);
        floor(z0, -50.0, x0);
    }

    [[nodiscard]] PlayerController::CollisionFn collide() const {
        return [this](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                      std::vector<CollisionTriangle>& out) {
            for (const auto& t : triangles) {
                const glm::vec3 a(t.a - origin);
                const glm::vec3 b(t.b - origin);
                const glm::vec3 c(t.c - origin);
                if (glm::any(glm::lessThan(glm::max(glm::max(a, b), c), lo)) ||
                    glm::any(glm::greaterThan(glm::min(glm::min(a, b), c), hi))) {
                    continue;
                }
                if (auto made = CollisionTriangle::make(a, b, c)) {
                    out.push_back(*made);
                }
            }
            return !triangles.empty();
        };
    }
};

void run(PlayerController& pc, const PlayerInput& in, const TestWorld& world, float seconds) {
    const auto collide = world.collide();
    for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i) {
        pc.update(1.0f / 60.0f, in, collide);
    }
}

PlayerInput forward() {
    PlayerInput in;
    in.forward = true;
    return in;
}

} // namespace

TEST_CASE("player: water-walking query flag needs WaterWalking, not Swimming and pitch or flags2 0x200 (T-0464)") {
    using namespace waterWalkFlag;
    // CMovement_CollisionQueryFlags 0x0075E3D0: flags & 0x10000000, !flags & 0x200000, and
    // (CMovement+0x24 > -0.6457718 [0x00A37F60] || flags2 & 0x200).
    CHECK(waterWalkAddsLiquids(kMovement, 0, 0.0f));
    CHECK_FALSE(waterWalkAddsLiquids(0, 0, 0.0f));
    CHECK_FALSE(waterWalkAddsLiquids(kMovement | kSwimming, 0, 0.0f));
    CHECK_FALSE(waterWalkAddsLiquids(kMovement, 0, kMinPitch)); // strict >
    CHECK(waterWalkAddsLiquids(kMovement, 0, kMinPitch + 0.01f));
    CHECK(waterWalkAddsLiquids(kMovement, kPitch2, -1.0f));
    CHECK_FALSE(waterWalkAddsLiquids(kMovement | kSwimming, kPitch2, 0.0f));
}

TEST_CASE("player: running, walking backwards, turning") {
    TestWorld ground;
    ground.floor(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    PlayerInput in = forward();
    run(pc, in, ground, 1.0f);
    CHECK(pc.position().x == doctest::Approx(PlayerController::kRunSpeed).epsilon(0.01));
    CHECK(pc.position().z == doctest::Approx(5.0).epsilon(0.001));
    CHECK(pc.animation() == anim::kRun);

    in = {};
    in.backward = true;
    run(pc, in, ground, 1.0f);
    CHECK(pc.position().x ==
          doctest::Approx(PlayerController::kRunSpeed - PlayerController::kBackwardSpeed).epsilon(0.01));
    CHECK(pc.animation() == anim::kWalkBackwards);

    in = {};
    in.turnLeft = true; // pi rad/s: half a turn
    run(pc, in, ground, 1.0f);
    CHECK(pc.orientation() == doctest::Approx(3.14159f).epsilon(0.01));
    CHECK(pc.animation() == anim::kShuffleLeft); // turning in place (orig: 0x0071E180, TurnLeft 0x10)

    in = {};
    in.strafeLeft = true; // facing -x now, so left is -y
    const auto before = pc.position();
    run(pc, in, ground, 1.0f);
    CHECK(pc.position().y - before.y == doctest::Approx(-PlayerController::kRunSpeed).epsilon(0.02));
    CHECK(pc.animation() == anim::kRun); // a strafe runs (orig: 0x00717050 tests only the swim's strafe bits)
}

TEST_CASE("player: jumping and falling") {
    TestWorld flat;
    flat.floor(0.0);
    const auto collide = flat.collide();
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    PlayerInput in;
    in.jump = true;
    pc.update(1.0f / 60.0f, in, collide);
    CHECK(pc.airborne());
    CHECK(pc.animation() == anim::kJumpStart);
    in.jump = false;
    // Peak height v^2 / 2g ~ 1.64 yards, airtime 2v/g ~ 0.82 s.
    double peak = 0.0;
    float t = 0.0f;
    while (pc.airborne() && t < 3.0f) {
        pc.update(1.0f / 60.0f, in, collide);
        peak = std::max(peak, pc.position().z);
        t += 1.0f / 60.0f;
    }
    CHECK_FALSE(pc.airborne());
    CHECK(peak == doctest::Approx(1.64).epsilon(0.05));
    CHECK(t == doctest::Approx(0.82).epsilon(0.05));
    CHECK(pc.animation() == anim::kJumpEnd);
    CHECK(pc.position().z == doctest::Approx(0.0).epsilon(0.01));

    // Running off a 5-yard ledge falls (no jump animation) and lands below.
    TestWorld ledge;
    ledge.floor(0.0);
    ledge.block({-50, -50, 0}, {2, 50, 5});
    PlayerController faller({0.0, 0.0, 5.0}, 0.0f);
    bool sawFall = false;
    const auto ledgeCollide = ledge.collide();
    for (int i = 0; i < 120; ++i) {
        faller.update(1.0f / 60.0f, forward(), ledgeCollide);
        sawFall |= faller.animation() == anim::kFall;
    }
    CHECK(sawFall);
    CHECK_FALSE(faller.airborne());
    CHECK(faller.position().z == doctest::Approx(0.0).epsilon(0.01));
}

// CMovement_Jump 0x009883F0 (docs/re/vehicles.md): MovementFlags2 0x2 (a vehicle's NoJumping) returns 0 before
// CMovement_StartJump, so the jump key sends no Falling flag, jump block or MSG_MOVE_JUMP (T-0462).
TEST_CASE("player: MovementFlags2 NoJumping 0x2 refuses the jump key (T-0462)") {
    TestWorld flat;
    flat.floor(0.0);
    const auto collide = flat.collide();
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    pc.noJumping = true;
    PlayerInput in;
    in.jump = true;
    pc.update(1.0f / 60.0f, in, collide);
    CHECK_FALSE(pc.airborne());
    CHECK_FALSE(pc.moveState().jumped);
    CHECK(pc.animation() != anim::kJumpStart);
    CHECK(pc.position().z == doctest::Approx(0.0).epsilon(0.01));

    // Walking is still allowed: only the jump is refused.
    in.jump = false;
    in.forward = true;
    for (int i = 0; i < 12; ++i) {
        pc.update(1.0f / 60.0f, in, collide);
    }
    CHECK(pc.position().x > 0.0f);
    CHECK_FALSE(pc.airborne());

    // Clearing the flag (leaving the vehicle) lets the same key jump again.
    pc.noJumping = false;
    in.forward = false;
    in.jump = true;
    pc.update(1.0f / 60.0f, in, collide);
    CHECK(pc.airborne());
    CHECK(pc.moveState().jumped);
    CHECK(pc.animation() == anim::kJumpStart);
}

// The original's rules in the air (docs/protocol/movement.md "In the air", captures 2026-10-21): the take-off's
// direction and speed carry on whatever the keys do, turning only turns the facing, and a standing jump's
// first key starts moving at once at walk speed.
TEST_CASE("player: in the air the take-off's motion carries on") {
    TestWorld flat;
    flat.floor(0.0);
    const auto collide = flat.collide();
    const float dt = 1.0f / 60.0f;

    // Running jump, forward released and turning left in the air: still straight along +x at run speed.
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    PlayerInput in = forward();
    pc.update(dt, in, collide);
    in.jump = true;
    pc.update(dt, in, collide);
    REQUIRE(pc.airborne());
    const auto takeoff = pc.position();
    in = {};
    in.turnLeft = true;
    float t = 0.0f;
    while (pc.airborne() && t < 2.0f) {
        pc.update(dt, in, collide);
        t += dt;
    }
    CHECK(pc.position().y == doctest::Approx(takeoff.y).epsilon(1e-4));
    CHECK((pc.position().x - takeoff.x) / t == doctest::Approx(PlayerController::kRunSpeed).epsilon(0.05));
    CHECK(pc.orientation() > 1.0f);                // the facing turned
    CHECK(pc.moveState().motion.forward == false); // landed: the keys again
    CHECK_FALSE(pc.moveState().forward);

    // While in the air the packets' motion is the take-off's and the keys are what changed.
    PlayerController air({0.0, 0.0, 0.0}, 0.0f);
    in = forward();
    in.jump = true;
    air.update(dt, in, collide);
    in = {};
    air.update(dt, in, collide);
    CHECK(air.moveState().motion.forward);
    CHECK_FALSE(air.moveState().forward);

    // Standing jump, forward pressed in the air: moves off at walk speed along the facing.
    PlayerController stand({0.0, 0.0, 0.0}, 0.0f);
    in = {};
    in.jump = true;
    stand.update(dt, in, collide);
    in = forward();
    for (int i = 0; i < 15; ++i) {
        stand.update(dt, in, collide);
    }
    REQUIRE(stand.airborne());
    CHECK(stand.moveState().motion.forward);
    CHECK(stand.moveState().takeoffVelocity.x == doctest::Approx(PlayerController::kWalkSpeed));
    CHECK(stand.position().x == doctest::Approx(PlayerController::kWalkSpeed * 15.0f * dt).epsilon(0.02));
}

// CMovement_FallMove turns the momentum along what a fall slides on, keeping only its part along it (T-0317): a jump
// into a wall at 45 degrees goes on along the wall, at cos 45 of the speed, also past the wall's end. Not captured
// from the original; what follows is the decompile's (T-0568): the box meets this axis-aligned wall with its whole +x
// side at once, so the top face is a contact plane too and FallSweep 0x00760FC0 restarts the rising jump there; and
// FallMove 0x007614BE turns the momentum along the whole slid motion, the slide's 0.001-yard push-out included, so the
// fall creeps off the wall a little (T-0450 had left the push-out out of it).
TEST_CASE("player: in the air a wall turns the momentum along it") {
    TestWorld room;
    room.floor(0.0);
    room.block({1, -50, 0}, {2, 1.5, 10}); // a wall at x = 1, ending at y = 1.5
    PlayerController pc({0.0, 0.0, 0.0}, glm::radians(45.0f));
    PlayerInput in = forward();
    in.jump = true;
    const auto collide = room.collide();
    pc.update(1.0f / 60.0f, in, collide);
    in.jump = false;
    in.forward = false; // keys no longer matter in the air
    glm::dvec3 last = pc.position();
    glm::dvec3 step(0.0); // the last whole step in the air
    bool restarted = false;
    while (pc.airborne()) {
        pc.update(1.0f / 60.0f, in, collide);
        restarted |= pc.moveState().fallReset;
        if (pc.airborne()) {
            step = pc.position() - last;
        }
        last = pc.position();
    }
    // Past the wall's end (y 1.5) it still runs along +y, at cos 45 of the run speed, landing beside the wall's line
    // (the push-out's creep is about 0.001 yard per contact); before T-0317 the take-off's diagonal came back past the
    // end.
    CHECK(restarted);
    CHECK(last.y > 1.5);
    CHECK(last.x <= 1.0 - pc.shape().radius + kCollisionSkin);
    CHECK(last.x > 1.0 - pc.shape().radius - 0.1);
    // Along the wall: within 5 degrees of +y (an intent-level bound, not a captured value).
    CHECK(std::abs(step.x) < std::tan(glm::radians(5.0)) * std::abs(step.y));
    CHECK(step.y * 60.0 == doctest::Approx(PlayerController::kRunSpeed * 0.7071).epsilon(0.05));
}

TEST_CASE("player: a fall wedged between two steep faces comes to stand (T-0475)") {
    // A V along x of two faces at 55 degrees (too steep to stand on): the unit's pyramid wedges into the bottom, and
    // every contact of the fall spends no time. CMovement_FallMove (0x007612B0) then goes on straight down and, stuck
    // again, lands; ours used to slide from one face to the other, airborne for good (the Mudsprocket lab's door sill).
    const double k = std::tan(glm::radians(55.0));
    TestWorld world;
    world.quad({-20, 0, 0}, {20, 0, 0}, {20, 10, 10 * k}, {-20, 10, 10 * k}, {0, -k, 1});
    world.quad({-20, -10, 10 * k}, {20, -10, 10 * k}, {20, 0, 0}, {-20, 0, 0}, {0, k, 1});
    PlayerController pc({0.0, 0.0, 3.0});
    run(pc, kNoKeys, world, 0.1f);
    REQUIRE(pc.airborne());
    run(pc, kNoKeys, world, 1.5f);
    CHECK_FALSE(pc.airborne());
    CHECK(pc.position().z < 0.01); // in the bottom of the V
    CHECK(std::abs(pc.position().y) < 0.01);
}

TEST_CASE("player: FallingFar after 500 ms of a fall, or once a jump is below its start") {
    const float dt = 1.0f / 60.0f;
    TestWorld ledge;
    ledge.floor(0.0);
    ledge.block({-50, -50, 0}, {2, 50, 20});
    const auto collide = ledge.collide();
    PlayerController pc({1.9, 0.0, 20.0}, 0.0f);
    bool before = false;
    bool after = false;
    for (int i = 0; i < 120 && !after; ++i) {
        pc.update(dt, forward(), collide);
        if (pc.airborne() && pc.moveState().airTime < 0.45f) {
            before |= pc.moveState().fallingFar;
        }
        after = pc.airborne() && pc.moveState().fallingFar;
    }
    CHECK_FALSE(before);
    CHECK(after);
    CHECK(pc.moveState().airTime >= 0.5f);

    // A jump on flat ground never comes down below where it started: no FallingFar.
    TestWorld flat;
    flat.floor(0.0);
    PlayerController hop({0.0, 0.0, 0.0}, 0.0f);
    PlayerInput in;
    in.jump = true;
    bool far = false;
    for (int i = 0; i < 70; ++i) {
        hop.update(dt, in, flat.collide());
        in.jump = false;
        far |= hop.moveState().fallingFar;
    }
    CHECK_FALSE(far);
}

TEST_CASE("player: walls stop the player, and it slides along them") {
    TestWorld room;
    room.floor(0.0);
    room.block({3, -50, 0}, {4, 50, 10}); // a wall across the way at x = 3
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    run(pc, forward(), room, 2.0f);
    CHECK(pc.position().x == doctest::Approx(3.0 - pc.shape().radius).epsilon(0.01));
    CHECK(pc.position().z == doctest::Approx(0.0).epsilon(0.01));

    // Running into it at 45 degrees slides along it at cos 45 of the speed.
    PlayerController slider({0.0, 0.0, 0.0}, glm::radians(45.0f));
    run(slider, forward(), room, 2.0f);
    CHECK(slider.position().x < 3.0);
    CHECK(slider.position().y == doctest::Approx(2.0 * PlayerController::kRunSpeed * 0.7071).epsilon(0.05));
}

// CMovement_ClimbOffset climbs a steep face met by the pyramid alone along the pyramid's own face (FUN_0075DE80,
// T-0317): the unit rides up a low ledge's edge moving on, where a climb of the face itself would go straight up.
TEST_CASE("player: a low ledge's edge is ridden up the pyramid's face (T-0317)") {
    TestWorld steps;
    steps.floor(0.0);
    steps.block({2, -50, 0}, {50, 50, 0.2});
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    const auto collide = steps.collide();
    constexpr float kDt = 1.0f / 60.0f;
    const double frame = PlayerController::kRunSpeed * kDt;
    int rising = 0;
    for (int i = 0; i < 60; ++i) {
        const glm::dvec3 before = pc.position();
        pc.update(kDt, forward(), collide);
        const glm::dvec3 d = pc.position() - before;
        if (d.z > 1e-4) {
            ++rising;
            CAPTURE(i);
            CHECK(d.x > 0.5 * frame); // moving on while it rises
        }
    }
    CHECK(rising > 0);
    CHECK(pc.position().z == doctest::Approx(0.2).epsilon(0.01));
    CHECK(pc.position().x > 4.0);
}

TEST_CASE("player: steps up to the step height, not higher") {
    for (const auto& [height, climbs] : {std::pair{0.3, true}, {0.9, true}, {1.5, false}}) {
        CAPTURE(height);
        TestWorld steps;
        steps.floor(0.0);
        steps.block({2, -50, 0}, {50, 50, height});
        PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
        run(pc, forward(), steps, 1.5f);
        if (climbs) {
            CHECK(pc.position().x > 4.0);
            CHECK(pc.position().z == doctest::Approx(height).epsilon(0.01));
        } else {
            CHECK(pc.position().x < 2.0);
            CHECK(pc.position().z == doctest::Approx(0.0).epsilon(0.01));
        }
        CHECK_FALSE(pc.airborne());
    }
}

// The frame's rise budget (T-0238; CMovement_GroundStep 0x007620F0): a frame's climb rises at most its move's
// length / radius, so a step is climbed over several frames. Without it a frame could rise the whole step height
// (0.997 yards here), and the abbey door's 0.26-yard plinth was climbed where the original slides past
// (docs/re/collision.md).
TEST_CASE("player: a frame's climb rises at most its move's length over the radius (T-0238)") {
    for (const double height : {0.3, 0.5, 0.9}) {
        CAPTURE(height);
        TestWorld steps;
        steps.floor(0.0);
        steps.block({2, -50, 0}, {50, 50, height});
        PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
        const auto collide = steps.collide();
        constexpr float kDt = 1.0f / 60.0f;
        // 1/60 s frames step whole milliseconds, 16, 17 and 17 (CMovement_ExecuteMove): the budget of the longest.
        constexpr float kLongestFrame = 0.017f;
        const double budget = PlayerController::kRunSpeed * kLongestFrame / UnitShape{}.radius;
        double highest = 0.0;
        double last = 0.0;
        for (int i = 0; i < 90; ++i) {
            pc.update(kDt, forward(), collide);
            highest = std::max(highest, pc.position().z - last);
            last = pc.position().z;
        }
        CHECK(highest <= budget + 1e-4);
        CHECK(pc.position().z == doctest::Approx(height).epsilon(0.01)); // still climbed
        CHECK(pc.position().x > 4.0);
    }
}

TEST_CASE("player: slopes up to 50 degrees are walkable") {
    TestWorld gentle;
    gentle.ramp(2.0, 0.0, 10.0, 30.0);
    PlayerController up({0.0, 0.0, 0.0}, 0.0f);
    run(up, forward(), gentle, 1.0f); // the horizontal speed is kept: 7 yards, 5 of them on the ramp
    CHECK(up.position().x == doctest::Approx(PlayerController::kRunSpeed).epsilon(0.02));
    CHECK(up.position().z == doctest::Approx((up.position().x - 2.0) * std::tan(glm::radians(30.0))).epsilon(0.02));

    TestWorld steep;
    steep.ramp(2.0, 0.0, 10.0, 60.0);
    PlayerController blocked({0.0, 0.0, 0.0}, 0.0f);
    run(blocked, forward(), steep, 2.0f);
    CHECK(blocked.position().x < 3.0);
    CHECK(blocked.position().z < 1.5);

    // Running down a walkable slope keeps the ground: no falling.
    PlayerController down({11.0, 0.0, 9.0 * std::tan(glm::radians(30.0))}, glm::radians(180.0f));
    bool fell = false;
    const auto collide = gentle.collide();
    for (int i = 0; i < 60; ++i) {
        down.update(1.0f / 60.0f, forward(), collide);
        fell |= down.airborne();
    }
    CHECK_FALSE(fell);
    CHECK(down.position().x < 6.0);
}

TEST_CASE("player: a ceiling ends a jump, standing still never climbs") {
    TestWorld low;
    low.floor(0.0);
    low.block({-50, -50, 3}, {50, 50, 4}); // a ceiling 3 yards up: the 2-yard player has 1 yard of jump
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    PlayerInput in;
    in.jump = true;
    const auto collide = low.collide();
    double peak = 0.0;
    for (int i = 0; i < 120; ++i) {
        pc.update(1.0f / 60.0f, in, collide);
        in.jump = false;
        peak = std::max(peak, pc.position().z);
    }
    CHECK(peak < 3.0 - pc.shape().height + 0.01);
    CHECK_FALSE(pc.airborne());

    // A wall of ledges every half yard next to the player: standing still stays on the floor.
    TestWorld stacked;
    stacked.floor(0.0);
    for (int k = 1; k <= 20; ++k) {
        stacked.block({0.4, -50, 0}, {0.4 + 0.1 * k, 50, 0.5 * k});
    }
    PlayerController still({0.0, 0.0, 0.0}, 0.0f);
    run(still, kNoKeys, stacked, 1.0f);
    CHECK(still.position().z == doctest::Approx(0.0).epsilon(0.01));
}

// CMovement_FallMove 0x007612B0's restart (T-0319): a running jump whose head meets a ceiling while still rising starts
// its fall over there - FallingFar, fall time 0, zSpeed 0 - and keeps going at its horizontal speed.
TEST_CASE("player: a rising jump that meets a ceiling restarts its fall (T-0319)") {
    TestWorld low;
    low.floor(0.0);
    low.block({-50, -50, 2.6}, {50, 50, 4}); // the 2.03-yard player has 0.57 yards of room
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    PlayerInput in = forward();
    in.jump = true;
    const auto collide = low.collide();
    bool reset = false;
    for (int i = 0; i < 30 && !reset; ++i) {
        pc.update(1.0f / 60.0f, in, collide);
        in.jump = false;
        reset = pc.moveState().fallReset;
    }
    REQUIRE(reset);
    const auto& m = pc.moveState();
    CHECK(m.airborne);
    CHECK(m.fallingFar);
    CHECK(m.airTime == 0.0f);
    REQUIRE(m.launch.has_value());
    CHECK(m.launch->zSpeed == 0.0f);
    CHECK(m.launch->cosAngle == doctest::Approx(1.0f));
    CHECK(m.launch->xySpeed == doctest::Approx(PlayerController::kRunSpeed));
    CHECK(pc.position().z == doctest::Approx(2.6 - pc.shape().height).epsilon(0.01));
    // From there it falls (no more rising) and lands, still going forward.
    const double x = pc.position().x;
    pc.update(1.0f / 60.0f, in, collide);
    CHECK_FALSE(pc.moveState().fallReset);
    CHECK(pc.position().z <= 2.6 - pc.shape().height + 1e-4);
    CHECK(pc.position().x > x);
    run(pc, in, low, 1.0f);
    CHECK_FALSE(pc.airborne());
}

// CMovement_FallSweep checks for the shape's top contact plane, not the selected hit normal (T-0548). In this
// synthetic wall block, the rising move touches that plane even though the first hit is oblique.
TEST_CASE("player: an oblique hit with a top contact plane restarts a rising jump (T-0548)") {
    TestWorld room;
    room.floor(0.0);
    room.block({1, -50, 0}, {2, 50, 10});
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    PlayerInput in = forward();
    in.jump = true;
    const auto collide = room.collide();
    bool reset = false;
    for (int i = 0; i < 120; ++i) {
        pc.update(1.0f / 60.0f, in, collide);
        in.jump = false;
        if (pc.moveState().fallReset) {
            reset = true;
            CHECK(pc.moveState().airborne);
            CHECK(pc.moveState().fallingFar);
            CHECK(pc.moveState().airTime == 0.0f);
            REQUIRE(pc.moveState().launch.has_value());
            CHECK(pc.moveState().launch->zSpeed == 0.0f);
        }
    }
    REQUIRE(reset);
}

TEST_CASE("player: standing exactly on the ground far from the origin stays on it") {
    // Northshire, where the start used to fall through: a resting shape sits a rounding error inside
    // the surface, which must count as contact rather than as "started inside, let it leave".
    TestWorld ground;
    const glm::dvec3 at{-8915.0, -132.5, 80.69275665283203};
    const auto plane = [&](double dx, double dy) { return at + glm::dvec3(dx, dy, 0.05 * dx + 0.02 * dy); };
    ground.quad(plane(-3, -3), plane(3, -3), plane(3, 3), plane(-3, 3), {0, 0, 1}); // a gentle tilt through `at`
    PlayerController pc(at, 0.0f);
    pc.update(1.0f / 60.0f, kNoKeys, ground.collide()); // settle onto the tilted quad
    const double settled = pc.position().z;
    run(pc, kNoKeys, ground, 1.0f);
    CHECK_FALSE(pc.airborne());
    CHECK(pc.position().z == doctest::Approx(settled).epsilon(1e-6));
}

TEST_CASE("player: nothing loaded below holds the height instead of falling") {
    const TestWorld empty;
    PlayerController pc({0.0, 0.0, 50.0}, 0.0f);
    run(pc, forward(), empty, 1.0f);
    CHECK(pc.position().z == doctest::Approx(50.0));
    CHECK(pc.position().x == doctest::Approx(PlayerController::kRunSpeed).epsilon(0.01));
}

TEST_CASE("player: the camera is pulled in front of a wall behind the player") {
    TestWorld room;
    room.floor(0.0);
    room.block({-4, -50, 0}, {-3, 50, 10}); // a wall 3 yards behind (the player faces +x)
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    const auto collide = room.collide();
    const auto open = pc.camera(TestWorld{}.collide());
    CHECK(open.position.x < -4.0); // 6 yards back without the wall
    const auto cam = pc.camera(collide);
    // The ray stops at the wall, x = -3, and the client keeps 1/9 yard more along the view (the default
    // pitch, -0.3, tilts the view). The frustum test finds nothing: the wall is behind its near plane.
    CHECK(cam.position.x == doctest::Approx(-(3.0 - std::cos(0.3) / 9.0)).epsilon(1e-3));
}

TEST_CASE("player: a low ceiling lowers the camera's pivot, as the client's") {
    TestWorld room;
    room.floor(0.0);
    room.block({-50, -50, 1.2}, {50, 50, 3}); // a ceiling 1.2 yards up, below the 1.8-yard eye height
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    const auto cam = pc.camera(room.collide());
    // The ray up from 5/6 yard stops at the ceiling and keeps 1/9 yard from it; the camera stays under it.
    CHECK(cam.position.z < 1.2);
    CHECK(cam.position.z > 5.0 / 6.0);
    // Without the ceiling, the camera rises behind the head instead.
    TestWorld open;
    open.floor(0.0);
    CHECK(pc.camera(open.collide()).position.z > 1.8);
}

TEST_CASE("player: the controller's speed defaults are the client's") {
    // player.hpp keeps these eight as literals so ow_world need not depend on ow/net. This is the
    // test that makes the duplication safe: it fails the moment they drift from the one copy in
    // net::kDefaultMoveSpeeds.
    const ow::net::MoveSpeeds d = ow::net::kDefaultMoveSpeeds;
    CHECK(PlayerController::kWalkSpeed == doctest::Approx(d.walk));
    CHECK(PlayerController::kRunSpeed == doctest::Approx(d.run));
    CHECK(PlayerController::kBackwardSpeed == doctest::Approx(d.runBack));
    CHECK(PlayerController::kSwimSpeed == doctest::Approx(d.swim));
    CHECK(PlayerController::kSwimBackSpeed == doctest::Approx(d.swimBack));
    CHECK(PlayerController::kFlightSpeed == doctest::Approx(d.flight));
    CHECK(PlayerController::kFlightBackSpeed == doctest::Approx(d.flightBack));
    CHECK(PlayerController::kTurnRate == doctest::Approx(d.turnRate));

    // And a fresh controller starts at those defaults.
    const PlayerController pc;
    CHECK(pc.walkSpeed() == doctest::Approx(d.walk));
    CHECK(pc.runSpeed() == doctest::Approx(d.run));
    CHECK(pc.backwardSpeed() == doctest::Approx(d.runBack));
    CHECK(pc.swimSpeed == doctest::Approx(d.swim));
    CHECK(pc.swimBackSpeed == doctest::Approx(d.swimBack));
    CHECK(pc.flightSpeed == doctest::Approx(d.flight));
    CHECK(pc.flightBackSpeed == doctest::Approx(d.flightBack));
    CHECK(pc.turnRate() == doctest::Approx(d.turnRate));
}

TEST_CASE("player: attacking alternates the two swings at the server's attack time") {
    TestWorld ground;
    ground.floor(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    const PlayerInput idle{};

    // Not attacking: nothing plays and the character stands.
    run(pc, idle, ground, 0.5f);
    CHECK(pc.animation() == anim::kStand);

    // 2000 ms attack time (UNIT_FIELD_BASEATTACKTIME as a fresh character has it): the first swing
    // comes at once and holds for at most half the interval, so the clock is: swing at 0-1 s,
    // standing 1-2 s, swing at 2-3 s, ...
    pc.setCombat(true, 2000);
    pc.update(1.0f / 60.0f, idle, ground.collide());
    CHECK(pc.animation() == anim::kAttack1);
    CHECK_FALSE(pc.animationLoops()); // a swing plays once and holds its last frame
    run(pc, idle, ground, 0.9f);
    CHECK(pc.animation() == anim::kAttack1); // still inside the swing (half of 2 s)
    run(pc, idle, ground, 0.3f);
    CHECK(pc.animation() == anim::kStand); // and back on our feet

    run(pc, idle, ground, 0.8f); // the next swing is at 2 s
    CHECK(pc.animation() == anim::kAttack2);
    run(pc, idle, ground, 0.9f);
    CHECK(pc.animation() == anim::kAttack2);
    run(pc, idle, ground, 1.0f);
    CHECK(pc.animation() == anim::kStand);
    run(pc, idle, ground, 1.0f);
    CHECK(pc.animation() == anim::kAttack1); // alternating

    // Leaving combat stands us back up.
    pc.setCombat(false, 0);
    pc.update(1.0f / 60.0f, idle, ground.collide());
    CHECK(pc.animation() == anim::kStand);
}

TEST_CASE("player: a reported off-hand swing plays that weapon's animation without resetting the clock") {
    TestWorld ground;
    ground.floor(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    const PlayerInput idle{};

    pc.setCombat(true, 2000, anim::kAttack1, anim::kAttackOffPierce, std::optional<bool>{false});
    run(pc, idle, ground, 0.05f);
    CHECK(pc.animation() == anim::kAttack1);
    run(pc, idle, ground, 1.05f);
    CHECK(pc.animation() == anim::kStand); // back on our feet before the next swing

    // The server reports an off-hand hit (hitInfo & 0x4). Every frame passes this to setCombat; it
    // must not restart the swing timer.
    pc.setCombat(true, 2000, anim::kAttack1, anim::kAttackOffPierce, std::optional<bool>{true});
    run(pc, idle, ground, 0.05f);
    CHECK(pc.animation() == anim::kStand);
    run(pc, idle, ground, 0.95f);
    CHECK(pc.animation() == anim::kAttackOffPierce);
}

TEST_CASE("player: walking while attacking moves, and the swing only wins the animation while it plays") {
    TestWorld ground;
    ground.floor(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    pc.setCombat(true, 2000);
    run(pc, forward(), ground, 0.05f);
    CHECK(pc.animation() == anim::kAttack1); // the swing overrides the run for its duration
    run(pc, forward(), ground, 1.1f);        // past the hold, still before the next swing
    CHECK(pc.animation() == anim::kRun);
    CHECK(pc.position().x > 0.0f); // and it really moved
}

TEST_CASE("player: dead we lie where we fell, and nothing moves us") {
    TestWorld ground;
    ground.floor(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    pc.setCombat(true, 2000); // a swing in flight when we die
    pc.setDead(true);

    CHECK(pc.dead());
    CHECK(pc.animation() == anim::kDeath);
    CHECK_FALSE(pc.animationLoops()); // the death is a one-shot that holds its last frame
    run(pc, forward(), ground, 2.0f);
    CHECK(pc.position() == glm::dvec3(0.0, 0.0, 5.0)); // the keys do nothing
    CHECK(pc.animation() == anim::kDeath);
    CHECK(pc.nextSwingIn() <= 0.0f); // and the swing is over with us

    // A ghost is not dead: the server walks it round the graveyard, slowly.
    pc.setDead(false);
    pc.setGhost(true);
    CHECK(pc.ghost());
    pc.setSpeeds(4.0f, 1.5f, pc.backwardSpeed(),
                 pc.turnRate()); // the run animation needs more than twice the walk speed (0x00717050)
    run(pc, forward(), ground, 1.0f);
    CHECK(pc.position().x > 0.0f);
    CHECK(pc.animation() == anim::kRun);
}

TEST_CASE("player: a target out of reach is walked to, and only until the melee reach") {
    TestWorld ground;
    ground.floor(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    const PlayerInput idle{};
    pc.setCombat(true, 2000);

    // Something 30 yards to the north-east: the controller turns to it and walks there on its own,
    // with no keys held - the client does the same when you attack across a field.
    pc.setCombatTarget(glm::dvec3(21.0, 21.0, 5.0));
    run(pc, idle, ground, 1.4f); // past the first swing, which lasts half of the 2 s attack time
    CHECK(pc.orientation() == doctest::Approx(std::numbers::pi_v<float> / 4.0f));
    CHECK(pc.position().x > 1.0f);
    CHECK(pc.position().y > 1.0f);
    CHECK(pc.animation() == anim::kRun); // and it walks rather than only swinging in place

    // Close enough (inside the 4.5 yard melee reach): it stops instead of walking into the target,
    // and stands there attacking.
    pc.setCombatTarget(glm::dvec3(pc.position().x + 3.0, pc.position().y, 5.0));
    run(pc, idle, ground, 2.0f);
    const auto rest = pc.position();
    run(pc, idle, ground, 2.0f);
    CHECK(pc.position() == rest); // no creeping closer

    // The steering is driven by the target alone, not by the server having accepted the attack: the
    // server cannot accept a swing before we are in reach, which is the whole point.
    pc.setCombat(false, 0); // as if the server had refused it
    pc.setCombatTarget(glm::dvec3(rest.x + 20.0, rest.y, 5.0));
    run(pc, idle, ground, 1.0f);
    CHECK(pc.position().x > rest.x + 1.0f);

    // Nothing to walk to any more: the character's own input is in charge again.
    pc.setCombatTarget(std::nullopt);
    const auto stopped = pc.position();
    run(pc, idle, ground, 1.0f);
    CHECK(pc.position() == stopped);
}

TEST_CASE("player: faceToward turns the character and leaves the camera where it is") {
    TestWorld ground;
    ground.floor(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    const auto cameraBefore = pc.camera(ground.collide()).yaw;
    pc.faceToward(1.25f);
    CHECK(pc.orientation() == doctest::Approx(1.25f));
    CHECK(pc.camera(ground.collide()).yaw == doctest::Approx(cameraBefore));
}

TEST_CASE("player: a silly attack time cannot make the swings jitter or stop") {
    TestWorld ground;
    ground.floor(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    const PlayerInput idle{};

    // No attack time yet (the field has not arrived): bounded from below, so one swing plays and
    // the character stands again instead of swinging every frame.
    pc.setCombat(true, 0);
    pc.update(1.0f / 60.0f, idle, ground.collide());
    CHECK(pc.animation() == anim::kAttack1);
    run(pc, idle, ground, 0.25f);
    CHECK(pc.animation() == anim::kAttack1); // inside the hold
    run(pc, idle, ground, 0.1f);
    CHECK(pc.animation() == anim::kStand);

    // Far too fast: clamped to the same 0.5 s minimum, so two seconds of frames give four swings -
    // not one per frame.
    pc.setCombat(true, 100);
    int swings = 0;
    std::uint16_t last = pc.animation();
    for (int i = 0; i < 120; ++i) {
        pc.update(1.0f / 60.0f, idle, ground.collide());
        if (PlayerController::isAttackSwing(pc.animation()) && pc.animation() != last) {
            ++swings;
        }
        last = pc.animation();
    }
    CHECK(swings >= 3);
    CHECK(swings <= 5);
}

TEST_CASE("net: MoveSpeeds::at walks the nine floats in wire order") {
    ow::net::MoveSpeeds s;
    const std::array values{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f};
    for (std::size_t i = 0; i < 9; ++i) {
        s.setAt(i, values[i]);
    }
    CHECK(s.walk == 1);
    CHECK(s.run == 2);
    CHECK(s.runBack == 3);
    CHECK(s.swim == 4);
    CHECK(s.swimBack == 5);
    CHECK(s.flight == 6);
    CHECK(s.flightBack == 7);
    CHECK(s.turnRate == 8);
    CHECK(s.pitchRate == 9);
    // Out of range: reads as 0 and writes are dropped. There is deliberately no mutable at(),
    // which would have had to clamp to a neighbour and silently corrupt pitchRate.
    CHECK(s.at(9) == 0);
    CHECK(s.at(1000) == 0);
    s.setAt(9, 99.0f);
    s.setAt(1000, 99.0f);
    CHECK(s.pitchRate == 9);
    CHECK(ow::net::MoveSpeeds::kCount == 9);
}

TEST_CASE("player: logging in afloat stays afloat, by the client's swim test (T-0236)") {
    // Lake Everstill: the server stores Owtwo 1.6 yards under the surface (54.5615 under 56.1615) with the lake
    // bed far below. The client's test (0x00730D10) swims from 0.75 of the height (1.523 for a human), so it floats
    // there at once; our old 1.9 yard threshold let it fall to 54.109 first.
    TestWorld world;
    world.floor(30.0);
    const auto collide = world.collide();
    PlayerController player({-9328.62, -2234.89, 54.5615});
    player.setLiquidFn([](const glm::dvec2&) { return std::optional<float>(56.1615f); });
    const PlayerInput idle;
    for (int i = 0; i < 120; ++i) {
        player.update(0.016f, idle, collide);
    }
    CHECK(player.swimming());
    CHECK(player.swimState() == SwimState::Surface);
    CHECK(player.position().z == doctest::Approx(54.5615).epsilon(0.002));
}

TEST_CASE("player: water decides between wading, floating at the surface and diving (T-0125)") {
    // Flat ground at z = 0 and a water surface over it: wading until the surface is more than the
    // swim height (0.75 H) above the feet, then swimming at the depth it started at.
    TestWorld world;
    world.floor(0.0);
    const auto collide = world.collide();
    PlayerController player({0.0, 0.0, 0.0});
    std::optional<float> surface;
    player.setLiquidFn([&](const glm::dvec2&) { return surface; });

    // No water: we are on land.
    player.update(0.016f, kNoKeys, collide);
    CHECK(player.swimState() == SwimState::Land);
    CHECK_FALSE(player.swimming());
    CHECK_FALSE(player.liquidHeight());

    // Water far below us (a bridge over a lake): still on land, though the surface is known.
    surface = -10.0f;
    player.update(0.016f, kNoKeys, collide);
    CHECK(player.swimState() == SwimState::Land);
    CHECK(player.liquidHeight() == -10.0f);

    // A puddle 1.0 above our feet: we wade, we do not swim, and MoveState says so.
    surface = 1.0f;
    player.update(0.016f, kNoKeys, collide);
    CHECK(player.swimState() == SwimState::Wade);
    CHECK_FALSE(player.moveState().swimming);
    CHECK(player.liquidHeight() == 1.0f);

    // The lake is 4.0 deep: swimming. With no key held we stay at our depth - there is no buoyancy in the
    // client's swim step - so we are still on the bottom a second later.
    surface = 4.0f;
    for (int i = 0; i < 60; ++i) {
        player.update(0.016f, kNoKeys, collide);
    }
    CHECK(player.swimming());
    CHECK(player.swimState() == SwimState::Under);
    CHECK(player.moveState().swimming);
    const bool vertical = player.moveState().rising || player.moveState().sinking;
    CHECK_FALSE(vertical); // no key is held, so no direction is reported
    CHECK(player.position().z == doctest::Approx(0.0).epsilon(0.01));

    // Space takes us up; let go, we stay where we are, near the surface too: the client has no floating depth (the
    // original idled 3 and 4 s in Lake Everstill without moving, T-0319).
    PlayerInput up;
    up.jump = true;
    for (int i = 0; i < 28; ++i) { // 0.45 s at 4.72 yards/s: 2.1 up, below the jump-out depth (4 - 1.52 - 1/3)
        player.update(0.016f, up, collide);
    }
    const double risen = player.position().z;
    CHECK(risen == doctest::Approx(28 * 0.016 * PlayerController::kSwimSpeed).epsilon(0.02));
    for (int i = 0; i < 200; ++i) {
        player.update(0.016f, kNoKeys, collide);
    }
    CHECK(player.swimming());
    CHECK(player.position().z == risen);

    // Space swims up; the crouch key swims down.
    PlayerInput down;
    down.sink = true;
    for (int i = 0; i < 10; ++i) {
        player.update(0.016f, down, collide);
    }
    const auto before = player.position().z;
    player.update(0.016f, up, collide);
    CHECK(player.position().z > before);
    CHECK(player.moveState().rising);
    CHECK_FALSE(player.moveState().sinking);
    const auto mid = player.position().z;
    player.update(0.016f, down, collide);
    CHECK(player.position().z < mid);
    CHECK(player.moveState().sinking);
    CHECK(player.moveState().swimming);

    // Holding Space rises until the feet are less than a third of a yard under the swimming depth (0.75 of the
    // height), and there the swimmer jumps out (CGUnit_C_UpdateSwimState): Swimming and Ascending end, the jump is
    // the swim jump's. It falls back in, swims again, and the key still held no longer rises (the original:
    // capture 2026-11-02-204223, jumps at 1.85 under the surface, START_SWIM on the way down).
    const float swimDepth = 2.031f * 0.75f;
    std::optional<double> jumpedAt;
    for (int i = 0; i < 200 && !jumpedAt; ++i) {
        player.update(0.016f, up, collide);
        if (player.airborne()) {
            jumpedAt = player.position().z;
            CHECK(player.moveState().jumped);
            CHECK_FALSE(player.moveState().swimming);
            CHECK_FALSE(player.moveState().rising);
            REQUIRE(player.moveState().launch);
            CHECK(player.moveState().launch->zSpeed == doctest::Approx(-9.096748f));
            CHECK(player.moveState().launch->xySpeed == doctest::Approx(4.722222f));
        }
    }
    REQUIRE(jumpedAt);
    // The test sees it after the frame's move: the last stroke (0.076) and the jump's first 16 ms (0.145).
    const double threshold = *surface - swimDepth - 1.0 / 3.0;
    CHECK(*jumpedAt > threshold);
    CHECK(*jumpedAt < threshold + 0.25);
    double peak = *jumpedAt;
    for (int i = 0; i < 150; ++i) {
        player.update(0.016f, up, collide);
        peak = std::max(peak, player.position().z);
    }
    // The swim jump's rise: 9.0967^2 / (2 * 19.2911) = 2.145 over where it jumped.
    CHECK(peak > threshold + 2.1);
    CHECK(peak < threshold + 2.145 + 0.08);
    CHECK(player.swimming());
    CHECK_FALSE(player.moveState().rising);
    // It went back in where swimming starts, on the way down, and stays there with the key held.
    CHECK(player.position().z < *surface - swimDepth);
    CHECK(player.position().z > *surface - swimDepth - 0.3);
    player.update(0.016f, kNoKeys, collide);
    CHECK(player.moveState().ascendReleased);

    // Diving all the way down ends on the lake bed, under water and still swimming.
    for (int i = 0; i < 400; ++i) {
        player.update(0.016f, down, collide);
    }
    CHECK(player.swimState() == SwimState::Under);
    CHECK(player.position().z >= -0.01);
    CHECK(player.position().z < 0.1);

    // The water drains away (walking out at the shore): no liquid under us any more, and we stand on
    // the bottom of what was the lake.
    surface.reset();
    player.update(0.016f, kNoKeys, collide);
    CHECK(player.swimState() == SwimState::Land);
    CHECK_FALSE(player.moveState().swimming);
    CHECK_FALSE(player.airborne());
    CHECK(player.position().z == doctest::Approx(0.0).epsilon(0.01));
}

TEST_CASE("player: the water's surface is a ceiling to the swim move; rising into it jumps out (T-0318)") {
    // orig: CMovement_SwimStep 0x00760B40 sweeps the liquid surfaces (faced down) with 0.75 of the height. A long
    // frame's rise reaches the surface before the per-frame swim test can jump: the sweep jumps at the contact.
    TestWorld world;
    world.floor(0.0);
    TestWorld water;
    constexpr double kSurface = 10.0;
    water.floor(kSurface);
    const auto collide = world.collide();
    const auto liquid = water.collide();
    PlayerController player({0.0, 0.0, 0.0});
    player.setLiquidFn([](const glm::dvec2&) { return std::optional<float>(static_cast<float>(kSurface)); });
    player.setLiquidCollisionFn([&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                    std::vector<CollisionTriangle>& out) { liquid(origin, lo, hi, out); });
    player.update(0.016f, kNoKeys, collide);
    REQUIRE(player.swimming());
    const double ceiling = kSurface - 2.031 * 0.75;

    // Rising 0.47 yards in one long frame (update() caps a frame at 0.1 s) from 0.45 under the ceiling: further than
    // the third of a yard the per-frame test jumps at, so the sweep meets the surface, stops there and jumps.
    player.teleport({0.0, 0.0, ceiling - 0.45}, 0.0f);
    player.update(0.016f, kNoKeys, collide);
    PlayerInput up;
    up.jump = true;
    player.update(0.001f, up, collide); // Ascending from here
    REQUIRE(player.moveState().rising);
    REQUIRE(player.swimming());
    player.update(0.1f, up, collide);
    INFO("z ", player.position().z, " ceiling ", ceiling);
    CHECK(player.airborne());
    CHECK(player.moveState().jumped);
    CHECK(player.position().z == doctest::Approx(ceiling).epsilon(0.001));

    // Without Ascending the surface stops the swimmer: settling up towards the floating depth ends at the ceiling.
    player.teleport({0.0, 0.0, ceiling - 0.05}, 0.0f);
    for (int i = 0; i < 120; ++i) {
        player.update(0.016f, kNoKeys, collide);
        REQUIRE(player.position().z <= ceiling + 0.001);
    }
    CHECK(player.swimming());
    CHECK_FALSE(player.airborne());
}

// T-0152's reproduction: water 3 yards deep over a floor at z = 0, crouch held for 3 s. The dive went
// to z = -1.8 before the swim motion became a swept move (CMovement_SwimStep).
TEST_CASE("player: diving stops at the lake bed, and swimming along it slides over it (T-0155)") {
    TestWorld world;
    world.floor(0.0);
    PlayerController player({0.0, 0.0, 0.0});
    player.setLiquidFn([](const glm::dvec2&) { return 3.0f; });
    run(player, kNoKeys, world, 1.0f);
    REQUIRE(player.swimming());
    PlayerInput down;
    down.sink = true;
    run(player, down, world, 3.0f);
    CHECK(player.position().z >= -0.01);

    // Forward while pressed onto the bed: we move along it instead of stopping or sinking into it.
    down.forward = true;
    const double x0 = player.position().x;
    run(player, down, world, 1.0f);
    CHECK(player.position().x > x0 + 2.0);
    CHECK(player.position().z >= -0.01);
}

TEST_CASE("player: swimming into a wall under water is stopped by it (T-0155)") {
    TestWorld world;
    world.floor(-10.0);
    world.block({3, -50, -10}, {4, 50, 10}); // a wall across the way at x = 3
    PlayerController player({0.0, 0.0, -2.0});
    player.setLiquidFn([](const glm::dvec2&) { return 0.0f; });
    run(player, forward(), world, 2.0f);
    REQUIRE(player.swimming());
    CHECK(player.position().x < 3.0 - player.shape().radius + 0.05);
}

TEST_CASE("player: wading is slower, and still stops at walls (T-0155)") {
    TestWorld world;
    world.floor(0.0);
    world.block({3, -50, 0}, {4, 50, 10}); // a wall across the way at x = 3
    PlayerController dry({0.0, 0.0, 0.0});
    PlayerController wet({0.0, 0.0, 0.0});
    wet.setLiquidFn([](const glm::dvec2&) { return 1.5f; }); // knee to waist deep: wading
    run(dry, forward(), world, 0.25f);
    run(wet, forward(), world, 0.25f);
    REQUIRE(wet.swimState() == SwimState::Wade);
    CHECK(wet.position().x < dry.position().x * 0.95);
    CHECK(wet.position().x > dry.position().x * 0.4);
    // Run on into the wall: the slowdown used to be subtracted after the collision sweep.
    run(wet, forward(), world, 3.0f);
    CHECK(wet.position().x < 3.0 - wet.shape().radius + 0.05);
    CHECK(wet.position().x > 2.0);
}

TEST_CASE("player: teleport puts us there standing, with no momentum") {
    PlayerController p{{100, 200, 300}, 1.0f};
    p.followServerPath({2, 3, 40}, 0.5f); // a flight path or charge carries us first
    p.endServerPath();                    // its end leaves us falling
    REQUIRE(p.airborne());
    REQUIRE(p.moveState().airborne);

    p.teleport({10, 20, 30}, 2.5f);
    CHECK(p.position() == glm::dvec3{10, 20, 30});
    CHECK(p.orientation() == 2.5f);
    CHECK_FALSE(p.airborne());
    // The movement state is the desktop's: not falling, not jumping, not walking, no air time or
    // takeoff velocity remembered.
    CHECK_FALSE(p.moveState().airborne);
    CHECK_FALSE(p.moveState().jumped);
    CHECK_FALSE(p.moveState().forward);
    CHECK_FALSE(p.moveState().backward);
    CHECK(p.moveState().airTime == 0.0f);
    CHECK(p.moveState().takeoffVelocity == glm::vec2{});
    // ... and the animation is back to standing.
    CHECK(p.animation() == anim::kStand);
    CHECK(p.animationLoops());
}

namespace {

// Flat water at `z` everywhere: the surface height for swimming and its triangles for the camera.
void flood(PlayerController& player, float z) {
    player.setLiquidFn([z](const glm::dvec2&) { return z; });
    player.setLiquidTrianglesFn(
        [z](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi, std::vector<CollisionTriangle>& out) {
            const float h = z - static_cast<float>(origin.z);
            const glm::vec3 a(lo.x, lo.y, h);
            const glm::vec3 b(hi.x, lo.y, h);
            const glm::vec3 c(hi.x, hi.y, h);
            const glm::vec3 d(lo.x, hi.y, h);
            for (const auto& t : {CollisionTriangle::make(a, b, c), CollisionTriangle::make(a, c, d)}) {
                if (t.has_value()) {
                    out.push_back(*t);
                }
            }
        });
}

constexpr double kWaterLift = 2.0 / 9.0; // 0x00A1EA24
const PlayerInput kIdle;                 // no keys held

} // namespace

TEST_CASE("player: under water the camera stops below the surface and keeps 2/9 yard from it (T-0215)") {
    TestWorld world;
    world.floor(-20.0);
    PlayerController player({0.0, 0.0, -10.0});
    flood(player, 0.0f);
    run(player, kIdle, world, 0.5f);
    REQUIRE(player.swimming());
    // Looking down from 15 yards back, the camera would be above the water; it stops at the surface
    // from below and then keeps 2/9 yard under it, as the client's (0x006061D0, Lake Everstill: 3 mm).
    player.setCameraPitch(-1.0f);
    player.setCameraDistance(15.0f);
    CHECK(player.camera(world.collide()).position.z == doctest::Approx(-kWaterLift).epsilon(1e-3));
}

TEST_CASE("player: at the surface the camera's pivot and the camera stay above the water (T-0215)") {
    TestWorld world;
    world.floor(-20.0);
    PlayerController player({0.0, 0.0, -1.6});
    flood(player, 0.0f);
    run(player, kIdle, world, 0.5f);
    REQUIRE(player.swimming());
    // Looking up, the camera sinks behind the head; the pivot is 2/9 yard above the water and the camera
    // ends at least that far above it, not in it.
    player.setCameraPitch(0.5f);
    const auto cam = player.camera(world.collide());
    CHECK(cam.position.z >= kWaterLift - 1e-3);
    CHECK(cam.position.z <= kWaterLift + 1e-3);
}

TEST_CASE("player: water below the feet does not move the camera (a bridge, T-0215)") {
    TestWorld world;
    world.floor(0.0);
    PlayerController dry({0.0, 0.0, 0.0});
    PlayerController bridge({0.0, 0.0, 0.0});
    flood(bridge, -15.0f);
    run(dry, kIdle, world, 0.5f);
    run(bridge, kIdle, world, 0.5f);
    const auto a = dry.camera(world.collide()).position;
    const auto b = bridge.camera(world.collide()).position;
    CHECK(glm::distance(a, b) < 1e-6);
}

TEST_CASE("player: diving from the surface turns the view to 5 degrees down (T-0215)") {
    TestWorld world;
    world.floor(-20.0);
    PlayerController player({0.0, 0.0, -1.6});
    flood(player, 0.0f);
    run(player, kIdle, world, 0.5f);
    player.setCameraPitch(-0.3f);
    const float before = player.camera(world.collide()).pitch;
    PlayerInput down;
    down.sink = true;
    run(player, down, world, 2.0f); // deeper than the body's height less 2/9: submerged
    // cameraSubmergeFinalPitch, 5 degrees, reached at cameraPitchSmoothSpeed (45 degrees a second).
    CHECK(before != doctest::Approx(glm::radians(-5.0f)));
    CHECK(player.camera(world.collide()).pitch == doctest::Approx(glm::radians(-5.0f)));
}

TEST_CASE("player: the swim pitch follows the steered view, level at the surface within 18 degrees (T-0237)") {
    // cameraDive (0x006023D0, Camera_Update @ 0x00606F90): steering with the mouse swims along the view, except
    // that at the surface a view less than cameraSubmergePitch (18 degrees) down keeps the stroke level; without
    // steering a pitch is levelled at the surface and kept under water (cameraSurfacePitch is 0). The pitch takes
    // the view's on a mouse move (0x005FBA60), so each new view gets a nudge of the mouse.
    TestWorld world;
    world.floor(-40.0);
    PlayerController player({0.0, 0.0, -1.6});
    flood(player, 0.0f);
    run(player, kIdle, world, 0.5f);
    REQUIRE(player.swimState() == SwimState::Surface);

    PlayerInput steer;
    steer.steer = steer.forward = true;
    PlayerInput nudge = steer;
    nudge.lookX = 1e-4f;
    player.setCameraPitch(glm::radians(-10.0f));
    const double z0 = player.position().z;
    player.update(0.016f, nudge, world.collide());
    run(player, steer, world, 0.5f);
    CHECK(player.swimPitch() == 0.0f);
    CHECK(player.moveState().pitch == 0.0f);
    CHECK(player.position().z == doctest::Approx(z0).epsilon(0.05));
    CHECK(player.position().x > 1.0);

    // 30 degrees down is past the dead zone: we dive along the view.
    player.setCameraPitch(glm::radians(-30.0f));
    player.update(0.016f, nudge, world.collide());
    CHECK(player.swimPitch() == doctest::Approx(glm::radians(-30.0f)));
    CHECK(player.moveState().pitch == doctest::Approx(glm::radians(-30.0f)));
    const glm::dvec3 start = player.position();
    run(player, steer, world, 1.0f);
    const glm::dvec3 way = player.position() - start;
    CHECK(way.z < -1.0);
    CHECK(std::atan2(-way.z, way.x) == doctest::Approx(glm::radians(30.0)).epsilon(0.02));
    REQUIRE(player.swimState() == SwimState::Under);
    // Going under turned the view to 5 degrees down; with no mouse move the stroke kept its own pitch.
    CHECK(player.camera(world.collide()).pitch == doctest::Approx(glm::radians(-5.0f)));

    // Under water, letting go of the mouse keeps the pitch: forward goes on down the same slope.
    PlayerInput ahead;
    ahead.forward = true;
    run(player, ahead, world, 0.5f);
    CHECK(player.swimPitch() == doctest::Approx(glm::radians(-30.0f)));

    // Steering up takes us back to the surface, where letting go of the mouse levels the stroke.
    player.setCameraPitch(glm::radians(40.0f));
    player.update(0.016f, nudge, world.collide());
    CHECK(player.swimPitch() == doctest::Approx(glm::radians(40.0f)));
    run(player, steer, world, 3.0f);
    CHECK(player.swimState() == SwimState::Surface);
    run(player, ahead, world, 0.2f);
    CHECK(player.swimPitch() == 0.0f);
}

namespace {

// A 40-degree slope up +y with a 0.6-yard band at 52 degrees across it (too steep to walk, low enough to
// climb as a step): the T-0216 hill in small.
TestWorld steepBandHill() {
    TestWorld world;
    const double t40 = std::tan(glm::radians(40.0));
    const double t52 = std::tan(glm::radians(52.0));
    const double y0 = 3.0;
    const double y1 = y0 + 0.6 / t52; // the band rises 0.6 yards
    const double z0 = y0 * t40;
    const double z1 = z0 + 0.6;
    const double z2 = z1 + (40.0 - y1) * t40;
    world.quad({-20, -10, -10 * t40}, {20, -10, -10 * t40}, {20, y0, z0}, {-20, y0, z0}, {0, -1, 1});
    world.quad({-20, y0, z0}, {20, y0, z0}, {20, y1, z1}, {-20, y1, z1}, {0, -1, 1});
    world.quad({-20, y1, z1}, {20, y1, z1}, {20, 40, z2}, {-20, 40, z2}, {0, -1, 1});
    return world;
}

// Runs up that hill for 2 s at frames of `dt`: where it ends and how many frames it was airborne.
std::pair<glm::dvec3, int> climbSteepBand(const TestWorld& world, float dt) {
    const auto collide = world.collide();
    PlayerController pc({0.0, 0.0, 0.0}, glm::radians(90.0f)); // facing +y, up the hill
    int airborne = 0;
    for (int i = 0; i < static_cast<int>(2.0f / dt); ++i) {
        pc.update(dt, forward(), collide);
        if (pc.airborne()) {
            ++airborne;
        }
    }
    return {pc.position(), airborne};
}

} // namespace

TEST_CASE("player: a steep band on a hill is climbed the same way at 60 and at 200 fps (T-0216)") {
    // The client's step-up is a climb over several frames (movement flag 0x4000000); stepping the whole
    // way up in one frame made the outcome depend on the frame rate (airborne and drifting sideways).
    const TestWorld world = steepBandHill();
    const auto [end60, air60] = climbSteepBand(world, 1.0f / 60.0f);
    const auto [end200, air200] = climbSteepBand(world, 1.0f / 200.0f);
    CHECK(end60.y > 8.0); // past the band
    CHECK(std::abs(end60.x) < 0.05);
    CHECK(std::abs(end200.x) < 0.05);
    CHECK(glm::distance(end60, end200) < 0.3);
    CHECK(air60 == 0);
    CHECK(air200 == 0);
}

// Flying (T-0203), against the original's packets (capture 2026-11-02-204223): with canFly the jump key takes off
// and ascends at the flight speed (3.5 yards a 0.5 s heartbeat), forward with ascend climbs at 45 degrees at that
// speed (4.95 + 4.95 a second), backward is the flight-back speed (4.5), and losing canFly in the air is a fall.
TEST_CASE("player: flying ascends, climbs and falls as the original does (T-0203)") {
    TestWorld world;
    world.floor(0.0);
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    pc.canFly = true;
    PlayerInput up;
    up.jump = true;
    run(pc, up, world, 1.0f);
    CHECK(pc.flying());
    CHECK(pc.moveState().flying);
    CHECK(pc.moveState().rising);
    CHECK(pc.position().z == doctest::Approx(PlayerController::kFlightSpeed).epsilon(0.02));
    CHECK(pc.position().x == doctest::Approx(0.0));

    const double z0 = pc.position().z;
    PlayerInput climb = up;
    climb.forward = true;
    run(pc, climb, world, 1.0f);
    // On foot the original flies with the swim animations: the Swim set moving (CGUnit_C_MoveAnimation), SwimIdle
    // hovering or only rising (the chooser's fallback 0x0071E340; T-0318).
    CHECK(pc.animation() == anim::kSwim);
    const double side = PlayerController::kFlightSpeed / std::numbers::sqrt2;
    CHECK(pc.position().x == doctest::Approx(side).epsilon(0.02));
    CHECK(pc.position().z - z0 == doctest::Approx(side).epsilon(0.02));

    const PlayerInput hover; // nothing held: we stay where we are, no gravity
    const double z1 = pc.position().z;
    run(pc, hover, world, 1.0f);
    CHECK(pc.position().z == doctest::Approx(z1));
    CHECK_FALSE(pc.airborne());
    CHECK(pc.animation() == anim::kSwimIdle);

    const double x1 = pc.position().x;
    PlayerInput back;
    back.backward = true;
    run(pc, back, world, 1.0f);
    CHECK(x1 - pc.position().x == doctest::Approx(PlayerController::kFlightBackSpeed).epsilon(0.02));
    CHECK(pc.animation() == anim::kSwimBackwards);

    pc.canFly = false;
    run(pc, hover, world, 0.1f);
    CHECK_FALSE(pc.flying());
    CHECK(pc.airborne());
}

TEST_CASE("player: swimming goes at the swim speed, up and down too (T-0203)") {
    TestWorld lake;
    lake.floor(-50.0);
    PlayerController pc({0.0, 0.0, -10.0}, 0.0f);
    pc.setLiquidFn([](const glm::dvec2&) -> std::optional<float> { return 0.0f; });
    const PlayerInput idle;
    run(pc, idle, lake, 0.1f);
    REQUIRE(pc.swimming());
    run(pc, forward(), lake, 1.0f);
    CHECK(pc.position().x == doctest::Approx(PlayerController::kSwimSpeed).epsilon(0.03));
    const double z0 = pc.position().z;
    PlayerInput sink;
    sink.sink = true;
    run(pc, sink, lake, 1.0f);
    CHECK(z0 - pc.position().z == doctest::Approx(PlayerController::kSwimSpeed).epsilon(0.03));
}

TEST_CASE("player: hovering floats at the hover height, closing on it at 3.5 yards a second (T-0081)") {
    // orig: CMovement_HoverStep 0x00762980: the vertical step is the hover height minus the ground's distance below,
    // clamped to dt * 3.5 (0x00A37F90); no ground within twice the hover height is a fall; the jump key does nothing.
    TestWorld world;
    world.floor(0.0, -50.0, 10.0);
    world.floor(-10.0, 10.0, 50.0);
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    pc.hover = true;
    pc.hoverHeight = 1.0f;
    const auto collide = world.collide();
    pc.update(0.1f, kNoKeys, collide);
    CHECK(pc.position().z == doctest::Approx(0.35).epsilon(0.01));
    run(pc, kNoKeys, world, 1.0f);
    CHECK(pc.position().z == doctest::Approx(1.0).epsilon(0.01));
    CHECK_FALSE(pc.airborne());

    PlayerInput jump;
    jump.jump = true;
    run(pc, jump, world, 0.5f);
    CHECK_FALSE(pc.airborne());
    CHECK(pc.position().z == doctest::Approx(1.0).epsilon(0.01));

    // Walking keeps the height; off the edge there is nothing within 2 yards below: a fall, then the hover again.
    run(pc, forward(), world, 1.0f);
    CHECK(pc.position().x == doctest::Approx(PlayerController::kRunSpeed).epsilon(0.02));
    CHECK(pc.position().z == doctest::Approx(1.0).epsilon(0.01));
    bool fell = false;
    for (int i = 0; i < 120; ++i) {
        pc.update(1.0f / 60.0f, forward(), collide);
        fell = fell || pc.airborne();
    }
    CHECK(fell);
    run(pc, kNoKeys, world, 2.0f);
    CHECK_FALSE(pc.airborne());
    CHECK(pc.position().z == doctest::Approx(-9.0).epsilon(0.01));
}

TEST_CASE("player: a flier stops at the water's surface and under the flight ceiling (T-0081)") {
    // orig: CMovement_CollisionQueryFlags 0x0075E3D0 gives a flier 0x20000 (the liquids, facing up as they are) and
    // 0x200 (the MFBO flight bounds) besides the world.
    TestWorld world;
    world.floor(-30.0);
    TestWorld water; // facing down, as World::liquidCollisionTriangles gives the terrain's: a flier's face up
    water.quad({-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}, {0, 0, -1});
    TestWorld ceiling;
    ceiling.quad({-50, -50, 20}, {50, -50, 20}, {50, 50, 20}, {-50, 50, 20}, {0, 0, -1});
    const auto liquid = water.collide();
    const auto bounds = ceiling.collide();
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    pc.setLiquidCollisionFn([&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                std::vector<CollisionTriangle>& out) { liquid(origin, lo, hi, out); });
    pc.setFlightBoundsFn([&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                             std::vector<CollisionTriangle>& out) { bounds(origin, lo, hi, out); });
    pc.canFly = true;
    PlayerInput up;
    up.jump = true;
    run(pc, up, world, 0.1f);
    REQUIRE(pc.flying());
    run(pc, up, world, 3.0f);
    INFO("z ", pc.position().z);
    CHECK(pc.position().z < 20.0 - pc.shape().height);
    CHECK(pc.position().z > 20.0 - pc.shape().height - 0.01);

    PlayerInput down;
    down.sink = true;
    run(pc, down, world, 5.0f);
    CHECK(pc.flying());
    CHECK(pc.position().z == doctest::Approx(0.0).epsilon(0.01));
}

TEST_CASE("player: MovementFlags2 0x4000 drops only the liquids from a flier's query (T-0465)") {
    // orig: CMovement_CollisionQueryFlags 0x0075E3D0 returns base|0x20200 for a flier, but base|0x200 when
    // MovementFlags2 0x4000 is set (move events 0x38/0x39, CGUnit_ApplyMoveEvent 0x006ED0F0). Our liquid surface
    // is at z = 0 and the MFBO ceiling at z = 20; only the first may disappear.
    TestWorld world;
    world.floor(-30.0);
    TestWorld water;
    water.quad({-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}, {0, 0, -1});
    TestWorld ceiling;
    ceiling.quad({-50, -50, 20}, {50, -50, 20}, {50, 50, 20}, {-50, 50, 20}, {0, 0, -1});
    const auto liquid = water.collide();
    const auto bounds = ceiling.collide();
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    pc.setLiquidCollisionFn([&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                std::vector<CollisionTriangle>& out) { liquid(origin, lo, hi, out); });
    pc.setFlightBoundsFn([&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                             std::vector<CollisionTriangle>& out) { bounds(origin, lo, hi, out); });
    pc.canFly = true;
    pc.canTransitionSwimFly = true; // SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY
    PlayerInput up;
    up.jump = true;
    run(pc, up, world, 0.1f);
    REQUIRE(pc.flying());

    PlayerInput down;
    down.sink = true;
    run(pc, down, world, 2.0f);
    INFO("z after diving through the liquid ", pc.position().z);
    CHECK(pc.position().z < -0.5f);  // no liquid surface to stop on
    CHECK(pc.position().z > -28.0f); // the floor is still there

    // The flight bounds' ceiling is kept: the 0x200 bit does not depend on MovementFlags2.
    run(pc, up, world, 6.0f);
    INFO("z at the flight ceiling ", pc.position().z);
    CHECK(pc.position().z < 20.0f - pc.shape().height);
    CHECK(pc.position().z > 20.0f - pc.shape().height - 0.01f);

    // Clearing the bit (SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY) restores the surface.
    pc.canTransitionSwimFly = false;
    run(pc, down, world, 8.0f);
    CHECK(pc.flying());
    CHECK(pc.position().z == doctest::Approx(0.0).epsilon(0.01));
}

TEST_CASE("player: water walking makes flag-4 liquid surfaces walkable ground (T-0464)") {
    // orig: query flag 0x10000 adds only LiquidType flag-4 instances (0x007A5A60 / 0x007C94B0) as ground for the
    // ground step. Our grid supplies the filter; this test supplies the already-filtered, up-facing surface.
    TestWorld world;
    world.floor(-10.0);
    TestWorld surface; // up-facing, as gatherWaterWalkCollision turns our liquid triangles
    surface.quad({-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}, {0, 0, 1});
    const auto liquid = surface.collide();
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    pc.setWaterWalkCollisionFn([&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                   std::vector<CollisionTriangle>& out) { liquid(origin, lo, hi, out); });

    // Without the server's WaterWalking flag the liquid is not in the query: we fall to the lake bed.
    run(pc, forward(), world, 1.0f);
    INFO("z without water walking ", pc.position().z);
    CHECK(pc.position().z < -5.0f);
    CHECK(pc.position().z > -10.1f);

    // With it, the surface is ground: the walk stays on it at z = 0.
    pc.teleport({0.0, 0.0, 0.0}, 0.0f);
    pc.waterWalking = true;
    run(pc, forward(), world, 1.0f);
    INFO("z while water walking ", pc.position().z);
    CHECK(pc.position().z == doctest::Approx(0.0f).epsilon(0.01));
    CHECK(pc.position().x > 5.0f);
    CHECK_FALSE(pc.swimming());

    // SMSG_MOVE_LAND_WALK takes the surface away again.
    pc.waterWalking = false;
    run(pc, kNoKeys, world, 1.0f);
    CHECK(pc.position().z == doctest::Approx(-10.0f).epsilon(0.1));
}

// T-0420: Camera_Update's fade of the unit it looks at (0x00606F90 -> 0x004F8660). Expected bytes from the formula
// evaluated separately (float32 steps, the x87 cosine blend, round to even): 1.8315 yards past the 0.2 near clip is
// the start, 1/360 the end; looking up past 68 degrees from under the pivot height divides the start by
// ((pi/2 - pitch) x 2.6043)^2.
TEST_CASE("camera: the fade as the camera closes in on the unit") {
    using ow::world::cameraProximityFade;
    CHECK(cameraProximityFade(2.1f, 0.0f, 1.7f) == 255);
    CHECK(cameraProximityFade(0.2f, 0.0f, 1.7f) == 0);
    CHECK(cameraProximityFade(1.1f, 0.0f, 1.7f) == 124);
    CHECK(cameraProximityFade(0.5f, 0.0f, 1.7f) == 16);
    CHECK(cameraProximityFade(1.0f, 1.4f, 1.7463f) == 5); // steep: the start is 9.26 yards
    CHECK(cameraProximityFade(1.0f, 1.4f, 0.5f) == 102);  // above the pivot height: no stretch
}
