#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/world/liquid.hpp"
#include "ow/world/liquid_grid.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace ow;
using namespace ow::world;

namespace {

// One MH2O instance covering the whole 8x8 chunk of chunk 0, as the client lays it out: vertex (r, c)
// sits at (chunk.x - (y + r) * kUnitSize, chunk.y - (x + c) * kUnitSize), so the chunk's position
// decides where in the world the instance is - adtWith() puts it somewhere. Heights slope from `low`
// at r = 0 to `high` at r = `height`, so a query at a known row reads back a known height.
formats::AdtLiquid flatLiquid(float low, float high, int height) {
    formats::AdtLiquid l;
    l.chunk = 0;
    l.type = 1; // water
    l.vertexFormat = 0;
    l.x = 0;
    l.y = 0;
    l.width = 8;
    l.height = static_cast<std::uint8_t>(height);
    l.minHeight = low;
    l.maxHeight = high;
    l.cells = ~0ull;
    l.heights.resize(static_cast<std::size_t>(height + 1) * 9);
    for (int r = 0; r <= height; ++r) {
        for (int c = 0; c <= 8; ++c) {
            l.heights[(static_cast<std::size_t>(r) * 9) + static_cast<std::size_t>(c)] =
                low + (high - low) * static_cast<float>(r) / static_cast<float>(height);
        }
    }
    return l;
}

// The chunk the liquid lives in, at the tile position the test uses. A chunk whose high corner is the
// world origin is tile (32, 32)'s (formats::TileCoord::at), which is the tile the tests add it to: the
// grid only looks at the tile under the point.
formats::AdtFile adtWith(formats::AdtLiquid liquid, float chunkX, float chunkY) {
    formats::AdtFile adt;
    formats::AdtChunk chunk;
    chunk.position = {chunkX, chunkY, 0.0f};
    adt.chunks.assign(1, chunk);
    liquid.chunk = 0;
    adt.liquids.push_back(std::move(liquid));
    return adt;
}

// A position `rows` cells down from the chunk's high corner, on a cell boundary column.
glm::dvec2 inChunk(double chunkX, double chunkY, int rows, int columns = 0) {
    const auto u = static_cast<double>(ow::formats::kUnitSize);
    return {chunkX - rows * u, chunkY - columns * u};
}

} // namespace

TEST_CASE("liquid grid: the surface under a point is the MH2O height, interpolated") {
    LiquidGrid grid;
    // A lake at 5.0 that rises to 9.0 over four rows.
    grid.addTile(32, 32, adtWith(flatLiquid(5.0f, 9.0f, 4), 0.0f, 0.0f));
    CHECK(grid.tileCount() == 1);

    const auto atRow0 = grid.surfaceAt(inChunk(0.0, 0.0, 0));
    REQUIRE(atRow0.has);
    CHECK(atRow0.height == doctest::Approx(5.0f));
    CHECK_FALSE(atRow0.wmo);
    // `height` is a *cell* count, so the last cell is row 3 and its far edge is vertex row 4: query
    // inside that last cell, which is what the client does for a point on a boundary too (floor).
    const auto lastCell = grid.surfaceAt(inChunk(0.0, 0.0, 3) + glm::dvec2(-0.5 * ow::formats::kUnitSize, 0.0));
    REQUIRE(lastCell.has);
    CHECK(lastCell.height == doctest::Approx(5.0f + 4.0f * (3.5f / 4.0f)));
    // Halfway down the first cell of row 2: 5 + 4 * (2.5 / 4) = 7.5.
    const auto halfway = grid.surfaceAt(inChunk(0.0, 0.0, 2) + glm::dvec2(-0.5 * ow::formats::kUnitSize, 0.0));
    REQUIRE(halfway.has);
    CHECK(halfway.height == doctest::Approx(5.0f + 4.0f * (2.5f / 4.0f)));
}

