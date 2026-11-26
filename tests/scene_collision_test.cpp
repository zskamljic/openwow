// Collision and floor queries on real models, without a GPU (T-0178): Northshire Abbey's WMO, an Elwynn
// stone fence and the Elwynn terrain tile 32_48. Each query is checked against a brute-force reading
// of the same geometry (every BSP face, every triangle), not against itself.
#include "ow/formats/adt.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/player.hpp"
#include "ow/world/scene_collision.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <optional>
#include <set>
#include <vector>

using namespace ow::world;

namespace {

constexpr const char* kAbbey = R"(World\wmo\Azeroth\Buildings\NSabbey\NSabbey.wmo)";
constexpr const char* kFence = R"(World\AZEROTH\ELWYNN\PASSIVEDOODADS\ELWYNNFENCES\ElwynnStoneFence.m2)";

// The highest triangle at or below `p` (model space) of every group holding p in x/y, from all the faces
// the group's BSP lists, walked without the tree; each group's search starts at most at its top.
std::optional<float> bruteFloor(const WmoCollision& wmo, const glm::vec3& p) {
    std::optional<float> best;
    for (const auto& g : wmo.groups) {
        const auto& b = g.bounds;
        if (p.x < b[0] || p.y < b[1] || p.x > b[3] || p.y > b[4] || p.z < b[2]) {
            continue;
        }
        const float top = std::min(p.z, b[5]);
        for (const auto face : std::set<std::uint16_t>(g.bspFaces.begin(), g.bspFaces.end())) {
            const std::size_t i = std::size_t{face} * 3;
            if (i + 2 >= g.indices.size()) {
                continue;
            }
            const auto& a = g.positions[g.indices[i]];
            const auto& v = g.positions[g.indices[i + 1]];
            const auto& c = g.positions[g.indices[i + 2]];
            const float d = (v[1] - c[1]) * (a[0] - c[0]) + (c[0] - v[0]) * (a[1] - c[1]);
            if (std::abs(d) < 1e-6f) {
                continue;
            }
            const float s = ((v[1] - c[1]) * (p.x - c[0]) + (c[0] - v[0]) * (p.y - c[1])) / d;
            const float t = ((c[1] - a[1]) * (p.x - c[0]) + (a[0] - c[0]) * (p.y - c[1])) / d;
            if (s < 0.0f || t < 0.0f || s + t > 1.0f) {
                continue;
            }
            const float z = s * a[2] + t * v[2] + (1.0f - s - t) * c[2];
            if (z <= top && (!best || z > *best)) {
                best = z;
            }
        }
    }
    return best;
}

// The highest of `triangles` straight below (0, 0, 0): they are relative to the query's origin.
std::optional<float> floorUnderOrigin(const std::vector<CollisionTriangle>& triangles) {
    std::optional<float> best;
    for (const auto& t : triangles) {
        const auto& a = t.v[0];
        const auto& b = t.v[1];
        const auto& c = t.v[2];
        const float d = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
        if (std::abs(d) < 1e-9f) {
            continue;
        }
        const float s = ((b.y - c.y) * -c.x + (c.x - b.x) * -c.y) / d;
        const float u = ((c.y - a.y) * -c.x + (a.x - c.x) * -c.y) / d;
        if (s < -1e-5f || u < -1e-5f || s + u > 1.0f + 1e-5f) {
            continue;
        }
        const float z = s * a.z + u * b.z + (1.0f - s - u) * c.z;
        if (z <= 1e-3f && (!best || z > *best)) {
            best = z;
        }
    }
    return best;
}

Placement turned(const glm::dvec3& position, float degrees) {
    return {
        .position = position,
        .rotation = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(degrees), glm::vec3(0, 0, 1))),
    };
}

// The rotation entries are sines and cosines of degrees, so the basis-vector checks compare
// with a length tolerance rather than exactly.
bool close(const glm::vec3& a, const glm::vec3& b, float tol = 1e-4f) { return glm::length(a - b) < tol; }

} // namespace

