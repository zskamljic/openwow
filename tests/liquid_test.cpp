#include "test_env.hpp"

#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/liquid.hpp"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <numbers>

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
    const glm::vec4 close(0.2f, 0.4f, 0.6f, 0.5f);
    const glm::vec4 far(0.0f, 0.2f, 0.4f, 1.0f);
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
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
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
    // Magma reads floats 0/1 as scroll speeds and animates with a fixed 1250 ms (0x8A6090); its int 1 is 0.
    CHECK(types->find(3).scroll.x == doctest::Approx(0.025f));
    CHECK(types->find(3).scroll.y == 0.0f);
    CHECK(types->find(3).periodMs == 1250u);
    CHECK(types->find(19).scroll.y == doctest::Approx(0.1f));            // WMO Magma
    CHECK((types->find(14).flags & LiquidTypes::kFlagExteriorLit) != 0); // WMO Ocean
    CHECK((types->find(13).flags & LiquidTypes::kFlagExteriorLit) == 0);
}

TEST_CASE("liquid: AreaTable LiquidTypeID overrides use (type - 1) & 3 and the parent (0x9905C0)") {
    LiquidTypes types;
    types.types[21].flags = 0x8;
    types.types[22].flags = 0x4;
    types.types[41].flags = 0x4;
    types.areas[10] = {.parent = 0, .liquidIds = {21, 0, 0, 41}};
    types.areas[100] = {.parent = 10, .liquidIds = {0, 22, 0, 0}};
    types.areas[200] = {.parent = 0, .liquidIds = {0, 999, 0, 0}};

    CHECK(types.areaLiquidType(100, 2) == 22);             // (2 - 1) & 3 == 1: the area's own field
    CHECK(types.areaLiquidType(100, 1) == 21);             // field 0 is zero: take the parent's field
    CHECK(types.areaLiquidType(100, 4) == 41);             // field 3 is zero too
    CHECK_FALSE(types.areaLiquidType(100, 3).has_value()); // the parent's field 2 is zero as well
    CHECK_FALSE(types.areaLiquidType(100, 0).has_value());
    CHECK_FALSE(types.areaLiquidType(100, 21).has_value()); // only basic ids 1..20 go through AreaTable
    CHECK_FALSE(types.areaLiquidType(0, 2).has_value());
    CHECK_FALSE(types.areaLiquidType(999, 2).has_value());
    // A nonzero id without a LiquidType row yields no row, as in the client's lookup after the override.
    CHECK_FALSE(types.areaLiquidType(200, 2).has_value());
}

TEST_CASE("liquid: AreaTable overrides from the real client's DBC (0x9905C0)" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto types = LiquidTypes::load(db);
    REQUIRE_MESSAGE(types.has_value(), (types ? "" : types.error()));
    CHECK(types->areaLiquidType(3456, 4) == 21u);         // Naxxramas - Slime
    CHECK(types->areaLiquidType(3606, 1) == 61u);         // Hyjal Past - Water
    CHECK(types->areaLiquidType(3607, 1) == 41u);         // Coilfang Raid - Water (Serpentshrine)
    CHECK(types->areaLiquidType(4197, 1) == 81u);         // Lake Wintergrasp - Water
    CHECK(types->areaLiquidType(3707, 1) == 61u);         // Alliance Base: no override, parent Hyjal Summit's
    CHECK_FALSE(types->areaLiquidType(1, 3).has_value()); // Dun Morogh has no magma override
}

TEST_CASE("liquid: magma scrolls once per round(1000 / speed) ms (0x8A34B0)") {
    CHECK(liquidScroll(0.0f, 12345) == 0.0f);
    CHECK(liquidScroll(0.025f, 0) == 0.0f);
    CHECK(liquidScroll(0.025f, 10000) == doctest::Approx(0.25f)); // a 40 s period
    CHECK(liquidScroll(0.025f, 40000) == 0.0f);
    CHECK(liquidScroll(0.1f, 12500) == doctest::Approx(0.25f)); // a 10 s period
}

TEST_CASE("liquid: interior WMO liquid takes type 17 and its material colour (0x793D20)") {
    LiquidTypes types;
    types.types[13].kind = LiquidTypes::Kind::Water;
    constexpr std::uint32_t kColor = 0x80402010;
    // Exterior (0x8) or 0x40 groups keep the type and draw white.
    const auto exterior = wmoLiquidLook(types, 13, 0x8, kColor);
    CHECK(exterior.type == 13u);
    CHECK_FALSE(exterior.interior);
    CHECK(exterior.color == 0xFFFFFFFFu);
    CHECK_FALSE(wmoLiquidLook(types, 13, 0x40, kColor).interior);
    const auto water = wmoLiquidLook(types, 13, 0x2000, kColor);
    CHECK(water.type == 17u);
    CHECK(water.interior);
    CHECK(water.color == kColor);
    CHECK(wmoLiquidLook(types, 1, 0, kColor).type == 17u);
}

TEST_CASE("liquid: interior WMO magma keeps its type; LiquidType flag 0x200 stays exterior-lit (0x793D20)") {
    LiquidTypes types;
    types.types[14].kind = LiquidTypes::Kind::Ocean;
    types.types[14].flags = LiquidTypes::kFlagExteriorLit;
    types.types[19].kind = LiquidTypes::Kind::Magma;
    constexpr std::uint32_t kColor = 0x80402010;
    // Magma keeps its type but still takes the interior colour; flag 0x200 stays exterior-lit.
    const auto magma = wmoLiquidLook(types, 19, 0, kColor);
    CHECK(magma.type == 19u);
    CHECK(magma.color == kColor);
    CHECK_FALSE(wmoLiquidLook(types, 14, 0, kColor).interior);
}

TEST_CASE("liquid: water texture coordinates repeat per yard, then rotate and scale") {
    LiquidTypes::Type const plain; // no rotation, scale 1
    const auto uv = detail::waterUv({2.0f, 3.0f}, plain, 0.25f);
    CHECK(uv.x == doctest::Approx(0.5f));
    CHECK(uv.y == doctest::Approx(0.75f));

    // A textureScale of 0 is a not-yet-set field: treated as 1.
    LiquidTypes::Type unsetScale;
    unsetScale.textureScale = 0.0f;
    CHECK(detail::waterUv({2.0f, 3.0f}, unsetScale, 0.25f) == glm::vec2(0.5f, 0.75f));
    LiquidTypes::Type doubled;
    doubled.textureScale = 2.0f;
    CHECK(detail::waterUv({2.0f, 3.0f}, doubled, 0.25f) == glm::vec2(0.25f, 0.375f));

    // A 90-degree rotation turns the un-scaled coordinates a quarter turn.
    LiquidTypes::Type quarter;
    quarter.textureRotation = 90.0f;
    const auto turned = detail::waterUv({1.0f, 0.0f}, quarter, 1.0f);
    CHECK(turned.x == doctest::Approx(0.0f));
    CHECK(turned.y == doctest::Approx(1.0f));
    LiquidTypes::Type square; // (sqrt(2)/2, sqrt(2)/2) at 45 degrees, normalized scale 1
    square.textureRotation = 45.0f;
    const auto slanted = detail::waterUv({1.0f, 0.0f}, square, 1.0f);
    CHECK(slanted.x == doctest::Approx(std::numbers::sqrt2_v<float> / 2).epsilon(1e-3));
    CHECK(slanted.y == doctest::Approx(std::numbers::sqrt2_v<float> / 2).epsilon(1e-3));
}