TEST_CASE("liquid grid: no liquid, and cells without liquid, answer nothing") {
    LiquidGrid grid;
    CHECK_FALSE(grid.surfaceAt({0.0, 0.0}).has);

    auto liquid = flatLiquid(5.0f, 9.0f, 4);
    liquid.cells = 0x0000000000000001ull; // only cell (0, 0) has liquid
    grid.addTile(32, 32, adtWith(liquid, 0.0f, 0.0f));
    CHECK(grid.surfaceAt(inChunk(0.0, 0.0, 0)).has);
    // Two rows down is a different cell: dry.
    CHECK_FALSE(grid.surfaceAt(inChunk(0.0, 0.0, 2)).has);
    // Past the instance's own rows: dry.
    CHECK_FALSE(grid.surfaceAt(inChunk(0.0, 0.0, 9)).has);
    // Water filed under another tile is not the water under this point.
    LiquidGrid elsewhere;
    elsewhere.addTile(31, 32, adtWith(liquid, 0.0f, 0.0f));
    CHECK_FALSE(elsewhere.surfaceAt(inChunk(0.0, 0.0, 0)).has);
    grid.removeTile(32, 32);
    CHECK(grid.tileCount() == 0);
    CHECK_FALSE(grid.surfaceAt(inChunk(0.0, 0.0, 0)).has);
}

TEST_CASE("liquid grid: a tile with no liquids is not kept at all") {
    LiquidGrid grid;
    formats::AdtFile empty;
    formats::AdtChunk chunk;
    chunk.position = {0.0, 0.0, 0.0f};
    empty.chunks.assign(1, chunk);
    grid.addTile(3, 4, empty);
    CHECK(grid.tileCount() == 0);
    // A type the client could not resolve (0) is dropped, like the renderer drops it.
    auto unresolved = flatLiquid(1.0f, 2.0f, 1);
    unresolved.type = 0;
    grid.addTile(32, 32, adtWith(unresolved, 0.0f, 0.0f));
    CHECK(grid.tileCount() == 0);
}

TEST_CASE("liquid grid: a WMO group's MLIQ answers in the group's own space") {
    // A 2x2-cell grid at z 10, placed at (100, 200, 3) - so the world height is 13.
    ow::formats::WmoLiquid liquid;
    liquid.xVerts = 3;
    liquid.yVerts = 3;
    liquid.xTiles = 2;
    liquid.yTiles = 2;
    liquid.corner = {0.0f, 0.0f, 0.0f};
    liquid.tiles = {0, 0, 0, 0}; // all four cells have liquid
    liquid.heights.assign(9, 10.0f);

    LiquidGrid grid;
    const glm::dvec3 position{100.0, 200.0, 3.0};
    grid.addWmoLiquid(liquid, 1, position, glm::mat3(1.0f), 42);
    CHECK(grid.wmoCount() == 1);

    const auto here = grid.surfaceAt({100.5, 200.5});
    REQUIRE(here.has);
    CHECK(here.wmo);
    CHECK(here.height == doctest::Approx(13.0f));
    // Far away: no liquid.
    CHECK_FALSE(grid.surfaceAt({2000.0, 2000.0}).has);

    // A cell without liquid answers nothing: tiles[y * xTiles + x], nibble 0xF = dry.
    liquid.tiles = {0, 0x0F, 0, 0};
    grid.removeWmo(42);
    grid.addWmoLiquid(liquid, 1, position, glm::mat3(1.0f), 42);
    CHECK(grid.wmoCount() == 1);
    const auto dry = grid.surfaceAt({104.3, 200.5}); // column 1
    CHECK_FALSE(dry.has);
    const auto wet = grid.surfaceAt({100.5, 200.5}); // column 0
    CHECK(wet.has);
    grid.removeWmo(42);
    CHECK(grid.wmoCount() == 0);
}

TEST_CASE("liquid grid: the higher surface wins when both a group and the terrain have water") {
    ow::formats::WmoLiquid liquid;
    liquid.xVerts = 2;
    liquid.yVerts = 2;
    liquid.xTiles = 1;
    liquid.yTiles = 1;
    liquid.corner = {0.0f, 0.0f, 0.0f};
    liquid.tiles = {0};
    liquid.heights.assign(4, 40.0f);
    LiquidGrid grid;
    grid.addTile(32, 32, adtWith(flatLiquid(1.0f, 2.0f, 8), 0.0f, 0.0f));
    // The group's grid starts at its corner, so place it where the terrain's water already is.
    grid.addWmoLiquid(liquid, 1, glm::dvec3(-20.0, -20.0, 5.0), glm::mat3(1.0f), 7);
    const auto both = grid.surfaceAt({-18.0, -18.0});
    REQUIRE(both.has);
    CHECK(both.height == doctest::Approx(45.0f)); // 40 + the placement's z
    CHECK(both.wmo);
}

