#include "test_env.hpp"

#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/liquid.hpp"

#include <doctest/doctest.h>

using namespace ow::world;

TEST_CASE("liquid: depth tables match the client's (0x79E3C0)") {
    // Table 0: min(1, d / 42) (built as d/9 * 3/14 below 14/3); table 1: min(1, d / 255).
    CHECK(liquidDepthCoord(0, 0) == 0.0f);
    CHECK(liquidDepthCoord(0, 21) == doctest::Approx(0.5f));
    CHECK(liquidDepthCoord(0, 42) == doctest::Approx(1.0f));
    CHECK(liquidDepthCoord(0, 200) == 1.0f);
    CHECK(liquidDepthCoord(1, 86) == doctest::Approx(86.0f / 255.0f)); // Stormwind canal water
    CHECK(liquidDepthCoord(1, 255) == doctest::Approx(1.0f));
}

TEST_CASE("liquid: depth ramp rows (0x8A2BF0)") {
    const glm::vec4 close(0.2f, 0.4f, 0.6f, 0.5f), far(0.0f, 0.2f, 0.4f, 1.0f);
    CHECK(liquidRampRow(close, far, 0, false) == close);
    // Steps of 1/64, so the last row stops one step short of the far colour...
    const auto last = liquidRampRow(close, far, 63, false);
    CHECK(last.a == doctest::Approx(0.5f + 0.5f * 63.0f / 64.0f));
    CHECK(last.b == doctest::Approx(0.6f - 0.2f * 63.0f / 64.0f));
    // ...except on the ocean ramp, whose last row is 10% darker (HSV value * 0.9) and opaque.
    const auto ocean = liquidRampRow(close, far, 63, true);
    CHECK(ocean.b == doctest::Approx(last.b * 0.9f));
    CHECK(ocean.a == 1.0f);
    CHECK(liquidRampRow(close, far, 62, true) == liquidRampRow(close, far, 62, false));
}

TEST_CASE("liquid: LiquidType ramps and depth tables from the real client" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const ow::db::Database db(fs);
    auto types = LiquidTypes::load(db);
    REQUIRE_MESSAGE(types.has_value(), (types ? "" : types.error()));
    const auto& water = types->find(1);
    CHECK(water.ramp == LiquidTypes::Ramp::River);
    CHECK(water.depthTable == 0u);
    CHECK(water.depthScale == 1.0f);
    CHECK(water.periodMs == 1250u);
    CHECK(types->find(2).ramp == LiquidTypes::Ramp::Ocean);
    CHECK(types->find(2).depthTable == 1u);
    CHECK(types->find(13).ramp == LiquidTypes::Ramp::Wmo); // WMO Water
    CHECK(types->find(13).depthTable == 1u);
    CHECK(types->find(14).ramp == LiquidTypes::Ramp::Ocean); // WMO Ocean
    CHECK(types->find(3).ramp == LiquidTypes::Ramp::None);   // Magma
}
