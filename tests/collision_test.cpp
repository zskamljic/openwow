#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/collision.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <vector>

using namespace ow::world;

TEST_CASE("collision: a sweep stops short of a wall and reports its normal") {
    const auto wall = CollisionTriangle::make({2, -5, -5}, {2, 5, -5}, {2, 0, 5});
    REQUIRE(wall.has_value());
    const auto facing =
        ow::test::requireValue(CollisionTriangle::make({2, -5, -5}, {2, 0, 5}, {2, 5, -5})); // normal -x, towards us
    const auto shape = ConvexShape::unit({});
    const auto hit = sweep(shape, {0, 0, 0}, {1, 0, 0}, 5.0f, std::span(&facing, 1));
    REQUIRE(hit.has_value());
    CHECK(hit->distance == doctest::Approx(2.0f - UnitShape{}.radius).epsilon(0.01));
    CHECK(hit->normal.x == doctest::Approx(-1.0f));
    // One-sided: the back of the wall lets the shape through, and so does a short move.
    CHECK_FALSE(sweep(shape, {0, 0, 0}, {1, 0, 0}, 5.0f, std::span(&*wall, 1)).has_value());
    CHECK_FALSE(sweep(shape, {0, 0, 0}, {1, 0, 0}, 1.0f, std::span(&facing, 1)).has_value());
}

TEST_CASE("collision: the unit shape is the client's pyramid-bottomed box") {
    const UnitShape s = UnitShape::fromModel(0.6111f, 2.031f, 1.0f); // human male, CreatureModelData
    CHECK(s.radius == doctest::Approx(0.30555f));
    CHECK(s.height == doctest::Approx(2.031f));
    CHECK(s.stepHeight == doctest::Approx(1.0f));
    const auto shape = ConvexShape::unit(s);
    REQUIRE(shape.vertices.size() == 9);
    CHECK(shape.vertices[0] == glm::vec3(0.0f));
    CHECK(shape.vertices[1].z == doctest::Approx(s.radius * kPyramidHeight));
    CHECK(shape.vertices[8].z == doctest::Approx(s.height));
}

TEST_CASE("collision: the camera's near-plane rectangle is the client's projection of a diagonal fov") {
    // The original's run-time camera: near clip 0.2, fov pi/2, a 1920x1200 window (T-0214).
    const auto near = cameraNearPlane(0.2f, std::numbers::pi_v<float> / 2.0f, 1.6f);
    CHECK(near.distance == doctest::Approx(0.2f));
    CHECK(near.halfHeight == doctest::Approx(0.0884189f)); // fovY = fov / sqrt(1 + 1.6^2) = 47.7 degrees
    CHECK(near.halfWidth == doctest::Approx(0.0884189f * 1.6f));
}

namespace {

// Two triangles in the plane y = `y`, from x = x0 to x1 and z = -1 to 1: a wall alongside an x-axis view.
std::vector<CollisionTriangle> wallBeside(float y, float x0, float x1) {
    std::vector<CollisionTriangle> out;
    for (const auto& t : {
             CollisionTriangle::make({x0, y, -1}, {x1, y, -1}, {x1, y, 1}),
             CollisionTriangle::make({x0, y, -1}, {x1, y, 1}, {x0, y, 1}),
         }) {
        if (t.has_value()) {
            out.push_back(*t);
        }
    }
    return out;
}

// The pull-in with one pass.
float pullIn(const glm::vec3& camera, const glm::vec3& pivot, float distance, const CameraNearPlane& near, float scale,
             std::span<const CollisionTriangle> triangles) {
    const std::array passes{FrustumPass{.scale = scale, .triangles = triangles}};
    return frustumPullIn(camera, pivot, distance, near, passes).distance;
}

} // namespace