TEST_CASE("scene collision: an ADT placement converts to the world's corner-origin convention") {
    // Placement space has the map corner at its origin with x/z south/east-ish; our world is
    // centred on the middle of the map: position (x, y = up, z) lands at
    // (32 tiles - z, 32 tiles - x, y). With no rotation the model's x and z point the other way
    // around, which is what the 180 in the composition accounts for.
    const float A = 32.0f * ow::formats::kTileSize;
    const auto still = placementToWorld({100.0f, 4.0f, 200.0f}, {0.0f, 0.0f, 0.0f});
    CHECK(still.position.x == doctest::Approx(A - 200.0));
    CHECK(still.position.y == doctest::Approx(A - 100.0));
    CHECK(still.position.z == doctest::Approx(4.0));
    CHECK(close(still.rotation * glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0)));
    CHECK(close(still.rotation * glm::vec3(0, 1, 0), glm::vec3(0, -1, 0)));
    CHECK(close(still.rotation * glm::vec3(0, 0, 1), glm::vec3(0, 0, 1)));

    // rotDeg = (90, 0, 0): Rz(180) * Ry(90). Applied by hand from the same convention:
    // x_hat -> Ry90 -> -z_hat -> Rz180 -> -z_hat; y_hat -> -y_hat; z_hat -> -x_hat.
    const auto aboutX = placementToWorld({}, {90.0f, 0.0f, 0.0f});
    CHECK(close(aboutX.rotation * glm::vec3(1, 0, 0), glm::vec3(0, 0, -1)));
    CHECK(close(aboutX.rotation * glm::vec3(0, 1, 0), glm::vec3(0, -1, 0)));
    CHECK(close(aboutX.rotation * glm::vec3(0, 0, 1), glm::vec3(-1, 0, 0)));

    // rotDeg = (0, 0, 90): only Rx(90) turns, then the ever-present Rz(180):
    // x_hat -> x_hat -> -x_hat; y_hat -> z_hat -> z_hat; z_hat -> -y_hat -> y_hat.
    const auto aboutZ = placementToWorld({}, {0.0f, 0.0f, 90.0f});
    CHECK(close(aboutZ.rotation * glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0)));
    CHECK(close(aboutZ.rotation * glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)));
    CHECK(close(aboutZ.rotation * glm::vec3(0, 0, 1), glm::vec3(0, 1, 0)));
}

TEST_CASE("scene collision: Northshire Abbey's floors, through the BSP and placed" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto abbey = loadWmoCollision(fs, kAbbey);
    REQUIRE(abbey);
    CHECK(abbey->groups.size() == 14);
    CHECK(abbey->groupSlot.size() == 14);

    // A grid over the building at three heights: the BSP walk finds what every face says.
    const Placement here;
    const auto at = turned({-8900.0, -150.0, 100.0}, 90.0f);
    int floors = 0;
    for (int i = 0; i < 25; ++i) {     // x from -34 to 54.8 in steps of 3.7
        for (int j = 0; j < 29; ++j) { // y from -52 to 34.8 in steps of 3.1
            for (const float z : {5.0f, 20.0f, 60.0f}) {
                const glm::vec3 p(-34.0f + (3.7f * static_cast<float>(i)), -52.0f + (3.1f * static_cast<float>(j)), z);
                const auto expected = bruteFloor(*abbey, p);
                const auto floor = floorBelow(*abbey, here, glm::dvec3(p));
                REQUIRE(floor.has_value() == expected.has_value());
                if (!floor) {
                    continue;
                }
                ++floors;
                CHECK(*floor == doctest::Approx(*expected).epsilon(1e-4));
                // The same building turned and moved: the same floor, moved with it.
                const auto placed = floorBelow(*abbey, at, at.position + glm::dvec3(at.rotation * p));
                REQUIRE(placed);
                CHECK(*placed == doctest::Approx(at.position.z + *expected).epsilon(1e-6));
            }
        }
    }
    CHECK(floors > 500);
    CHECK_FALSE(floorBelow(*abbey, here, {200.0, 0.0, 10.0})); // outside the building
    CHECK_FALSE(floorBelow(*abbey, here, {0.0, 0.0, -5.0}));   // under it
}

