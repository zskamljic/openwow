#include "test_env.hpp"

#include "ow/core/random.hpp"
#include "ow/db/database.hpp"
#include "ow/formats/adt.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/detail.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <map>

using namespace ow;

TEST_CASE("random: deterministic, signed floats in [-1, 1]") {
    const auto& table = core::fallbackRandomTable();
    core::LaggedRandom a(table, 1234), b(table, 0);
    b.reseed(1234);
    for (int i = 0; i < 1000; ++i) {
        CHECK(a.next() == b.next());
        const float f = a.nextSigned();
        b.nextSigned();
        CHECK(f >= -1.0f);
        CHECK(f <= 1.0f);
    }
    // Every mantissa maps to a value; both signs occur.
    core::LaggedRandom c(table, 7);
    int negative = 0;
    for (int i = 0; i < 1000; ++i) {
        negative += static_cast<int>(c.nextSigned() < 0.0f);
    }
    CHECK(negative > 300);
    CHECK(negative < 700);
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization) doctest registers each TEST_CASE as a static object
TEST_CASE("detail: generator on Elwynn (32_48)" * doctest::skip(!ow::test::clientDir())) {
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto table = core::loadRandomTable(ow::test::requireValue(ow::test::clientDir()) / "Wow.exe");
    REQUIRE(table.has_value());
    const db::Database database(fs);
    auto effects = world::GroundEffects::load(database);
    REQUIRE(effects.has_value());
    CHECK(effects->doodads.at(effects->effects.at(757).doodads[0]).model.ends_with(".m2"));

    auto bytes = fs.read(formats::adtPath("Azeroth", 32, 48));
    REQUIRE(bytes.has_value());
    auto adt = formats::parseAdt(*bytes, false);
    REQUIRE(adt.has_value());

    std::size_t total = 0, shadowed = 0;
    std::map<std::uint32_t, int> byDoodad;
    std::vector<world::DetailPlacement> out, again;
    for (const auto& c : adt->chunks) {
        const auto chunk = world::DetailChunk::from(c, 32, 48);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 42.
        world::generateDetailDoodads(chunk, *effects, 64, *table, out);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 42.
        world::generateDetailDoodads(chunk, *effects, 64, *table, again);
        REQUIRE(out.size() == again.size());
        const auto [minH, maxH] = std::ranges::minmax(chunk.heights);
        for (std::size_t i = 0; i < out.size(); ++i) {
            const auto& p = out[i];
            CHECK(p.position == again[i].position);
            // Inside the chunk (it extends towards -x and -y from its origin) and on the ground.
            CHECK(p.position.x <= 0.0f);
            CHECK(p.position.x >= -formats::kChunkSize);
            CHECK(p.position.y <= 0.0f);
            CHECK(p.position.y >= -formats::kChunkSize);
            CHECK(p.position.z >= minH - 0.01f);
            CHECK(p.position.z <= maxH + 0.01f);
            CHECK(p.normal.z >= 0.4f);
            CHECK(p.scale >= 0.66f);
            CHECK(p.scale <= 1.34f);
            CHECK((p.color[3] == 0 || p.color[3] == 255));
            shadowed += static_cast<std::size_t>(p.color[3] == 0);
            ++byDoodad[p.doodadId];
        }
        total += out.size();
    }
    MESSAGE("32_48: ", total, " detail doodads, ", shadowed, " shadowed, ", byDoodad.size(), " kinds");
    CHECK(total > 10000); // Elwynn is grassy
    CHECK(shadowed > 0);
}
