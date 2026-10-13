#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/collision.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <set>
#include <span>
#include <string>

using namespace ow::world;

TEST_CASE("collision: a sweep stops short of a wall and reports its normal") {
    const auto wall = CollisionTriangle::make({2, -5, -5}, {2, 5, -5}, {2, 0, 5});
    REQUIRE(wall.has_value());
    const auto facing = *CollisionTriangle::make({2, -5, -5}, {2, 0, 5}, {2, 5, -5}); // normal -x, towards us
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

namespace {
glm::vec3 vec(const std::array<float, 3>& a) { return {a[0], a[1], a[2]}; }
} // namespace

// The sweep is one-sided, so the winding has to give outward normals: compare with the normals the
// files carry (WMO vertex normals, M2 collision face normals).
TEST_CASE("collision: WMO and M2 triangles wind with their normals outward" * doctest::skip(!ow::test::clientDir())) {
    using namespace ow::formats;
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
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
            agree += glm::dot(n, t->normal) > 0.0f;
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
        if (count * 3 != m2->collisionIndices.size() || offset + std::size_t{count} * 12 > d.size()) continue;
        for (std::uint32_t f = 0; f < count; ++f) {
            const auto p = [&](std::size_t k) { return vec(m2->collisionPositions[m2->collisionIndices[f * 3 + k]]); };
            const auto t = CollisionTriangle::make(p(0), p(1), p(2));
            if (!t) continue;
            const glm::vec3 n(ow::core::readAt<float>(d, offset + f * 12),
                              ow::core::readAt<float>(d, offset + f * 12 + 4),
                              ow::core::readAt<float>(d, offset + f * 12 + 8));
            agree += glm::dot(n, t->normal) > 0.0f;
            ++total;
        }
    }
    CAPTURE(total);
    CHECK(total > 100);
    CHECK(static_cast<double>(agree) / static_cast<double>(total) > 0.97);
}