TEST_CASE("scene collision: the walls and floor around a point in the abbey" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto abbey = loadWmoCollision(fs, kAbbey);
    REQUIRE(abbey);
    const auto at = turned({-8900.0, -150.0, 100.0}, 90.0f);
    const glm::vec3 local(-8.45f, 9.95f, 12.7f);
    const auto floor = floorBelow(*abbey, at, at.position + glm::dvec3(at.rotation * local));
    REQUIRE(floor);
    // A unit's box on that floor: its triangles include the floor right under it, facing up.
    const glm::dvec3 origin = at.position + glm::dvec3(at.rotation * glm::vec3(local.x, local.y, 0.0f));
    const glm::dvec3 feet(origin.x, origin.y, *floor);
    std::vector<CollisionTriangle> near;
    collisionTriangles(*abbey, at, feet, {-1.0f, -1.0f, -0.5f}, {1.0f, 1.0f, 2.0f}, near);
    REQUIRE_FALSE(near.empty());
    const auto under = floorUnderOrigin(near);
    REQUIRE(under);
    CHECK(*under == doctest::Approx(0.0f).epsilon(1e-3));
    // Far from the building: nothing.
    std::vector<CollisionTriangle> none;
    collisionTriangles(*abbey, at, feet + glm::dvec3(500.0, 0.0, 0.0), {-1.0f, -1.0f, -0.5f}, {1.0f, 1.0f, 2.0f}, none);
    CHECK(none.empty());
}

TEST_CASE("scene collision: a knockback into Northshire Abbey's side door slides instead of stalling (T-0354)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto abbey = loadWmoCollision(fs, kAbbey);
    REQUIRE(abbey);

    // MODF of ADT 32_48: NSABBEY.WMO, rotation -201.5 degrees, placement position (17244.963, 80.067, 25963.666).
    const auto at = placementToWorld({17244.963f, 80.067f, 25963.666f}, {0.0f, -201.5f, 0.0f});
    CHECK(at.position.x == doctest::Approx(-8897.0).epsilon(1e-4));
    CHECK(at.position.y == doctest::Approx(-178.297).epsilon(1e-4));
    CHECK(at.position.z == doctest::Approx(80.067).epsilon(1e-4));
    // The repro point (outside the side door), and the knockback as SMSG_MOVE_KNOCK_BACK sent it: the temporary
    // caster at (-8851.60, -194.06) gives cos 0.5918, sin 0.8058, xy 50, z -15 (up).
    const glm::dvec3 start(-8848.54, -189.90, 89.31);
    const glm::vec3 dir(0.5918f, 0.8058f, 0.0f);
    const auto floor = floorBelow(*abbey, at, start);
    REQUIRE(floor);
    CHECK(*floor == doctest::Approx(88.512).epsilon(1e-3));

    std::vector<CollisionTriangle> near;
    collisionTriangles(*abbey, at, start, {-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 3.0f}, near);
    REQUIRE_FALSE(near.empty());
    // The shape already touches the wall: the sweep's first contact is at distance zero, and its normal points
    // back out of the wall. The old projection of the remaining motion onto this plane pressed into it again.
    const auto hit = sweep(ConvexShape::unit({}), {0.0f, 0.0f, 0.0f}, dir, 1.0f, near);
    REQUIRE(hit);
    CHECK(hit->distance == doctest::Approx(0.0).epsilon(1e-5));
    CHECK(close(hit->normal, {-0.930423f, 0.366486f, -0.001314f}, 1e-3f));
    const auto slide = fallSlide(*hit, near, dir, hit->distance, 1.0f, {0.0f, 0.0f, 0.0f});
    CHECK(slide.z == doctest::Approx(0.0));
    CHECK(slide.x < 0.0f);
    CHECK(slide.y > 0.0f);
    CHECK(glm::length(glm::vec2(slide)) == doctest::Approx(0.2567).epsilon(0.01));

    // Six frames of the packet's knockback: the slide carries us several yards clear of the wall and upwards,
    // where the old port stayed at the first zero-distance contact and landed where it began.
    // Named (not `{}` inline): readability-trailing-comma misreads an empty braced argument before a comma.
    const PlayerInput noKeys{};
    PlayerController player(start, 5.829f);
    player.knockBack({0.5918f, 0.8058f}, 50.0f, -15.0f);
    const auto collide = [&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                             std::vector<CollisionTriangle>& out) {
        collisionTriangles(*abbey, at, origin, lo, hi, out);
        return true;
    };
    for (int i = 0; i < 6; ++i) {
        player.update(1.0f / 60.0f, noKeys, collide);
    }
    const auto delta = player.position() - start;
    CHECK(player.airborne());
    CHECK(delta.x > 1.0);
    CHECK(delta.y > 3.0);
    CHECK(delta.z > 1.0);
    CHECK(glm::length(glm::dvec2(delta.x, delta.y)) > 4.0);

    // The like-for-like repro: a temp caster at (-8849.51, -186.02) sends the same knockback with
    // cos 0.2425 / sin -0.9701 (both clients' captures, 2026-11-26). Its first wall contact sends us along -x/-y
    // instead of into the second wall; six frames clear the door rather than ending at the contact.
    PlayerController likeForLike(start, 5.829f);
    likeForLike.knockBack({0.2425f, -0.9701f}, 50.0f, -15.0f);
    for (int i = 0; i < 6; ++i) {
        likeForLike.update(1.0f / 60.0f, noKeys, collide);
    }
    const auto moved = likeForLike.position() - start;
    // The original's same-packet capture (2026-11-26-161001.owpk) has only three positions after the knockback.
    // Decoded from the packets' MovementInfo payloads (byte 13, byte 17 in the ACK), not from our client:
    // 274.991 s ACK (-8848.5400, -189.9000, 89.3100), 276.001 s FALL_RESET (-8848.6318, -190.1281, 89.9654),
    // 277.011 s FALL_LAND (-8851.7754, -189.2930, 89.3144). There is no packet at the six-frame mark: the
    // original lands only 3.29 yd from the start, with y +0.61, so `moved.y < -3` and `length > 4` were T-0354's
    // own six-frame output (our live T-0354 capture landed at (-8861.84, -194.67)), not the client's.
    // Instead bound the six-frame state by the decoded FALL_RESET point using the original's own subsequent
    // reset-to-land travel, 3.317 yd (rounded up to 3.32 for the packets' float precision); T-0354's slide
    // was ~10.5 yd from that point. The signs are those of the original's reset delta (-0.09, -0.23, +0.66).
    // This is a regression bound, not a claim that our path matches: the missing FallSweep restart is in
    // docs/protocol/movement.md.
    CHECK(likeForLike.airborne());
    CHECK(moved.x < 0.0);
    CHECK(moved.y < 0.0);
    CHECK(moved.z > 0.0);
    CHECK(glm::length(likeForLike.position() - glm::dvec3(-8848.631836, -190.128052, 89.965424)) <= 3.32);
}

