#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

using namespace ow::formats;

TEST_CASE("adt: tile lookup and paths") {
    CHECK(TileCoord::at(-8950.0f, -132.5f) == TileCoord{32, 48}); // Northshire
    CHECK(adtPath("Azeroth", 32, 48) == "World\\Maps\\Azeroth\\Azeroth_32_48.adt");
    CHECK(wdtPath("Azeroth") == "World\\Maps\\Azeroth\\Azeroth.wdt");
}

TEST_CASE("adt: Elwynn tile 32_48 from the real client" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    auto wdtBytes = fs.read(wdtPath("Azeroth"));
    REQUIRE(wdtBytes.has_value());
    auto wdt = parseWdt(*wdtBytes);
    REQUIRE(wdt.has_value());
    CHECK(wdt->hasTile(32, 48));
    CHECK_FALSE(wdt->bigAlpha());

    auto bytes = fs.read(adtPath("Azeroth", 32, 48));
    REQUIRE(bytes.has_value());
    auto adt = parseAdt(*bytes, wdt->bigAlpha());
    REQUIRE_MESSAGE(adt.has_value(), (adt ? "" : adt.error()));
    CHECK(adt->chunks.size() == 256);
    CHECK_FALSE(adt->textures.empty());

    const auto& first = adt->chunks[0];
    CHECK(first.indexX == 0);
    CHECK(first.indexY == 0);
    // Chunk 0 sits in the tile corner with the largest x and y.
    CHECK(first.position[0] == doctest::Approx((32 - 48) * kTileSize).epsilon(0.001));
    CHECK(first.position[1] == doctest::Approx((32 - 32) * kTileSize).epsilon(0.001));

    for (const auto& c : adt->chunks) {
        REQUIRE(c.layers.size() >= 1);
        REQUIRE(c.layers.size() <= 4);
        CHECK(c.alpha.size() == c.layers.size());
        for (const auto& l : c.layers) CHECK(l.textureId < adt->textures.size());
        for (float h : c.heights) CHECK(std::isfinite(h));
        // Normals are unit-ish vectors pointing mostly up (stored z is at index 1).
        CHECK(c.normals[0][2] > 0); // z (up) is the third component
    }
    // Neighbouring chunks share their border vertices exactly.
    const auto& a = adt->chunks[0];
    const auto& b = adt->chunks[1]; // indexX 1: next along -y
    for (int row = 0; row < 9; ++row) {
        const auto pa = a.vertexPosition(row * 17 + 8);
        const auto pb = b.vertexPosition(row * 17 + 0);
        CHECK(pa[0] == doctest::Approx(pb[0]).epsilon(1e-4));
        CHECK(pa[1] == doctest::Approx(pb[1]).epsilon(1e-4));
        CHECK(pa[2] == doctest::Approx(pb[2]).epsilon(0.01));
    }
}

TEST_CASE("adt: MH2O liquids of Elwynn tile 32_49 (Crystal Lake)" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    auto bytes = fs.read(adtPath("Azeroth", 32, 49));
    REQUIRE(bytes.has_value());
    auto adt = parseAdt(*bytes, false);
    REQUIRE(adt.has_value());
    // 73 instances, all "Slow Water" (LiquidType 5) with heights + depths (format 0).
    CHECK(adt->liquids.size() == 73);
    bool lake = false;
    for (const auto& l : adt->liquids) {
        CHECK(l.type == 5);
        CHECK(l.vertexFormat == 0);
        const std::size_t n = std::size_t{l.width + 1u} * (l.height + 1u);
        CHECK(l.heights.size() == n);
        CHECK(l.depths.size() == n);
        CHECK(l.x + l.width <= 8);
        CHECK(l.y + l.height <= 8);
        CHECK(l.cells != 0);
        // Only vertices of cells that have liquid carry real heights (the others are 0), and
        // maxHeight can be a few hundredths below the true maximum.
        for (int r = 0; r <= l.height; ++r) {
            for (int c = 0; c <= l.width; ++c) {
                bool used = false;
                for (int dr = -1; dr <= 0; ++dr)
                    for (int dc = -1; dc <= 0; ++dc) {
                        const int cr = r + dr, cc = c + dc;
                        if (cr >= 0 && cc >= 0 && cr < l.height && cc < l.width && l.hasCell(l.x + cc, l.y + cr))
                            used = true;
                    }
                if (!used) continue;
                const float h = l.heights[static_cast<std::size_t>(r * (l.width + 1) + c)];
                CHECK(h >= l.minHeight - 0.1f);
                CHECK(h <= l.maxHeight + 0.1f);
            }
        }
        // Crystal Lake's surface sits at z 57.6 around (-9417, -150).
        const auto& c = adt->chunks[l.chunk];
        if (std::abs(c.position[0] - -9400.0f) < 34.0f && std::abs(c.position[1] - -133.3f) < 34.0f &&
            std::abs(l.minHeight - 57.6f) < 0.1f)
            lake = true;
    }
    CHECK(lake);
}

