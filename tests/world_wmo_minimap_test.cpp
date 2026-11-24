#include "ow/world/wmo_minimap.hpp"

#include <doctest/doctest.h>

#include <vector>

// T-0528: Northshire Abbey's groups, checked against the original's tile slots (0x00BEBB10, read with OWPEEK in the
// Main Hall): group 0's tile spans (-29.79, -12.14)..(36.21, 53.86) in model space, group 11's (-13.49, -46.67)..
// (20.51, 19.33) - its 34-yard side is a 64-pixel tile.
TEST_CASE("wmo minimap: a group's tile grid (0x007AF8D0)") {
    const std::array<float, 4> everywhere{-1000.0f, -1000.0f, 1000.0f, 1000.0f};
    std::vector<ow::world::WmoMinimapCell> cells;
    ow::world::wmoGroupMinimapCells({-28.8f, -11.1f, 1.5f, 11.9f, 31.0f, 23.9f}, everywhere, cells); // NSabbey g0
    REQUIRE(cells.size() == 1);
    CHECK(cells[0].x0 == doctest::Approx(-29.8f).epsilon(0.001));
    CHECK(cells[0].y0 == doctest::Approx(-12.1f).epsilon(0.001));
    CHECK(cells[0].x1 == doctest::Approx(36.2f).epsilon(0.001)); // 128 pixels * 0.5 + the one-yard edges
    CHECK(cells[0].y1 == doctest::Approx(53.9f).epsilon(0.001));
    cells.clear();
    ow::world::wmoGroupMinimapCells({-12.5f, -45.7f, 1.8f, 6.7f, -10.4f, 24.1f}, everywhere, cells); // g11
    REQUIRE(cells.size() == 1);
    CHECK(cells[0].x1 - cells[0].x0 == doctest::Approx(34.0f)); // 64 pixels: 32 yards and the two edges
    CHECK(cells[0].y1 - cells[0].y0 == doctest::Approx(66.0f));
    // A 300-yard axis: 3 tiles of 256 pixels; only those meeting the box are kept.
    cells.clear();
    ow::world::wmoGroupMinimapCells({0.0f, 0.0f, 0.0f, 300.0f, 10.0f, 5.0f}, everywhere, cells);
    CHECK(cells.size() == 3);
    cells.clear();
    ow::world::wmoGroupMinimapCells({0.0f, 0.0f, 0.0f, 300.0f, 10.0f, 5.0f}, {200.0f, -5.0f, 220.0f, 5.0f}, cells);
    REQUIRE(cells.size() == 1);
    CHECK(cells[0].col == 1);
}

TEST_CASE("wmo minimap: md5translate's name of a WMO") {
    CHECK(ow::world::wmoMinimapName(R"(world\wmo\azeroth\buildings\nsabbey\nsabbey.wmo)") ==
          R"(WMO\azeroth\buildings\nsabbey\nsabbey)");
    CHECK(ow::world::wmoMinimapName("World/wmo/Azeroth/X.wmo") == R"(WMO\Azeroth\X)");
}
