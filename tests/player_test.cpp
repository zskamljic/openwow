#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/net/move_speeds.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/player.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>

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
        const float row = static_cast<float>(i / 17) + (inner ? 0.5f : 0.0f);
        const float col = static_cast<float>(inner ? rem - 9 : rem) + (inner ? 0.5f : 0.0f);
        h[static_cast<std::size_t>(i)] = 0.5f * row + 0.25f * col;
    }
    for (float row : {0.0f, 0.3f, 1.5f, 3.9f, 7.99f, 8.0f})
        for (float col : {0.0f, 0.7f, 2.5f, 6.1f, 8.0f}) {
            const auto z = ow::formats::terrainHeight(pos, h, 0, pos[0] - row * kUnitSize, pos[1] - col * kUnitSize);
            REQUIRE(z.has_value());
            CHECK(*z == doctest::Approx(10.0f + 0.5f * row + 0.25f * col).epsilon(1e-4));
        }
    // Outside the chunk / in a hole.
    CHECK_FALSE(ow::formats::terrainHeight(pos, h, 0, pos[0] + 1.0f, pos[1]).has_value());
    CHECK_FALSE(ow::formats::terrainHeight(pos, h, 0x1, pos[0] - 1.0f, pos[1] - 1.0f).has_value());
    // A raised inner vertex: the centre of its cell takes exactly that height.
    h.fill(0.0f);
    h[9] = 4.0f; // inner vertex of cell (0, 0)
    CHECK(*ow::formats::terrainHeight(pos, h, 0, pos[0] - 0.5f * kUnitSize, pos[1] - 0.5f * kUnitSize) ==
          doctest::Approx(14.0f));
    CHECK(*ow::formats::terrainHeight(pos, h, 0, pos[0], pos[1]) == doctest::Approx(10.0f));
}

TEST_CASE("terrain: heights at the vertices of a real chunk" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    auto adt = ow::formats::parseAdt(*fs.read(ow::formats::adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());
    for (const auto& c : adt->chunks) {
        if (c.holes != 0) continue;
        for (int i = 0; i < kChunkVertices; i += 7) {
            const auto p = c.vertexPosition(i);
            const auto z = c.heightAt(p[0], p[1]);
            REQUIRE(z.has_value());
            CHECK(*z == doctest::Approx(p[2]).epsilon(1e-4));
        }
    }
}

namespace {
PlayerController::GroundFn flatGround(double height) {
    return [height](const glm::dvec3& p, double stepUp) -> std::optional<double> {
        if (height <= p.z + stepUp) return height;
        return std::nullopt;
    };
}
void run(PlayerController& pc, const PlayerInput& in, const PlayerController::GroundFn& g, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i) pc.update(1.0f / 60.0f, in, g);
}
} // namespace

TEST_CASE("player: running, walking backwards, turning") {
    const auto ground = flatGround(5.0);
    PlayerController pc({0.0, 0.0, 5.0}, 0.0f);
    PlayerInput in;
    in.forward = true;
    run(pc, in, ground, 1.0f);
    CHECK(pc.position().x == doctest::Approx(PlayerController::kRunSpeed).epsilon(0.01));
    CHECK(pc.position().z == doctest::Approx(5.0));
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
    CHECK(pc.animation() == anim::kStand);

    in = {};
    in.strafeLeft = true; // facing -x now, so left is -y
    const auto before = pc.position();
    run(pc, in, ground, 1.0f);
    CHECK(pc.position().y - before.y == doctest::Approx(-PlayerController::kRunSpeed).epsilon(0.02));
    CHECK(pc.animation() == anim::kShuffleLeft);
}

TEST_CASE("player: jumping and falling") {
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    PlayerInput in;
    in.jump = true;
    pc.update(1.0f / 60.0f, in, flatGround(0.0));
    CHECK(pc.airborne());
    CHECK(pc.animation() == anim::kJumpStart);
    in.jump = false;
    // Peak height v^2 / 2g ~ 1.64 yards, airtime 2v/g ~ 0.82 s.
    double peak = 0.0;
    float t = 0.0f;
    while (pc.airborne() && t < 3.0f) {
        pc.update(1.0f / 60.0f, in, flatGround(0.0));
        peak = std::max(peak, pc.position().z);
        t += 1.0f / 60.0f;
    }
    CHECK_FALSE(pc.airborne());
    CHECK(peak == doctest::Approx(1.64).epsilon(0.05));
    CHECK(t == doctest::Approx(0.82).epsilon(0.05));
    CHECK(pc.animation() == anim::kJumpEnd);
    CHECK(pc.position().z == doctest::Approx(0.0));

    // Running off a 5-yard ledge falls (no jump animation) and lands below.
    const PlayerController::GroundFn ledge = [](const glm::dvec3& p, double stepUp) -> std::optional<double> {
        const double h = p.x < 2.0 ? 5.0 : 0.0;
        if (h <= p.z + stepUp) return h;
        return std::nullopt;
    };
    PlayerController faller({0.0, 0.0, 5.0}, 0.0f);
    PlayerInput fwd;
    fwd.forward = true;
    bool sawFall = false;
    for (int i = 0; i < 120; ++i) {
        faller.update(1.0f / 60.0f, fwd, ledge);
        sawFall |= faller.animation() == anim::kFall;
    }
    CHECK(sawFall);
    CHECK_FALSE(faller.airborne());
    CHECK(faller.position().z == doctest::Approx(0.0));
}