TEST_CASE("collision: the frustum pull-in moves the camera in past what is beside its view") {
    const auto near = cameraNearPlane(0.2f, std::numbers::pi_v<float> / 2.0f, 1.6f);
    const glm::vec3 pivot(0.0f);
    const glm::vec3 camera(-5.0f, 0.0f, 0.0f);
    // A wall 0.2 yard beside the line of sight from x = -4 to -1: the ray passes it, the rectangle
    // scaled by 1.75 (half-width 0.248) does not. The camera comes in until the wall's end nearest the
    // pivot is at the near plane: 1 yard to the pivot, plus the near clip.
    const auto wall = wallBeside(0.2f, -4.0f, -1.0f);
    CHECK(pullIn(camera, pivot, 5.0f, near, 1.75f, wall) == doctest::Approx(1.2f));
    // Unscaled the rectangle is 0.141 wide each side, and the wall is outside it.
    CHECK(pullIn(camera, pivot, 5.0f, near, 1.0f, wall) == doctest::Approx(5.0f));
    // Nothing there: the distance stays; within the near clip of the pivot it is 0.
    CHECK(pullIn(camera, pivot, 5.0f, near, 1.75f, {}) == doctest::Approx(5.0f));
    CHECK(pullIn({-0.2005f, 0.0f, 0.0f}, pivot, 0.2005f, near, 1.75f, wall) == 0.0f);
}

TEST_CASE("collision: the frustum rectangle turns on its side for a pitched view along x, as the client's") {
    // The client's up hint is the view crossed with world x: looking down along x it is world y, so the
    // rectangle's long side stands upright and only its half-height (0.155) reaches sideways.
    const auto near = cameraNearPlane(0.2f, std::numbers::pi_v<float> / 2.0f, 1.6f);
    const auto wall = wallBeside(0.2f, -4.0f, -1.0f);
    const glm::vec3 camera(-5.0f, 0.0f, 1.0f);
    CHECK(pullIn(camera, glm::vec3(0.0f), glm::length(camera), near, 1.75f, wall) ==
          doctest::Approx(glm::length(camera)));
}

namespace {
glm::vec3 vec(const std::array<float, 3>& a) { return {a[0], a[1], a[2]}; }
} // namespace

