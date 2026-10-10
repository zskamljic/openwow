#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace ow::formats;

TEST_CASE("adt: tile lookup and paths") {
    CHECK(tileAt(-8950.0f, -132.5f) == std::pair{32, 48}); // Northshire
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
