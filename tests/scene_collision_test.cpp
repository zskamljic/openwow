// Collision and floor queries on real models, without a GPU (T-0178): Northshire Abbey's WMO, an Elwynn
// stone fence and the Elwynn terrain tile 32_48. Each query is checked against a brute-force reading
// of the same geometry (every BSP face, every triangle), not against itself.
#include "abbey_door_200fps_frames.hpp"
#include "abbey_door_frames.hpp"
#include "hill_fence_frames.hpp"
#include "hill_stall_frames.hpp"
#include "ow/formats/adt.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/player.hpp"
#include "ow/world/scene_collision.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <bit>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>
#include <span>
#include <utility>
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

// Northshire Abbey as the movement sees it: the WMO at its MODF entry in Azeroth_32_48 as stored (rounded constants
// put its walls 0.0003 yards off, and contacts are decided at the 1/720-yard skin), that tile's terrain, and the
// abbey's doodad set 0 within 20 yards of `near` (the wall candelabra is the ceiling the T-0354 knockback restarts
// under).
struct AbbeyScene {
    struct Placed {
        M2Collision mesh;
        glm::dvec3 position;
        glm::mat3 rotationScale;
        std::optional<Placement> client; // the client's matrix, for a doodad placed by its MDDF entry
    };
    std::optional<WmoCollision> abbey;
    std::optional<Placement> at;
    TerrainCollision terrain;
    std::vector<Placed> doodads;

    AbbeyScene(ow::vfs::FileSystem& fs, const glm::dvec2& near) {
        if (auto loaded = loadWmoCollision(fs, kAbbey)) {
            abbey = std::move(*loaded);
        }
        const auto adtBytes = fs.read(ow::formats::adtPath("Azeroth", 32, 48));
        const auto rootBytes = fs.read(kAbbey);
        if (!abbey || !adtBytes || !rootBytes) {
            return;
        }
        const auto adt = ow::formats::parseAdt(*adtBytes, false, 1);
        const auto root = ow::formats::parseWmoRoot(*rootBytes);
        if (!adt || !root || root->doodadSets.empty()) {
            return;
        }
        for (const auto& w : adt->wmos) {
            if (w.model.contains("NSABBEY")) {
                at = placementToWorld(w.position, w.rotation);
            }
        }
        if (!at) {
            return;
        }
        terrain.addTile(32, 48, *adt);
        const auto& set = root->doodadSets[0];
        const std::string_view names(root->doodadNames.data(), root->doodadNames.size());
        for (std::uint32_t i = set.first; i < set.first + set.count && i < root->doodads.size(); ++i) {
            const auto& d = root->doodads[i];
            const glm::vec3 local(d.position[0], d.position[1], d.position[2]);
            const glm::dvec3 position = at->position + glm::dvec3(at->rotation * local);
            if (glm::length(glm::dvec2(position) - near) > 20.0) {
                continue;
            }
            const auto offset = std::min<std::size_t>(d.nameOffset & 0xFFFFFFU, names.size());
            const std::string name(names.substr(offset, names.substr(offset).find('\0')));
            auto mesh = loadM2Collision(fs, name);
            if (mesh && !mesh->empty()) {
                const glm::quat q(d.rotation[3], d.rotation[0], d.rotation[1], d.rotation[2]);
                doodads.push_back({
                    .mesh = std::move(*mesh),
                    .position = position,
                    .rotationScale = at->rotation * glm::mat3_cast(q) * d.scale,
                    .client = std::nullopt,
                });
            }
        }
    }
    [[nodiscard]] bool loaded() const { return abbey && at; }
    [[nodiscard]] PlayerController::CollisionFn collide() const {
        return [this](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                      std::vector<CollisionTriangle>& out) {
            collisionTriangles(*abbey, *at, origin, lo, hi, out);
            terrain.collisionTriangles(origin, lo, hi, out);
            for (const auto& d : doodads) {
                collisionTriangles(d.mesh, d.position, d.rotationScale, origin, lo, hi, out);
            }
            return true;
        };
    }
};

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