TEST_CASE("player: no climbing while standing still, steps while moving") {
    // Surfaces every 0.5 yards up to 10 (like ledges on a wall): standing must not climb them.
    const PlayerController::GroundFn stacked = [](const glm::dvec3& p, double stepUp) -> std::optional<double> {
        const double top = std::min(10.0, std::floor((p.z + stepUp) * 2.0) / 2.0);
        return top >= 0.0 ? std::optional<double>(top) : std::nullopt;
    };
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    run(pc, {}, stacked, 1.0f);
    CHECK(pc.position().z == doctest::Approx(0.0));
}

TEST_CASE("player: a jump into rising terrain lands on it instead of falling beneath it") {
    // Terrain steps from 0 to 3 yards at x = 2 (a cliff the step-up can't take).
    const auto terrainAt = [](double x, double) { return x < 2.0 ? 0.0 : 3.0; };
    const PlayerController::GroundFn ground = [&](const glm::dvec3& p, double stepUp) -> std::optional<double> {
        const double h = terrainAt(p.x, p.y);
        if (h <= p.z + stepUp) return h;
        return std::nullopt; // the only surface is above the limit: nothing below
    };
    PlayerInput in;
    in.forward = in.jump = true;

    PlayerController falls({0.0, 0.0, 0.0}, 0.0f);
    PlayerController lands({0.0, 0.0, 0.0}, 0.0f);
    const PlayerController::TerrainFn terrain = [&](double x, double y) -> std::optional<double> {
        return terrainAt(x, y);
    };
    for (int i = 0; i < 300; ++i) { // 5 s
        falls.update(1.0f / 60.0f, in, ground);
        lands.update(1.0f / 60.0f, in, ground, terrain);
    }
    CHECK(falls.position().z < -10.0); // what happened online before the terrain guard
    CHECK(lands.position().x > 2.0);
    CHECK(lands.position().z >= 3.0 - 0.1);

    // Below the terrain (a cave under it) the guard does nothing.
    PlayerController cave({5.0, 0.0, -20.0}, 0.0f);
    const PlayerController::GroundFn caveFloor = [](const glm::dvec3&, double) -> std::optional<double> {
        return -20.0;
    };
    in.jump = false;
    for (int i = 0; i < 60; ++i) cave.update(1.0f / 60.0f, in, caveFloor, terrain);
    CHECK(cave.position().z == doctest::Approx(-20.0));
}

TEST_CASE("player: the controller's speed defaults are the client's") {
    // player.hpp keeps these four as literals so ow_world need not depend on ow/net. This is the
    // test that makes the duplication safe: it fails the moment they drift from the one copy in
    // net::kDefaultMoveSpeeds.
    const ow::net::MoveSpeeds d = ow::net::kDefaultMoveSpeeds;
    CHECK(PlayerController::kWalkSpeed == doctest::Approx(d.walk));
    CHECK(PlayerController::kRunSpeed == doctest::Approx(d.run));
    CHECK(PlayerController::kBackwardSpeed == doctest::Approx(d.runBack));
    CHECK(PlayerController::kTurnRate == doctest::Approx(d.turnRate));

    // And a fresh controller starts at those defaults.
    const PlayerController pc;
    CHECK(pc.walkSpeed == doctest::Approx(d.walk));
    CHECK(pc.runSpeed == doctest::Approx(d.run));
    CHECK(pc.backwardSpeed == doctest::Approx(d.runBack));
    CHECK(pc.turnRate == doctest::Approx(d.turnRate));
}

TEST_CASE("net: MoveSpeeds::at walks the nine floats in wire order") {
    ow::net::MoveSpeeds s;
    const float values[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    for (std::size_t i = 0; i < 9; ++i) s.setAt(i, values[i]);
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
