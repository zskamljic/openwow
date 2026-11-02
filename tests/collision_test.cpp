#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/collision.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <numbers>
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
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 28.
    CHECK(hit->distance == doctest::Approx(2.0f - UnitShape{}.radius).epsilon(0.01));
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 28.
    CHECK(hit->normal.x == doctest::Approx(-1.0f));
    // One-sided: the back of the wall lets the shape through, and so does a short move.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 23.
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
// NOLINTNEXTLINE(bugprone-throwing-static-initialization) doctest registers each TEST_CASE as a static object
TEST_CASE("collision: WMO and M2 triangles wind with their normals outward" * doctest::skip(!ow::test::clientDir())) {
    using namespace ow::formats;
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto adt = parseAdt(*fs.read(adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());

    std::size_t agree = 0, total = 0;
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
            if (!group->collides(f)) continue;
            const auto at = [&](std::size_t k) { return group->indices[f * 3 + k]; };
            const auto t = CollisionTriangle::make(vec(group->positions[at(0)]), vec(group->positions[at(1)]),
                                                   vec(group->positions[at(2)]));
            if (!t) continue;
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
    for (const auto& d : adt->doodads) models.insert(m2Path(d.model));
    for (const auto& path : models) {
        const auto bytes = fs.read(path);
        if (!bytes) continue;
        const auto m2 = parseM2(*bytes);
        if (!m2 || m2->collisionIndices.empty()) continue;
        // M2 header 0xE8: one face normal per collision triangle.
        const std::span<const std::uint8_t> d(*bytes);
        const auto count = ow::core::readAt<std::uint32_t>(d, 0xE8), offset = ow::core::readAt<std::uint32_t>(d, 0xEC);
        if (std::size_t{count} * 3 != m2->collisionIndices.size() || offset + std::size_t{count} * 12 > d.size()) {
            continue;
        }
        for (std::uint32_t f = 0; f < count; ++f) {
            const auto p = [&](std::size_t k) {
                return vec(m2->collisionPositions[m2->collisionIndices[(std::size_t{f} * 3) + k]]);
            };
            const auto t = CollisionTriangle::make(p(0), p(1), p(2));
            if (!t) continue;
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