TEST_CASE("scene collision: a knockback into Northshire Abbey's side door restarts its fall under the wall candelabra "
          "(T-0354, T-0548)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    AbbeyScene scene(fs, {-8848.54, -189.90});
    REQUIRE(scene.loaded());
    // The Wooden Bench game object by the door (GO 26742, display 603, INNBENCH; its world matrix read live from the
    // original at GO+0x1A8: facing 2.76634 about z, at (-8849.78, -192.784, 89.3158)). Our client does not collide with
    // game objects yet (T-0569); the original's cache holds the bench's triangles with its GUID.
    auto bench = loadM2Collision(fs, R"(WORLD\GENERIC\HUMAN\PASSIVE DOODADS\BENCHES\INNBENCH.MDX)");
    REQUIRE(bench);
    scene.doodads.push_back({
        .mesh = std::move(*bench),
        .position = glm::dvec3(-8849.78f, -192.784f, 89.3158f),
        .rotationScale = glm::mat3(glm::rotate(glm::mat4(1.0f), 2.76634f, glm::vec3(0.0f, 0.0f, 1.0f))),
        .client = std::nullopt,
    });
    const auto collide = scene.collide();

    // The original's sweeps of the like-for-like knockback (hook OW_TRACE_SWEEP_CACHE, 2026-11-30): start, unit
    // direction and length exactly as CMovement_Sweep 0x0075F9D0 got them, and what it returned.
    struct Expected {
        std::array<float, 3> at, dir;
        float length, distance;
        glm::vec3 normal; // the reported triangle's
        std::vector<glm::vec3> planes;
    };
    const auto hx = [](const char* text) { return std::strtof(text, nullptr); };
    const std::vector<Expected> sweeps{
        Expected{
            .at = {hx("-0x1.148452p+13"), hx("-0x1.7bccccp+7"), hx("0x1.653d7p+6")},
            .dir = {hx("0x1.e18dep-3"), hx("-0x1.e1b052p-1"), hx("0x1.f4066p-3")},
            .length = hx("0x1.9c7bacp+3"),
            .distance = 0.0f,
            .normal = {-0.93040f, 0.36647f, -0.00131f},
            .planes = {{1, 0, 0}, {0, -1, 0}},
        },
        Expected{
            .at = {hx("-0x1.148452p+13"), hx("-0x1.7bccccp+7"), hx("0x1.653d7p+6")},
            .dir = {hx("-0x1.66923ap-2"), hx("-0x1.c715bep-1"), hx("0x1.2ea4eep-2")},
            .length = hx("0x1.54bfe4p+3"),
            .distance = 0.27340f,
            .normal = {0.36636f, 0.92957f, 0.03997f},
            .planes = {{0, -1, 0}},
        },
        Expected{
            .at = {hx("-0x1.1484f8p+13"), hx("-0x1.7c3594p+7"), hx("0x1.65902ep+6")},
            .dir = {hx("-0x1.2efb86p-6"), hx("-0x1.8a7aaep-5"), hx("0x1.ff5182p-1")},
            .length = hx("0x1.8a7eep+1"),
            .distance = 0.0f,
            .normal = {-0.91355f, 0.40674f, 0.0f},
            .planes = {{0, -1, 0}},
        },
        Expected{
            .at = {hx("-0x1.1484f8p+13"), hx("-0x1.7c3594p+7"), hx("0x1.65902ep+6")},
            .dir = {hx("-0x1.5c22e2p-6"), hx("-0x1.806dd4p-5"), hx("0x1.ff51fap-1")},
            .length = hx("0x1.8a7e84p+1"),
            .distance = 0.57539f,
            .normal = {0.91355f, -0.40674f, 0.0f},
            .planes = {{0, 0, 1}},
        },
    };
    // At 1 ms frames the original resets the fall on the knockback's first step, where it stands, and lands there on
    // the next (live, 2026-11-30, the fourth run: FallStep ms=1 at (-8848.540, -189.900, 89.310), +0x44 0x80005001 ->
    // 0x80007001, then 0x80000000): the box's top touches the wall at once, within the skin, for so short a motion.
    {
        const glm::dvec3 start(glm::vec3(-8848.54f, -189.90f, 89.31f));
        PlayerController pc(start, 5.829f);
        pc.knockBack({std::bit_cast<float>(0x3E784A8DU), std::bit_cast<float>(0xBF785C4EU)}, 50.0f, -15.0f);
        const PlayerInput noKeys; // named: readability-trailing-comma misreads `{}` before a comma
        pc.update(0.001f, noKeys, collide);
        CHECK(pc.moveState().fallReset);
        CHECK(glm::length(pc.position() - start) < 0.001);
        pc.update(0.001f, noKeys, collide); // the original lands on this step
        CHECK_FALSE(pc.airborne());
        CHECK(glm::length(pc.position() - start) < 0.001);
    }
    for (std::size_t i = 0; i < sweeps.size(); ++i) {
        CAPTURE(i);
        const auto& e = sweeps[i];
        const glm::dvec3 from(e.at[0], e.at[1], e.at[2]);
        std::vector<CollisionTriangle> near;
        collide(from, {-14.0f, -14.0f, -4.0f}, {14.0f, 14.0f, 14.0f}, near);
        const auto hit =
            sweep(ConvexShape::unit({}), glm::vec3(0.0f), {e.dir[0], e.dir[1], e.dir[2]}, e.length, near, from);
        REQUIRE(hit);
        CHECK(hit->distance == doctest::Approx(e.distance).epsilon(1e-4));
        CHECK(glm::length(near[hit->triangle].normal - e.normal) < 1e-3f);
        REQUIRE(hit->planeCount == e.planes.size());
        for (std::size_t k = 0; k < e.planes.size(); ++k) {
            CHECK(glm::length(hit->planes[k].normal - e.planes[k]) < 1e-3f);
        }
    }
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
            // The chunk at the client's corner (terrainChunkCorner), as the collision keeps it.
            const std::array<float, 3> corner{
                terrainChunkCorner((48 * 16) + static_cast<int>(c.indexY)),
                terrainChunkCorner((32 * 16) + static_cast<int>(c.indexX)),
                c.position[2],
            };
            const auto direct =
                ow::formats::terrainHeight(corner, c.heights, c.holes, static_cast<float>(x), static_cast<float>(y));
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

// The 200-fps check of T-0317's walk into Northshire Abbey's front door (T-0553). Each of the original's position
// packets (captures/2026-10-22-113708.owpk, 62-73 s: MSG_MOVE_START_FORWARD, heartbeats, FALL_LANDs, STOP), with
// Owbot (human female, the shape below) running forward facing -y from (-8915, -132.5). On the way the unit meets the
// plinth by the door: it climbs, ends the climb on the plinth's near-vertical face (CMovement_IsWalkable 0x0075D1C0),
// falls without a step in that frame (CMovement_ExecuteMove 0x00762E00), slides 0.001 yard off the face
// (CMovement_FallSlide 0x0075E9C0), touches the plinth's top edge-on (no landing: CMovement_IsOverTriangle 0x0075D0A0)
// and, stuck there, drops straight down (CMovement_FallMove 0x007612B0). Before those, the path missed the capture by
// up to 0.77 yards at 200 fps.
TEST_CASE("scene collision: walking into Northshire Abbey's front door follows the original's path (T-0317, T-0553)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const AbbeyScene scene(fs, {-8912.0, -146.0});
    REQUIRE(scene.loaded());
    const auto collide = scene.collide();
    const std::vector<glm::dvec3> original{
        {-8915.0000, -132.5000, 80.6944}, {-8915.0000, -136.0000, 80.4237}, {-8915.0000, -139.5000, 81.3798},
        {-8913.9805, -141.4304, 82.2186}, {-8913.2607, -144.1253, 82.2051}, {-8912.1621, -146.4088, 81.9506},
        {-8912.1621, -149.9081, 81.9545}, {-8912.1621, -150.3181, 81.9567}, {-8911.7832, -151.1689, 81.9537},
        {-8911.6230, -151.5476, 81.9537}, {-8910.5898, -154.4841, 82.8568}, {-8909.4268, -157.1384, 82.8342},
        {-8909.3965, -157.1259, 82.7865}, {-8909.3604, -157.1343, 82.7439}, {-8909.3262, -157.1240, 82.6942},
        {-8909.2910, -157.1463, 82.6622}, {-8909.2529, -157.1608, 82.6214}, {-8909.2119, -157.1792, 82.5786},
        {-8909.1807, -157.1900, 82.5440}, {-8909.1768, -157.1874, 81.9404}, {-8908.7363, -158.1714, 81.9396},
        {-8908.7441, -158.1781, 81.9396},
    };
    // The distance from `p` to the path, its frames joined by straight lines.
    const auto off = [](const std::vector<glm::dvec3>& path, const glm::dvec3& p) {
        double best = 1e9;
        for (std::size_t i = 0; i + 1 < path.size(); ++i) {
            const glm::dvec3 ab = path[i + 1] - path[i];
            const double l2 = glm::dot(ab, ab);
            const double t = l2 > 0.0 ? std::clamp(glm::dot(p - path[i], ab) / l2, 0.0, 1.0) : 0.0;
            best = std::min(best, glm::length(path[i] + (ab * t) - p));
        }
        return best;
    };
    // At 200 fps (T-0600), given the original's own frames from where it stood, facing as it faced (the float 4.712389
    // the teleport gave it, not -90 degrees: the direction's cosine differs in its last bits), each of three runs is
    // where the original was after every frame to the millimetre its trace prints (nine live runs replayed, every frame
    // compared), though the original's own runs part by up to 0.82 yards on the plinth.
    const auto replay200 = [&](std::span<const int> frames, std::span<const ow::test::abbeyDoor200::Checkpoint> path,
                               double along) {
        PlayerController pc(original.front(), 4.712389f);
        pc.setShape({.radius = 0x1.aab368p-3f, .height = 0x1.e9ba5ep+0f, .stepHeight = 1.0f});
        PlayerInput in;
        in.forward = true;
        std::vector<glm::dvec3> ours{pc.position()};
        std::size_t next = 0;
        for (std::size_t i = 0; i < frames.size(); ++i) {
            pc.update(static_cast<float>(frames[i]) * 0.001f, in, collide);
            ours.push_back(pc.position());
            if (next < path.size() && std::cmp_equal(path[next].frame, i)) {
                CAPTURE(i);
                CHECK(glm::length(pc.position() - glm::dvec3(path[next].x, path[next].y, path[next].z)) < along);
                ++next;
            }
        }
        CHECK(next == path.size());
        CHECK(glm::length(ours.back() - glm::dvec3(path.back().x, path.back().y, path.back().z)) < 0.003);
        return ours;
    };
    const auto runA = replay200(ow::test::abbeyDoor200::kRunAMs, ow::test::abbeyDoor200::kRunAPath, 0.002);
    replay200(ow::test::abbeyDoor200::kRunBMs, ow::test::abbeyDoor200::kRunBPath, 0.002);
    replay200(ow::test::abbeyDoor200::kRunCMs, ow::test::abbeyDoor200::kRunCPath, 0.002);
    // And the 2026-10-22 capture's points (a 60 fps run) lie on run A's path.
    for (const auto& p : original) {
        CAPTURE(p);
        CHECK(off(runA, p) < 0.3);
    }
    // At 60 fps the client's frames are whole milliseconds, 15 to 17 mostly, and which way it passes the plinth depends
    // on them: two live runs miss this capture's plinth points by 0.35 and 0.41 yards, and a third hovered on the
    // plinth for five seconds. Given the frames of the two that walked on, ours follows the original's path and ends
    // where it did.
    const auto replay = [&](std::span<const int> frames, std::span<const ow::test::abbeyDoor::Checkpoint> path) {
        std::vector<glm::dvec3> ours{original.front()};
        PlayerController pc(original.front(), glm::radians(-90.0f));
        pc.setShape({.radius = 0x1.aab368p-3f, .height = 0x1.e9ba5ep+0f, .stepHeight = 1.0f});
        PlayerInput in;
        in.forward = true;
        for (const int ms : frames) {
            pc.update(static_cast<float>(ms) * 0.001f, in, collide);
            ours.push_back(pc.position());
        }
        // The two runs' own checkpoints are up to 0.385 yards off each other's path, on the plinth.
        for (const auto& c : path) {
            CAPTURE(c.frame);
            CHECK(off(ours, {c.x, c.y, c.z}) < 0.45);
        }
        CHECK(glm::length(ours.back() - glm::dvec3(path.back().x, path.back().y, path.back().z)) < 0.05);
    };
    replay(ow::test::abbeyDoor::kRunAMs, ow::test::abbeyDoor::kRunAPath);
    replay(ow::test::abbeyDoor::kRunBMs, ow::test::abbeyDoor::kRunBPath);
}

// The T-0216 hill above the abbey at 200 fps (T-0598): running up it facing +y, a climb (movement flag 0x4000000) up a
// terrain face just too steep to walk (n.z 0.6395) reaches its step height, and from then on every ground step's
// CMovement_ClimbOffset (0x0075E0C0) leaves no motion: CMovement_GroundStep (0x007620F0) ends at its < 0.001 test with
// CMovement_BeginFall(0) and the unit stands there while forward is held. The original does the same from the same
// start (14.9 s held, 2882 frames on one spot); given its frames, ours stalls where it did and stays.
TEST_CASE("scene collision: a climb up the hill above the abbey stalls at its step height as the original's does "
          "(T-0598)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const AbbeyScene scene(fs, {-8945.6, -7.3});
    REQUIRE(scene.loaded());
    const auto collide = scene.collide();
    PlayerController pc({-8945.5227, -10.6943, 106.6453}, 1.5707963f); // the teleport's float facing
    PlayerInput in;
    in.forward = true;
    const auto& frames = ow::test::hillStall::kAt200Ms;
    const auto& path = ow::test::hillStall::kAt200Path;
    std::size_t next = 0;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        pc.update(static_cast<float>(frames[i]) * 0.001f, in, collide);
        if (next < path.size() && std::cmp_equal(path[next].frame, i)) {
            CAPTURE(i);
            CHECK(glm::length(pc.position() - glm::dvec3(path[next].x, path[next].y, path[next].z)) < 0.002);
            ++next;
        }
        if (i >= 100) {
            CHECK_FALSE(pc.airborne());
        }
    }
    CHECK(next == path.size());
}

