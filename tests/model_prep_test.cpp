#include "test_env.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/formats/adt.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/liquid.hpp"
#include "ow/world/model_prep.hpp"
#include "ow/world/terrain.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace ow::formats;
using namespace ow::world;

namespace {

ow::vfs::FileSystem clientFileSystem() {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    return fs;
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions
// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("world: prepareM2 builds Elwynn LampPost vertices" * doctest::skip(!ow::test::clientDir())) {
    const auto fs = clientFileSystem();
    constexpr auto kPath = R"(World\Azeroth\Elwynn\PassiveDoodads\LampPost\LampPost.m2)";
    auto prepared = prepareM2(fs, kPath);
    REQUIRE_MESSAGE(prepared.has_value(), (prepared ? "" : prepared.error()));

    CHECK(prepared->key == R"(world\azeroth\elwynn\passivedoodads\lamppost\lamppost.m2)");
    CHECK(prepared->m2.bones.size() == 6);
    CHECK(prepared->skin.vertices.size() == 76);
    CHECK(prepared->vertices.size() == prepared->skin.vertices.size());
    CHECK(prepared->sequence == prepared->m2.dataSequence(prepared->m2.findSequence(0).value_or(0)));
    CHECK(prepared->standLoaded);

    const auto sourceIndex = prepared->skin.vertices.front();
    const auto& source = prepared->m2.vertices[sourceIndex];
    const auto& first = prepared->vertices.front();
    CHECK(first.pos[0] == doctest::Approx(source.position[0]));
    CHECK(first.pos[1] == doctest::Approx(source.position[1]));
    CHECK(first.pos[2] == doctest::Approx(source.position[2]));
    CHECK(first.uv[0] == doctest::Approx(source.uv0[0]));
    CHECK(first.uv[1] == doctest::Approx(source.uv0[1]));
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("world: prepareWmo builds Northshire Abbey group vertices" * doctest::skip(!ow::test::clientDir())) {
    const auto fs = clientFileSystem();
    auto adtBytes = fs.read(adtPath("Azeroth", 32, 48));
    REQUIRE(adtBytes.has_value());
    auto adt = parseAdt(*adtBytes, false);
    REQUIRE(adt.has_value());
    const auto wmo = std::ranges::find_if(
        adt->wmos, [](const AdtWmoPlacement& placement) { return placement.model.contains("NSABBEY"); });
    REQUIRE(wmo != adt->wmos.end());
    auto prepared = prepareWmo(fs, wmo->model);
    REQUIRE_MESSAGE(prepared.has_value(), (prepared ? "" : prepared.error()));

    CHECK(prepared->key == ow::core::toLowerAscii(wmo->model));
    CHECK(prepared->root.groupCount > 0);
    REQUIRE_FALSE(prepared->groups.empty());
    const auto& group = prepared->groups.front();
    CHECK(group.index == 0);
    CHECK(group.vertices.size() == group.group.positions.size());
    CHECK(group.vertices.size() > 100);
    CHECK(group.vertices.size() == group.group.normals.size());
    CHECK(group.vertices.size() == group.group.uvs.size());
    for (std::size_t axis = 0; axis < 3; ++axis) {
        CHECK(group.vertices.front().pos[axis] == doctest::Approx(group.group.positions.front()[axis]));
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
        CHECK(group.vertices.front().normal[axis] == doctest::Approx(group.group.normals.front()[axis]));
    }
    CHECK(group.vertices.front().uv[0] == doctest::Approx(group.group.uvs.front()[0]));
    CHECK(group.vertices.front().uv[1] == doctest::Approx(group.group.uvs.front()[1]));
    CHECK(group.vertices.front().color == group.group.colors.front());
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("world: buildTerrainMesh builds Elwynn tile geometry" * doctest::skip(!ow::test::clientDir())) {
    const auto fs = clientFileSystem();
    auto bytes = fs.read(adtPath("Azeroth", 32, 48));
    REQUIRE(bytes.has_value());
    auto adt = parseAdt(*bytes, false);
    REQUIRE(adt.has_value());

    auto mesh = buildTerrainMesh(*adt, 32, 48);
    REQUIRE(mesh.chunks.size() == 256);
    CHECK(mesh.vertices.size() == 256 * kChunkVertices);
    CHECK(mesh.alpha.size() == 256 * 64 * 64 * 4);
    CHECK(mesh.origin.x == doctest::Approx(adt->chunks.front().position[0]));
    CHECK(mesh.origin.y == doctest::Approx(adt->chunks.front().position[1]));
    CHECK(mesh.origin.z == 0.0);

    const auto& chunk = adt->chunks.front();
    const auto expected = chunk.vertexPosition(0);
    const auto& first = mesh.vertices.front();
    CHECK(first.pos[0] == doctest::Approx(expected[0] - static_cast<float>(mesh.origin.x)));
    CHECK(first.pos[1] == doctest::Approx(expected[1] - static_cast<float>(mesh.origin.y)));
    CHECK(first.pos[2] == doctest::Approx(expected[2]));
    CHECK(mesh.chunks.front().textures[0] == static_cast<int>(chunk.layers.front().textureId));
    CHECK(mesh.chunks.front().indexCount > 0);
    CHECK(std::ranges::any_of(mesh.vertices, [](const TerrainVertex& v) { return std::isfinite(v.pos[2]); }));
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("world: liquidFramePaths finds Elwynn slow water frames" * doctest::skip(!ow::test::clientDir())) {
    const auto fs = clientFileSystem();
    const ow::db::Database db(fs);
    auto types = LiquidTypes::load(db);
    REQUIRE_MESSAGE(types.has_value(), (types ? "" : types.error()));

    const auto& slowWater = types->find(5);
    CHECK(slowWater.texture.find("%d") != std::string::npos);
    const auto paths = liquidFramePaths(fs, slowWater);
    REQUIRE(paths.size() == 30);
    CHECK(paths.front() == R"(XTextures\river\lake_a.1.blp)");
    CHECK(paths[1] == R"(XTextures\river\lake_a.2.blp)");
    CHECK(paths.back() == R"(XTextures\river\lake_a.30.blp)");
    CHECK(fs.exists(paths.front()));
    CHECK(fs.exists(paths.back()));
}
// NOLINTEND(readability-function-cognitive-complexity)