TEST_CASE("liquid grid: the camera's triangles are two per wet cell, on the surface the height query gives") {
    LiquidGrid grid;
    auto liquid = flatLiquid(5.0f, 9.0f, 4);
    liquid.cells = 0x0000000000000101ull; // cells (row 0, column 0) and (row 1, column 0)
    grid.addTile(32, 32, adtWith(liquid, 0.0f, 0.0f));
    const auto u = ow::formats::kUnitSize;
    // A box around the first column's first two rows (x from 0 down to -2u, y around column 0).
    const glm::dvec3 origin(-u, -0.5 * u, 0.0);
    std::vector<CollisionTriangle> out;
    grid.triangles(origin, {-1.5f * u, -1.0f * u, -10.0f}, {1.5f * u, 1.0f * u, 20.0f}, out);
    REQUIRE(out.size() == 4);
    // Every vertex is on the grid, with the height the query reads there.
    for (const auto& t : out) {
        for (const auto& v : t.v) {
            const glm::dvec2 at(origin.x + v.x, origin.y + v.y);
            const auto row = static_cast<int>(std::lround(-at.x / u));
            CHECK(v.z + static_cast<float>(origin.z) == doctest::Approx(5.0f + 4.0f * static_cast<float>(row) / 4.0f));
        }
    }
    // Nothing outside the box.
    out.clear();
    grid.triangles(origin, {100.0f, 100.0f, 0.0f}, {110.0f, 110.0f, 1.0f}, out);
    CHECK(out.empty());
}

TEST_CASE("liquid grid: a box over a tile border gets the triangles of the tiles on both sides") {
    LiquidGrid grid;
    const auto u = ow::formats::kUnitSize;
    // Tile (32, 32) ends at the world origin going up; tile (31, 31) starts there, its chunk 8 units further.
    grid.addTile(32, 32, adtWith(flatLiquid(5.0f, 5.0f, 8), 0.0f, 0.0f));
    grid.addTile(31, 31, adtWith(flatLiquid(5.0f, 5.0f, 8), 8.0f * u, 8.0f * u));
    // And one far away, which the box does not reach.
    grid.addTile(20, 20,
                 adtWith(flatLiquid(5.0f, 5.0f, 8), 12.0f * ow::formats::kTileSize, 12.0f * ow::formats::kTileSize));
    std::vector<CollisionTriangle> out;
    grid.triangles(glm::dvec3(0.0), {-u, -u, 0.0f}, {u, u, 10.0f}, out);
    std::vector<float> xs;
    for (const auto& t : out) {
        for (const auto& v : t.v) {
            xs.push_back(v.x);
        }
    }
    CHECK(std::ranges::all_of(xs, [&](float x) { return std::abs(x) <= 2.0f * u; }));
    CHECK(std::ranges::any_of(xs, [](float x) { return x < 0.0f; }));
    CHECK(std::ranges::any_of(xs, [](float x) { return x > 0.0f; }));
}

TEST_CASE("liquid grid: a WMO group's MLIQ gives the projector two triangles per wet tile, on its surface") {
    // A 2x2-tile grid at z 10 placed at (100, 200, 3); tile (column 1, row 0) is dry.
    ow::formats::WmoLiquid liquid;
    liquid.xVerts = 3;
    liquid.yVerts = 3;
    liquid.xTiles = 2;
    liquid.yTiles = 2;
    liquid.corner = {0.0f, 0.0f, 0.0f};
    liquid.tiles = {0, 0x0F, 0, 0};
    liquid.heights.assign(9, 10.0f);
    LiquidGrid grid;
    grid.addWmoLiquid(liquid, 1, glm::dvec3(100.0, 200.0, 3.0), glm::mat3(1.0f), 42);
    const auto u = static_cast<float>(ow::formats::kUnitSize);

    // A box over the whole grid: three wet tiles, six triangles, all at the world height 13; the camera's terrain
    // query leaves them out.
    const glm::dvec3 origin(100.0, 200.0, 13.0);
    std::vector<CollisionTriangle> out;
    grid.wmoTriangles(origin, {-1.0f, -1.0f, -2.0f}, {2.0f * u + 1.0f, 2.0f * u + 1.0f, 2.0f}, out);
    CHECK(out.size() == 6);
    for (const auto& t : out) {
        for (const auto& v : t.v) {
            CHECK(v.z == doctest::Approx(0.0f));
        }
    }
    out.clear();
    grid.triangles(origin, {-1.0f, -1.0f, -2.0f}, {2.0f * u + 1.0f, 2.0f * u + 1.0f, 2.0f}, out);
    CHECK(out.empty());

    // A box inside tile (0, 0): only its two triangles (the others' corners are all past one face of the box).
    out.clear();
    grid.wmoTriangles(origin, {0.1f * u, 0.1f * u, -2.0f}, {0.4f * u, 0.4f * u, 2.0f}, out);
    CHECK(out.size() == 2);
    // A box below the surface: nothing.
    out.clear();
    grid.wmoTriangles(origin, {-1.0f, -1.0f, -6.0f}, {2.0f * u, 2.0f * u, -4.0f}, out);
    CHECK(out.empty());
}