TEST_CASE("scene collision: an Elwynn stone fence, scaled and moved" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto fence = loadM2Collision(fs, kFence);
    REQUIRE(fence);
    CHECK(fence->triangles.size() == 52 * 3);
    CHECK(fence->boundsMax.y == doctest::Approx(5.573f).epsilon(1e-3)); // 5.6 yards long, along y
    CHECK(fence->boundsMax.z == doctest::Approx(1.285f).epsilon(1e-3));

    const glm::dvec3 position(-8900.0, -150.0, 50.0);
    const glm::mat3 twice(2.0f);
    const glm::vec3 local(0.0f, 2.8f, 3.0f); // above the middle of the wall
    const auto top = floorBelow(*fence, glm::dvec3(0.0), glm::mat3(1.0f), glm::dvec3(local));
    REQUIRE(top);
    CHECK(*top > 1.0);
    CHECK(*top <= 1.2851);
    const auto scaled = floorBelow(*fence, position, twice, position + glm::dvec3(twice * local));
    REQUIRE(scaled);
    CHECK(*scaled == doctest::Approx(position.z + 2.0 * *top));
    CHECK_FALSE(floorBelow(*fence, position, twice, position + glm::dvec3(5.0, 2.8, 3.0))); // beside it

    // A box straddling the wall gets its triangles, the same ones the floor came from.
    std::vector<CollisionTriangle> near;
    const glm::dvec3 origin(position.x, position.y + 5.6, position.z + 2.0 * *top);
    collisionTriangles(*fence, position, twice, origin, {-1.0f, -1.0f, -0.5f}, {1.0f, 1.0f, 1.0f}, near);
    REQUIRE_FALSE(near.empty());
    const auto under = floorUnderOrigin(near);
    REQUIRE(under);
    CHECK(*under == doctest::Approx(0.0f).epsilon(1e-3));
    std::vector<CollisionTriangle> none;
    collisionTriangles(*fence, position, twice, origin + glm::dvec3(0.0, 0.0, 10.0), {-1.0f, -1.0f, -0.5f},
                       {1.0f, 1.0f, 1.0f}, none);
    CHECK(none.empty());
}