TEST_CASE("adt: every Azeroth tile parses" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    auto wdt = parseWdt(*fs.read(wdtPath("Azeroth")));
    REQUIRE(wdt.has_value());
    int tiles = 0;
    for (int ty = 0; ty < 64; ++ty)
        for (int tx = 0; tx < 64; ++tx) {
            if (!wdt->hasTile(tx, ty)) continue;
            auto bytes = fs.read(adtPath("Azeroth", tx, ty));
            REQUIRE_MESSAGE(bytes.has_value(), adtPath("Azeroth", tx, ty));
            auto adt = parseAdt(*bytes, wdt->bigAlpha());
            REQUIRE_MESSAGE(adt.has_value(), adtPath("Azeroth", tx, ty), " ", (adt ? "" : adt.error()));
            ++tiles;
        }
    CHECK(tiles > 600);
}

TEST_CASE("wmo: Northshire Abbey placement and model" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    auto adt = parseAdt(*fs.read(adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());
    const auto it =
        std::ranges::find_if(adt->wmos, [](const AdtWmoPlacement& p) { return p.model.contains("NSABBEY"); });
    REQUIRE(it != adt->wmos.end());
    CHECK(it->uniqueId == 10286);

    auto root = parseWmoRoot(*fs.read(it->model));
    REQUIRE_MESSAGE(root.has_value(), (root ? "" : root.error()));
    CHECK(root->groupCount > 0);
    CHECK(root->groups.size() == root->groupCount);
    CHECK_FALSE(root->materials.empty());
    for (const auto& m : root->materials) CHECK_FALSE(m.texture1.empty());

    for (std::uint32_t i = 0; i < root->groupCount; ++i) {
        auto bytes = fs.read(wmoGroupPath(it->model, i));
        REQUIRE_MESSAGE(bytes.has_value(), wmoGroupPath(it->model, i));
        auto group = parseWmoGroup(*bytes);
        REQUIRE_MESSAGE(group.has_value(), wmoGroupPath(it->model, i), ": ", (group ? "" : group.error()));
        CHECK(group->batches.size() ==
              std::size_t(group->transBatchCount) + group->intBatchCount + group->extBatchCount);
        for (const auto& b : group->batches) CHECK(b.material < root->materials.size());
    }
}

TEST_CASE("m2: Elwynn doodads from tile 32_48 parse with their skins" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    auto adt = parseAdt(*fs.read(adtPath("Azeroth", 32, 48)), false);
    REQUIRE(adt.has_value());
    CHECK(adt->doodads.size() == 785);
    CHECK(adt->doodads.front().scale == doctest::Approx(1.0f));

    std::set<std::string> models;
    for (const auto& d : adt->doodads) models.insert(m2Path(d.model));
    CHECK(models.size() == 75);
    for (const auto& path : models) {
        auto bytes = fs.read(path);
        REQUIRE_MESSAGE(bytes.has_value(), path);
        auto model = parseM2(*bytes);
        REQUIRE_MESSAGE(model.has_value(), path, ": ", (model ? "" : model.error()));
        REQUIRE(model->skinCount >= 1);
        auto skinBytes = fs.read(m2SkinPath(path, 0));
        REQUIRE_MESSAGE(skinBytes.has_value(), m2SkinPath(path, 0));
        auto skin = parseM2Skin(*skinBytes);
        REQUIRE_MESSAGE(skin.has_value(), m2SkinPath(path, 0), ": ", (skin ? "" : skin.error()));
        for (auto v : skin->vertices) CHECK(v < model->vertices.size());
        for (const auto& b : skin->batches) {
            CHECK(b.skinSectionIndex < skin->sections.size());
            CHECK(b.materialIndex < model->materials.size());
            CHECK(b.textureComboIndex < model->textureLookup.size());
        }
    }
}

TEST_CASE("wmo: liquid type resolution") {
    WmoGroup g;
    g.groupLiquid = 5; // MOHD flag 0x4: already a LiquidType id (Slow Water) -> WMO Water
    CHECK(wmoLiquidType(0x4, g) == 13);
    g.flags = 0x80000; // water in a group flagged as ocean
    CHECK(wmoLiquidType(0x4, g) == 14);
    g.flags = 0;
    g.groupLiquid = 2; // old files: kind + 1, so 2 means kind 2 (magma) -> id 3 -> WMO Magma
    CHECK(wmoLiquidType(0, g) == 19);
    g.groupLiquid = 3; // slime
    CHECK(wmoLiquidType(0, g) == 20);
    g.groupLiquid = 41; // ids past the basic 20 are used as they are
    CHECK(wmoLiquidType(0x4, g) == 41);
    g.groupLiquid = 15; // old files: no type; the first cell with liquid decides
    CHECK(wmoLiquidType(0, g) == 0);
    g.liquid.emplace();
    g.liquid->tiles = {0x0F, 0x41};
    CHECK(wmoLiquidType(0, g) == 14); // kind 1 (ocean)
}

TEST_CASE("wmo: MLIQ of the Stormwind canals and Ironforge lava" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const auto load = [&](const std::string& path, std::uint32_t index) {
        auto root = parseWmoRoot(*fs.read(path));
        REQUIRE(root.has_value());
        auto bytes = fs.read(wmoGroupPath(path, index));
        REQUIRE(bytes.has_value());
        auto group = parseWmoGroup(*bytes);
        REQUIRE_MESSAGE(group.has_value(), (group ? "" : group.error()));
        REQUIRE(group->liquid.has_value());
        return std::pair{root->flags, std::move(*group)};
    };

    const auto [swFlags, canal] = load("World\\wmo\\Azeroth\\Buildings\\Stormwind\\Stormwind.wmo", 281);
    const auto& l = *canal.liquid;
    CHECK(canal.groupLiquid == 5);
    CHECK(wmoLiquidType(swFlags, canal) == 13);
    CHECK(l.xTiles == 52);
    CHECK(l.yTiles == 46);
    CHECK(l.xVerts == 53);
    CHECK(l.corner[0] == doctest::Approx(-287.5f).epsilon(0.001));
    CHECK(l.corner[2] == doctest::Approx(-6.5f).epsilon(0.01));
    CHECK(l.heights.size() == 53u * 47u);
    CHECK(l.tiles.size() == 52u * 46u);
    std::size_t wet = 0;
    float minHeight = 1e9f, maxHeight = -1e9f;
    for (std::uint32_t y = 0; y < l.yTiles; ++y) {
        for (std::uint32_t x = 0; x < l.xTiles; ++x) {
            if (!l.hasTile(x, y)) continue;
            ++wet;
            const float h = l.heights[y * l.xVerts + x]; // a corner of a cell with water
            minHeight = std::min(minHeight, h);
            maxHeight = std::max(maxHeight, h);
        }
    }
    CHECK(wet == 707);
    CHECK(maxHeight - minHeight < 0.5f); // a flat canal surface
    CHECK(minHeight == doctest::Approx(-6.5f).epsilon(0.05));

    const auto [ifFlags, lava] = load("World\\wmo\\KhazModan\\Cities\\Ironforge\\ironforge.wmo", 8);
    CHECK(lava.groupLiquid == 3);
    CHECK(wmoLiquidType(ifFlags, lava) == 19); // WMO Magma
}

TEST_CASE("wmo: BSP floor query matches a brute-force search" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const std::string path = "World\\wmo\\KhazModan\\Cities\\Ironforge\\ironforge.wmo";
    auto root = parseWmoRoot(*fs.read(path));
    REQUIRE(root.has_value());
    CHECK_FALSE(root->portalRefs.empty());

    auto group = parseWmoGroup(*fs.read(wmoGroupPath(path, 40))); // a hall next to the Great Forge
    REQUIRE(group.has_value());
    CHECK(group->interior());
    REQUIRE_FALSE(group->bspNodes.empty());
    CHECK(group->portalStart + group->portalCount <= root->portalRefs.size());

    WmoGroup brute = *group;
    brute.bspNodes.clear(); // floorBelow then tests every triangle
    const auto& b = group->bounds;
    int hits = 0;
    for (int i = 0; i < 400; ++i) { // a deterministic grid over the group's bounds
        const float x = b[0] + (b[3] - b[0]) * static_cast<float>(i % 20) / 19.0f;
        const float y = b[1] + (b[4] - b[1]) * static_cast<float>(i / 20) / 19.0f;
        const std::array<float, 3> p{x, y, b[5]};
        const auto fast = group->floorBelow(p);
        const auto slow = brute.floorBelow(p);
        REQUIRE(fast.has_value() == slow.has_value());
        if (fast) {
            CHECK(*fast == doctest::Approx(*slow));
            ++hits;
        }
    }
    CHECK(hits > 100);
    // The camera point used for the indoor check (docs/formats/wmo.md#indoor-culling).
    const auto floor = group->floorBelow({-191.6f, 4.3f, 11.3f});
    REQUIRE(floor.has_value());
    CHECK(*floor < 11.3f);
}

TEST_CASE("adt: TileCoord::at keeps WoW's tx-from-y transposition") {
    // tile (tx, ty) spans x in [(32-ty-1)*T, (32-ty)*T] and y in [(32-tx-1)*T, (32-tx)*T].
    // Northshire (-8950, -132.5) is tile (32, 48): tx comes from the world's y, ty from its x.
    CHECK(TileCoord::at(-8950.0f, -132.5f) == TileCoord{32, 48});

    // origin() is the tile's HIGH corner (chunk 0), so a point just inside - below and left of it -
    // is inside this tile, and the corner itself belongs to the next tile along each axis.
    for (int ty = 1; ty < kTilesPerRow; ty += 7) {
        for (int tx = 1; tx < kTilesPerRow; tx += 7) {
            const TileCoord c{tx, ty};
            const auto [ox, oy] = c.origin();
            CHECK(TileCoord::at(ox - 1.0f, oy - 1.0f) == c);
            // The tile's own low corner is one tile-size down and left.
            CHECK(TileCoord::at(ox - kTileSize + 1.0f, oy - kTileSize + 1.0f) == c);
        }
    }
    // Points strictly inside the tile. Deliberately NOT testing points exactly on a tile
    // boundary: those land on a float rounding knife-edge (1600/3 is not exact in binary), so the
    // same expression gives different tiles in float and double. Nothing in the client queries a
    // position that precisely on an edge.
    const TileCoord c{1, 1};
    const auto [ox, oy] = c.origin();
    CHECK(TileCoord::at(ox - kTileSize / 2.0f, oy - kTileSize / 2.0f) == c); // centre
    CHECK(TileCoord::at(ox - 1.0f, oy - kTileSize / 2.0f) == c);             // just below the high corner
    CHECK(TileCoord::at(ox - kTileSize + 1.0f, oy - 1.0f) == c);             // just inside the low corner
    // Past the low x boundary: that moves **ty**, because ty comes from x. This is the whole
    // reason the type exists.
    CHECK(TileCoord::at(ox - kTileSize - 1.0f, oy - kTileSize / 2.0f) == TileCoord{1, 2});
    CHECK(TileCoord::at(ox - kTileSize / 2.0f, oy - kTileSize - 1.0f) == TileCoord{2, 1});
}

TEST_CASE("adt: TileCoord key round trips and ordering is row-major") {
    for (int ty = 0; ty < kTilesPerRow; ++ty) {
        for (int tx = 0; tx < kTilesPerRow; ++tx) {
            const TileCoord c{tx, ty};
            CHECK(TileCoord::fromKey(c.key()) == c);
            CHECK(c.key() == ty * kTilesPerRow + tx);
        }
    }
    CHECK(TileCoord{0, 0}.key() == 0);
    CHECK(TileCoord{1, 0}.key() == 1);
    CHECK(TileCoord{0, 1}.key() == kTilesPerRow);
    CHECK(TileCoord{63, 63}.key() == kTilesPerRow * kTilesPerRow - 1);

    // Row-major ordering: (1,0) < (0,1), and the default spaceship works in a std::map.
    CHECK(TileCoord{1, 0} < TileCoord{0, 1});
    CHECK(TileCoord{0, 1} < TileCoord{1, 1});
    CHECK(TileCoord{1, 1} < TileCoord{2, 1});
    CHECK_FALSE(TileCoord{2, 1} < TileCoord{1, 1});
}

TEST_CASE("adt: TileCoord works as a map key") {
    std::map<TileCoord, int> m;
    m[{32, 48}] = 1;
    m[{48, 32}] = 2;
    CHECK(m.size() == 2);
    CHECK(m[TileCoord{32, 48}] == 1);
    CHECK(m.contains(TileCoord{48, 32}));
    CHECK_FALSE(m.contains(TileCoord{0, 0}));
}

TEST_CASE("adt: TileCoord::distanceTo and chunkAt agree with the tile's span") {
    const TileCoord c{32, 48}; // Northshire
    const auto [ox, oy] = c.origin();
    // Inside: distance 0, and the chunk counts from the high corner.
    CHECK(c.distanceTo(ox - 10.0, oy - 10.0) == 0.0);
    const auto first = TileCoord::chunkAt(ox - 1.0, oy - 1.0);
    CHECK(first.tile == c);
    CHECK(first.chunkX == 0);
    CHECK(first.chunkY == 0);
    CHECK(first.index() == 0);
    // Half a chunk below the high x edge and 3.5 chunks below the high y edge: chunkY 0, chunkX 3.
    const auto inner = TileCoord::chunkAt(ox - kChunkSize / 2, oy - 3.5 * kChunkSize);
    CHECK(inner.chunkY == 0);
    CHECK(inner.chunkX == 3);
    CHECK(inner.index() == 3);
    const auto last = TileCoord::chunkAt(ox - kTileSize + 1.0, oy - kTileSize + 1.0);
    CHECK(last.tile == c);
    CHECK(last.index() == 255);
    // Outside: the distance to the nearest edge. The corner in double: origin() is float, and its
    // rounding (~2e-4 yards here) is exactly what distanceTo avoids.
    const double hx = (32.0 - c.ty) * 1600.0 / 3.0, hy = (32.0 - c.tx) * 1600.0 / 3.0;
    CHECK(c.distanceTo(hx + 100.0, hy - 10.0) == doctest::Approx(100.0));
    CHECK(c.distanceTo(hx + 3.0, hy + 4.0) == doctest::Approx(5.0)); // diagonal from the corner
    CHECK(TileCoord{-1, 5}.inMap() == false);
    CHECK(TileCoord{63, 0}.inMap());
    CHECK_FALSE(TileCoord{64, 0}.inMap());
}