TEST_CASE("liquid grid: the water-walking query keeps only LiquidType flag-4 instances (T-0464)") {
    // CMovement_CollisionQueryFlags' 0x10000 alone filters both MH2O (0x007A5A60) and MLIQ (0x007C94B0) by
    // LiquidType byte +8 & 0x4; 0x20000 (swimming/flight) keeps every liquid.
    LiquidTypes types;
    types.types[1].flags = LiquidTypes::kFlagWaterWalkable;
    types.types[2].flags = 0;
    const auto u = static_cast<float>(ow::formats::kUnitSize);

    auto walkable = flatLiquid(10.0f, 10.0f, 1);
    walkable.type = 1;
    walkable.cells = 1ull;
    auto ordinary = flatLiquid(20.0f, 20.0f, 1);
    ordinary.type = 2;
    ordinary.cells = 1ull;
    auto adt = adtWith(walkable, 0.0f, 0.0f);
    adt.liquids.push_back(ordinary);
    LiquidGrid grid;
    grid.addTile(32, 32, adt, &types);

    const glm::dvec3 origin(-0.5 * u, -0.5 * u, 0.0);
    const glm::vec3 lo(-u, -u, -1.0f);
    const glm::vec3 hi(u, u, 30.0f);
    std::vector<CollisionTriangle> all;
    std::vector<CollisionTriangle> walk;
    grid.triangles(origin, lo, hi, all);
    grid.triangles(origin, lo, hi, walk, true);
    REQUIRE(all.size() == 4); // two instances, two triangles each
    REQUIRE(walk.size() == 2);
    for (const auto& t : walk) {
        for (const auto& v : t.v) {
            CHECK(v.z == doctest::Approx(10.0f));
        }
    }

    ow::formats::WmoLiquid liquid;
    liquid.xVerts = 2;
    liquid.yVerts = 2;
    liquid.xTiles = 1;
    liquid.yTiles = 1;
    liquid.corner = {0.0f, 0.0f, 0.0f};
    liquid.tiles = {0};
    liquid.heights.assign(4, 10.0f);
    grid.addWmoLiquid(liquid, 1, glm::dvec3(100.0, 200.0, 0.0), glm::mat3(1.0f), 42, &types);
    grid.addWmoLiquid(liquid, 2, glm::dvec3(100.0, 200.0, 10.0), glm::mat3(1.0f), 43, &types);
    const glm::dvec3 wmoOrigin(100.0, 200.0, 10.0);
    const glm::vec3 wmoLo(-1.0f, -1.0f, -5.0f);
    const glm::vec3 wmoHi(u + 1.0f, u + 1.0f, 15.0f);
    all.clear();
    walk.clear();
    grid.wmoTriangles(wmoOrigin, wmoLo, wmoHi, all);
    grid.wmoTriangles(wmoOrigin, wmoLo, wmoHi, walk, true);
    CHECK(all.size() == 4);
    REQUIRE(walk.size() == 2);
    for (const auto& t : walk) {
        for (const auto& v : t.v) {
            CHECK(v.z == doctest::Approx(0.0f)); // the 10-yard surface, not the 20-yard one
        }
    }
}