TEST_CASE("scene collision: Elwynn's terrain as heights and as triangles agree" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto bytes = fs.read(ow::formats::adtPath("Azeroth", 32, 48));
    REQUIRE(bytes);
    const auto adt = ow::formats::parseAdt(*bytes, false);
    REQUIRE(adt);
    TerrainCollision ground;
    ground.addTile(32, 48, *adt);

    // Points across the chunks: the height and the triangle mesh under a unit's box say the same.
    int checked = 0;
    for (std::size_t i = 0; i < adt->chunks.size(); i += 7) {
        const auto& c = adt->chunks[i];
        for (const float f : {0.13f, 0.52f, 0.91f}) {
            const double x = c.position[0] - f * ow::formats::kChunkSize;
            const double y = c.position[1] - (1.0f - f) * ow::formats::kChunkSize;
            REQUIRE(ground.hasTileAt(x, y));
            const auto h = ground.height(x, y);
            const auto direct = ow::formats::terrainHeight(c.position, c.heights, c.holes, static_cast<float>(x),
                                                           static_cast<float>(y));
            REQUIRE(h.has_value() == direct.has_value());
            if (!h) {
                continue; // a hole
            }
            CHECK(*h == doctest::Approx(*direct));
            std::vector<CollisionTriangle> near;
            ground.collisionTriangles({x, y, *h + 0.5}, {-0.5f, -0.5f, -1.0f}, {0.5f, 0.5f, 1.0f}, near);
            const auto under = floorUnderOrigin(near);
            REQUIRE(under);
            CHECK(*under == doctest::Approx(-0.5f).epsilon(1e-3));
            ++checked;
        }
    }
    CHECK(checked > 50);

    ground.removeTile(32, 48);
    const auto& c = adt->chunks.front();
    CHECK_FALSE(ground.hasTileAt(c.position[0] - 1.0, c.position[1] - 1.0));
    CHECK_FALSE(ground.height(c.position[0] - 1.0, c.position[1] - 1.0));
}

TEST_CASE("scene collision: Ironforge's fogs, blended for a camera inside" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const auto wmo = loadWmoCollision(fs, R"(World\wmo\KhazModan\Cities\Ironforge\ironforge.wmo)");
    REQUIRE(wmo.has_value());
    const auto& w = wmo.value();
    // MFOG: fog 0 the default blue, fog 1 the forge's orange (inner radius 109, outer 165).
    REQUIRE(w.fogs.size() == 2);
    CHECK(w.fogs[1].fog.color == 0xFFE78543u);
    CHECK(w.fogs[1].innerRadius == doctest::Approx(109.0).epsilon(0.01));
    CHECK(w.fogs[1].outerRadius == doctest::Approx(165.0).epsilon(0.01));

    // Where the original showed its warm interior (-4890, -1000, 518), in the WMO's model space: deep
    // inside, so its fog replaces the outdoor one; the screenshot's background is (181, 135, 118).
    const Placement identity;
    const auto inside = wmoFog(w, identity, {-191.575, 4.317, 11.182});
    REQUIRE(inside.has_value());
    const WmoFogSample fog = inside.value_or(WmoFogSample{});
    CHECK(fog.color.r * 255.0f == doctest::Approx(181.0).epsilon(0.02));
    CHECK(fog.color.g * 255.0f == doctest::Approx(135.0).epsilon(0.02));
    CHECK(fog.color.b * 255.0f == doctest::Approx(118.0).epsilon(0.03));
    CHECK(fog.end == doctest::Approx(806.0).epsilon(0.01));
    CHECK(fog.weight == doctest::Approx(1.0));
    // Far outside the model: no WMO fog at all.
    CHECK_FALSE(wmoFog(w, identity, {0.0, 0.0, 5000.0}).has_value());
}