// The sweep is one-sided, so the winding has to give outward normals: compare with the normals the
// files carry (WMO vertex normals, M2 collision face normals).
TEST_CASE("collision: WMO and M2 triangles wind with their normals outward" * doctest::skip(!ow::test::clientDir())) {
    using namespace ow::formats;
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto adt = parseAdt(*fs.read(adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());

    std::size_t agree = 0;
    std::size_t total = 0;
    const auto placed =
        std::ranges::find_if(adt->wmos, [](const AdtWmoPlacement& p) { return p.model.contains("NSABBEY"); });
    REQUIRE(placed != adt->wmos.end());
    const std::string& abbey = placed->model; // Northshire Abbey
    auto root = parseWmoRoot(*fs.read(abbey));
    REQUIRE(root.has_value());
    for (std::uint32_t i = 0; i < root->groupCount; ++i) {
        auto group = parseWmoGroup(*fs.read(wmoGroupPath(abbey, i)));
        REQUIRE(group.has_value());
        CHECK(group->faceFlags.size() == group->indices.size() / 3);
        for (std::size_t f = 0; f < group->indices.size() / 3; ++f) {
            if (!group->collides(f)) {
                continue;
            }
            const auto at = [&](std::size_t k) { return group->indices[f * 3 + k]; };
            const auto t = CollisionTriangle::make(vec(group->positions[at(0)]), vec(group->positions[at(1)]),
                                                   vec(group->positions[at(2)]));
            if (!t) {
                continue;
            }
            const glm::vec3 n = vec(group->normals[at(0)]) + vec(group->normals[at(1)]) + vec(group->normals[at(2)]);
            agree += static_cast<std::size_t>(glm::dot(n, t->normal) > 0.0f);
            ++total;
        }
    }
    CAPTURE(total);
    CHECK(total > 1000);
    CHECK(static_cast<double>(agree) / static_cast<double>(total) > 0.97);

    agree = total = 0;
    std::set<std::string> models;
    for (const auto& d : adt->doodads) {
        models.insert(m2Path(d.model));
    }
    for (const auto& path : models) {
        const auto bytes = fs.read(path);
        if (!bytes) {
            continue;
        }
        const auto m2 = parseM2(*bytes);
        if (!m2 || m2->collisionIndices.empty()) {
            continue;
        }
        // M2 header 0xE8: one face normal per collision triangle.
        const std::span<const std::uint8_t> d(*bytes);
        const auto count = ow::core::readAt<std::uint32_t>(d, 0xE8);
        const auto offset = ow::core::readAt<std::uint32_t>(d, 0xEC);
        if (std::size_t{count} * 3 != m2->collisionIndices.size() || offset + std::size_t{count} * 12 > d.size()) {
            continue;
        }
        for (std::uint32_t f = 0; f < count; ++f) {
            const auto p = [&](std::size_t k) {
                return vec(m2->collisionPositions[m2->collisionIndices[(std::size_t{f} * 3) + k]]);
            };
            const auto t = CollisionTriangle::make(p(0), p(1), p(2));
            if (!t) {
                continue;
            }
            const glm::vec3 n(ow::core::readAt<float>(d, offset + f * 12),
                              ow::core::readAt<float>(d, offset + f * 12 + 4),
                              ow::core::readAt<float>(d, offset + f * 12 + 8));
            agree += static_cast<std::size_t>(glm::dot(n, t->normal) > 0.0f);
            ++total;
        }
    }
    CAPTURE(total);
    CHECK(total > 100);
    CHECK(static_cast<double>(agree) / static_cast<double>(total) > 0.97);
}

// orig: FUN_0075BE80 @ 0x0075BE80 (docs/re/collision.md). A face's swept side plane is cross(edge, motion); when
// an edge is parallel to the motion the cross product's squared length drops below 2^-20 (0x009F1224) and the
// client gives up on the whole face. For the top face of the unit shape that happens when the move is almost
// horizontal, so its plane is not listed against a wall the side face hits (T-0544).
TEST_CASE("collision: an edge-on face is dropped from a sweep's contact planes (T-0544)") {
    const auto shape = ConvexShape::unit({});
    const auto wall = ow::test::requireValue(CollisionTriangle::make({1, -5, 0}, {1, 0, 10}, {1, 5, 0}));
    const auto hasTopPlane = [&](float rise) {
        const glm::vec3 dir = glm::normalize(glm::vec3(1.0f, 0.0f, rise));
        const auto hit = sweep(shape, {0.68f, 0.0f, 0.0f}, dir, 0.2f, std::span(&wall, 1));
        REQUIRE(hit.has_value());
        return std::ranges::any_of(std::span(hit->planes).first(hit->planeCount),
                                   [](const auto& plane) { return std::abs(plane.normal.z - 1.0f) < 0x1p-20f; });
    };
    // 2 * radius * rise is the x-edge's cross product; at 1e-4 its square is below 2^-20.
    CHECK_FALSE(hasTopPlane(0.0001f));
    // At 1e-2 the plane is well formed and the wall does touch the top face.
    CHECK(hasTopPlane(0.01f));
}

// CMovement_Sweep's contact planes are the shape's faces that touch (T-0317): a ledge whose top edge is below the box
// is met by the pyramid alone, a wall by the box side too. FUN_0075DE80 then gives the face the shape rides the edge
// with, which CMovement_ClimbOffset climbs along where the triangle is steep.
TEST_CASE("collision: a sweep lists the faces that touch; a low ledge's edge meets the pyramid only (T-0317)") {
    const auto shape = ConvexShape::unit({});
    const float k = kPyramidHeight;
    // The front face (normal -x) of a block at x = 1, 0.2 yards high (the box starts at radius * k = 0.565).
    const auto ledge = ow::test::requireValue(CollisionTriangle::make({1, -5, 0}, {1, 0, 0.2f}, {1, 5, 0}));
    const auto low = sweep(shape, {0, 0, 0.0f}, {1, 0, 0}, 2.0f, std::span(&ledge, 1));
    REQUIRE(low.has_value());
    REQUIRE(low->planeCount == 1);
    CHECK(low->planes[0].pyramid);
    const auto ride = pyramidContactNormal(*low);
    REQUIRE(ride.has_value());
    CHECK(ride->x == doctest::Approx(k / std::sqrt(k * k + 1.0f)));
    CHECK(ride->z == doctest::Approx(-0.4756366f)); // 0x00A37F30
    // The edge is met where the pyramid's face reaches it: its half-width there is 0.2 / k.
    CHECK(low->distance == doctest::Approx(1.0f - 0.2f / k).epsilon(0.01));

    // A wall to the top of the box: the box's side touches too, so no ride.
    const auto wall = ow::test::requireValue(CollisionTriangle::make({1, -5, 0}, {1, 0, 5}, {1, 5, 0}));
    const auto high = sweep(shape, {0, 0, 0}, {1, 0, 0}, 2.0f, std::span(&wall, 1));
    REQUIRE(high.has_value());
    CHECK(high->planeCount >= 2);
    CHECK_FALSE(pyramidContactNormal(*high).has_value());
    // Shapes without faces (the camera's cube) list none.
    CHECK(sweep(ConvexShape::cube(0.1f), {0, 0, 0}, {1, 0, 0}, 2.0f, std::span(&wall, 1))->planeCount == 0);
}

TEST_CASE("collision: the pyramid faces combine as FUN_0075DE80 combines them (T-0317)") {
    const float k = kPyramidHeight;
    const auto face = [&](float x, float y) {
        return ContactPlane{.normal = glm::normalize(glm::vec3(x * k, y * k, -1.0f)), .pyramid = true};
    };
    const auto hit = [](std::initializer_list<ContactPlane> planes) {
        SweepHit h{.distance = 0.0f, .normal = {}, .triangle = 0};
        for (const auto& p : planes) {
            h.planes[h.planeCount++] = p;
        }
        return h;
    };
    // Two perpendicular faces: their sum, unit length (0x00A37F5C).
    const auto corner = pyramidContactNormal(hit({face(1, 0), face(0, 1)}));
    REQUIRE(corner.has_value());
    CHECK(glm::length(*corner) == doctest::Approx(1.0f).epsilon(0.001));
    CHECK(corner->x == doctest::Approx(corner->y));
    // Two opposite faces (a ridge between them): straight down, so the climb is level.
    const auto ridge = pyramidContactNormal(hit({face(1, 0), face(-1, 0)}));
    REQUIRE(ridge.has_value());
    CHECK(ridge->x == doctest::Approx(0.0f));
    CHECK(ridge->z < 0.0f);
    // Three: the one alone on its axis.
    const auto three = pyramidContactNormal(hit({face(1, 0), face(0, -1), face(-1, 0)}));
    REQUIRE(three.has_value());
    CHECK(three->y < -0.5f);
    // Four: zero (no ride); none, or any face that is not the pyramid's: none.
    CHECK(glm::length(*pyramidContactNormal(hit({face(1, 0), face(-1, 0), face(0, 1), face(0, -1)}))) == 0.0f);
    CHECK_FALSE(pyramidContactNormal(hit({})).has_value());
    CHECK_FALSE(
        pyramidContactNormal(hit({face(1, 0), ContactPlane{.normal = {1, 0, 0}, .pyramid = false}})).has_value());
}

TEST_CASE("collision: the ground up is the six-plane clip's mean of the surviving cached normals (T-0564)") {
    // Hook29, the catapult at (1994.0236, 770.4730, 40.3573), radius 1.9445 and height 4.1670. The client's
    // FUN_0075EC10 kept polygons 7, 8, 9, 10 and 12 of this cache; their mean is the exact up its movement wrote.
    struct Sample {
        std::array<glm::vec3, 3> v;
        glm::vec3 n;
    };
    const glm::vec3 feet(1994.0236f, 770.4730f, 40.3573f);
    const std::vector<Sample> cache{
        Sample{
            .v =
                {
                    glm::vec3{1997.916500f, 772.916700f, 40.324500f},
                    glm::vec3{1995.833300f, 775.000000f, 40.413800f},
                    glm::vec3{1995.833300f, 770.833300f, 40.263900f},
                },
            .n = glm::vec3{0.006870f, -0.035942f, 0.999337f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1997.916500f, 772.916700f, 40.324500f},
                    glm::vec3{1995.833300f, 770.833300f, 40.263900f},
                    glm::vec3{1999.999900f, 770.833300f, 40.066700f},
                },
            .n = glm::vec3{0.047132f, -0.076102f, 0.995937f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1995.833300f, 770.833300f, 40.263900f},
                    glm::vec3{1997.916500f, 768.750000f, 39.858100f},
                    glm::vec3{1999.999900f, 770.833300f, 40.066700f},
                },
            .n = glm::vec3{0.046767f, -0.145707f, 0.988226f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1997.916500f, 768.750000f, 39.858100f},
                    glm::vec3{1995.833300f, 770.833300f, 40.263900f},
                    glm::vec3{1995.833300f, 766.666700f, 39.635500f},
                },
            .n = glm::vec3{0.043417f, -0.148974f, 0.987799f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1991.666500f, 775.000000f, 40.660200f},
                    glm::vec3{1993.749900f, 772.916700f, 40.486900f},
                    glm::vec3{1995.833300f, 775.000000f, 40.413800f},
                },
            .n = glm::vec3{0.059026f, -0.024014f, 0.997924f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1993.749900f, 772.916700f, 40.486900f},
                    glm::vec3{1995.833300f, 770.833300f, 40.263900f},
                    glm::vec3{1995.833300f, 775.000000f, 40.413800f},
                },
            .n = glm::vec3{0.070829f, -0.035853f, 0.996879f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1993.749900f, 772.916700f, 40.486900f},
                    glm::vec3{1991.666500f, 775.000000f, 40.660200f},
                    glm::vec3{1991.666500f, 770.833300f, 40.595100f},
                },
            .n = glm::vec3{0.067426f, -0.015582f, 0.997541f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1993.749900f, 772.916700f, 40.486900f},
                    glm::vec3{1991.666500f, 770.833300f, 40.595100f},
                    glm::vec3{1995.833300f, 770.833300f, 40.263900f},
                },
            .n = glm::vec3{0.079215f, -0.027426f, 0.996496f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1991.666500f, 770.833300f, 40.595100f},
                    glm::vec3{1993.749900f, 768.750000f, 40.136900f},
                    glm::vec3{1995.833300f, 770.833300f, 40.263900f},
                },
            .n = glm::vec3{0.078476f, -0.138674f, 0.987195f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1993.749900f, 768.750000f, 40.136900f},
                    glm::vec3{1995.833300f, 766.666700f, 39.635500f},
                    glm::vec3{1995.833300f, 770.833300f, 40.263900f},
                },
            .n = glm::vec3{0.088482f, -0.148543f, 0.984943f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1993.749900f, 768.750000f, 40.136900f},
                    glm::vec3{1991.666500f, 770.833300f, 40.595100f},
                    glm::vec3{1991.666500f, 766.666700f, 39.978200f},
                },
            .n = glm::vec3{0.070946f, -0.146087f, 0.986665f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1993.749900f, 768.750000f, 40.136900f},
                    glm::vec3{1991.666500f, 766.666700f, 39.978200f},
                    glm::vec3{1995.833300f, 766.666700f, 39.635500f},
                },
            .n = glm::vec3{0.080964f, -0.155933f, 0.984413f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1989.583300f, 772.916700f, 40.924200f},
                    glm::vec3{1991.666500f, 770.833300f, 40.595100f},
                    glm::vec3{1991.666500f, 775.000000f, 40.660200f},
                },
            .n = glm::vec3{0.140909f, -0.015461f, 0.989801f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1989.583300f, 772.916700f, 40.924200f},
                    glm::vec3{1987.499900f, 770.833300f, 40.970000f},
                    glm::vec3{1991.666500f, 770.833300f, 40.595100f},
                },
            .n = glm::vec3{0.089412f, -0.067590f, 0.993818f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1987.499900f, 770.833300f, 40.970000f},
                    glm::vec3{1989.583300f, 768.750000f, 40.510900f},
                    glm::vec3{1991.666500f, 770.833300f, 40.595100f},
                },
            .n = glm::vec3{0.088861f, -0.128769f, 0.987696f},
        },
        Sample{
            .v =
                {
                    glm::vec3{1989.583300f, 768.750000f, 40.510900f},
                    glm::vec3{1991.666500f, 766.666700f, 39.978200f},
                    glm::vec3{1991.666500f, 770.833300f, 40.595100f},
                },
            .n = glm::vec3{0.105901f, -0.145647f, 0.983694f},
        },
    };
    std::vector<CollisionTriangle> triangles;
    triangles.reserve(cache.size());
    for (const auto& s : cache) {
        auto t = ow::test::requireValue(CollisionTriangle::make(s.v[0] - feet, s.v[1] - feet, s.v[2] - feet));
        t.normal = s.n; // the cache holds the triangle's normal, not the clipped polygon's
        triangles.push_back(t);
    }
    const auto up = clippedGroundNormal(triangles, 1.9445f, 4.1667f);
    CHECK(std::abs(up.x - 0.073502236f) < 1e-5f);
    CHECK(std::abs(up.y + 0.072847132f) < 1e-5f);
    CHECK(std::abs(up.z - 0.994630945f) < 1e-5f);

    // The zero-answer fallback is still the client's straight up, and a degenerate box cannot produce a tilt.
    CHECK(clippedGroundNormal({}, 1.9445f, 4.1667f) == glm::vec3(0.0f, 0.0f, 1.0f));
    CHECK(clippedGroundNormal(triangles, 0.0f, 4.1667f) == glm::vec3(0.0f, 0.0f, 1.0f));
}