// Running up the hill above the abbey at 200 fps from its foot (T-0600): the climb goes up the terrain and over the
// rock, then the unit slides along ElwynnWoodFence01 at y -119.5 (an M2 doodad of the tile, placed with the client's
// matrix and its collision planes from the file's normals) and, past its end, stays wedged there with forward held,
// stepping back and forth by a millimetre each frame while its height creeps by a millimetre or two. Given the
// original's frames from where it stood (45 s, 8960 frames), ours is where it was at every checkpoint to the
// millimetre.
TEST_CASE("scene collision: running up the hill above the abbey slides along the wood fence as the original does "
          "(T-0600)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const AbbeyScene scene(fs, {-8949.9, -119.5});
    REQUIRE(scene.loaded());
    const auto adtBytes = fs.read(ow::formats::adtPath("Azeroth", 32, 48));
    REQUIRE(adtBytes);
    const auto adt = ow::formats::parseAdt(*adtBytes, false, 1);
    REQUIRE(adt);
    // The tile's own M2 doodads near the fence, after what AbbeyScene has.
    std::vector<AbbeyScene::Placed> doodads;
    for (const auto& d : adt->doodads) {
        const auto at = placementToWorld(d.position, d.rotation);
        if (glm::length(glm::dvec2(at.position) - glm::dvec2(-8948.0, -119.0)) > 30.0) {
            continue;
        }
        auto mesh = loadM2Collision(fs, d.model);
        if (mesh && !mesh->empty()) {
            doodads.push_back({
                .mesh = std::move(*mesh),
                .position = at.position,
                .rotationScale = at.rotation * d.scale,
                .client = doodadPlacementToWorld(d.position, d.rotation, d.scale),
            });
        }
    }
    REQUIRE_FALSE(doodads.empty());
    const auto base = scene.collide();
    const PlayerController::CollisionFn collide = [&](const glm::dvec3& origin, const glm::vec3& lo,
                                                      const glm::vec3& hi, std::vector<CollisionTriangle>& out) {
        base(origin, lo, hi, out);
        for (const auto& d : doodads) {
            collisionTriangles(d.mesh, d.position, d.rotationScale, origin, lo, hi, out, &*d.client);
        }
        return true;
    };
    PlayerController pc({-8949.95, -132.49, 83.53}, 1.5707963f);
    PlayerInput in;
    in.forward = true;
    const auto& frames = ow::test::hillFence::kAt200Ms;
    const auto& path = ow::test::hillFence::kAt200Path;
    std::size_t next = 0;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        pc.update(static_cast<float>(frames[i]) * 0.001f, in, collide);
        if (next < path.size() && std::cmp_equal(path[next].frame, i)) {
            CAPTURE(i);
            CHECK(glm::length(pc.position() - glm::dvec3(path[next].x, path[next].y, path[next].z)) < 0.002);
            ++next;
        }
    }
    CHECK(next == path.size());
}