TEST_CASE("scene collision: the camera hits a WMO's render and detail faces, not those flagged 0x02 (T-0235)") {
    // One group, three triangles in the box: a render-only detail face (MOPY 0x24), a face flagged "no camera
    // collision" (0x02 | 0x08) and an ordinary collision face (0x08).
    ow::formats::WmoGroup g;
    g.bounds = {-10.0f, -10.0f, -10.0f, 10.0f, 10.0f, 10.0f};
    g.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    g.indices = {0, 1, 2, 0, 2, 1, 0, 1, 2};
    g.faceFlags = {0x24, 0x0A, 0x08};
    WmoCollision w;
    w.groupSlot = {0};
    w.addGroup(0, g);
    const Placement at;
    std::vector<CollisionTriangle> movement;
    collisionTriangles(w, at, {0.0, 0.0, 0.0}, glm::vec3(-5.0f), glm::vec3(5.0f), movement);
    std::vector<CollisionTriangle> camera;
    collisionTriangles(w, at, {0.0, 0.0, 0.0}, glm::vec3(-5.0f), glm::vec3(5.0f), camera, CollisionUse::Camera);
    CHECK(movement.size() == 2); // the two 0x08 faces
    CHECK(camera.size() == 2);   // the detail face and the plain one; the 0x02 face is skipped
}

TEST_CASE("scene collision: units collide with every WMO face but the detail ones; a 0x80 group is skipped (T-0082)") {
    // No flags, render-only, detail collision (0x04 | 0x08) and 0x40: the client's mask for movement is 0x84
    // (0x007AE140 for 0x100111), so only the detail face is passed over.
    ow::formats::WmoGroup g;
    g.bounds = {-10.0f, -10.0f, -10.0f, 10.0f, 10.0f, 10.0f};
    g.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    g.indices = {0, 1, 2, 0, 2, 1, 0, 1, 2, 0, 2, 1};
    g.faceFlags = {0x00, 0x20, 0x0C, 0x40};
    CHECK(g.collides(0));
    CHECK(g.collides(1));
    CHECK_FALSE(g.collides(2));
    CHECK(g.collides(3));

    auto skipped = g;
    skipped.flags = ow::formats::wmoGroupFlag::kNoCollision;
    WmoCollision w;
    w.groupSlot = {0, 1};
    w.addGroup(0, g);
    w.addGroup(1, skipped);
    const Placement at;
    std::vector<CollisionTriangle> movement;
    collisionTriangles(w, at, {0.0, 0.0, 0.0}, glm::vec3(-5.0f), glm::vec3(5.0f), movement);
    std::vector<CollisionTriangle> camera;
    collisionTriangles(w, at, {0.0, 0.0, 0.0}, glm::vec3(-5.0f), glm::vec3(5.0f), camera, CollisionUse::Camera);
    CHECK(movement.size() == 3); // the first group's three non-detail faces
    CHECK(camera.size() == 4);   // ... and its detail face too; nothing from the 0x80 group
}

TEST_CASE("scene collision: a tile's MFBO flight bounds as the client's ceiling and floor (T-0081)") {
    // orig: 0x007A4590. A flat ceiling at 100 and floor at -50: eight triangles each, the ceiling facing down and the
    // floor up; a ceiling wholly above trunc(top + 1) and a floor wholly below trunc(bottom - 1) are left out.
    ow::formats::AdtFile adt;
    ow::formats::AdtFile::FlightBounds b;
    b.max.fill(100);
    b.min.fill(-50);
    b.min[4] = -40; // the middle corner: the floor's fan is not flat
    adt.flightBounds = b;
    TerrainCollision ground;
    const ow::formats::TileCoord tile{.tx = 30, .ty = 31};
    ground.addTile(tile.tx, tile.ty, adt);
    const auto [highX, highY] = tile.origin();
    const auto count = [&](double z, std::vector<CollisionTriangle>& out) {
        out.clear();
        ground.flightBoundTriangles({highX - 100.0, highY - 100.0, z}, {-2, -2, 0}, {2, 2, 2}, out);
        return out.size();
    };
    std::vector<CollisionTriangle> out;
    CHECK(count(50.0, out) == 0);
    CHECK(count(97.5, out) == 8); // trunc(97.5 + 2 + 1) = 100: not above every corner
    for (const auto& t : out) {
        CHECK(t.normal.z == doctest::Approx(-1.0f));
        CHECK(t.v[0].z == doctest::Approx(100.0f - 97.5f));
    }
    CHECK(count(-48.5, out) == 8); // trunc(-48.5 - 1) = -49: the corners at -50 are below it, the middle's not
    for (const auto& t : out) {
        CHECK(t.normal.z > 0.9f);
    }
    CHECK(count(-30.0, out) == 0);
    ground.removeTile(tile.tx, tile.ty);
    CHECK(count(97.5, out) == 0);
}
