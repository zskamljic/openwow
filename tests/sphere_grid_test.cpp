#include "ow/world/sphere_grid.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using ow::world::SphereGrid;

namespace {

std::vector<std::uint32_t> at(const SphereGrid& g, double x, double y) {
    std::vector<std::uint32_t> out;
    g.forEachAt({x, y}, [&](std::uint32_t i) { out.push_back(i); });
    std::ranges::sort(out);
    return out;
}

} // namespace

TEST_CASE("SphereGrid finds the spheres whose square reaches a point or a box") {
    SphereGrid g;
    g.insert(0, {10.0, 10.0, 0.0}, 5.0);   // one cell
    g.insert(1, {64.0, 64.0, 0.0}, 4.0);   // across the corner of four cells
    g.insert(2, {-100.0, 50.0, 0.0}, 1.0); // negative cells
    CHECK(at(g, 12.0, 12.0) == std::vector<std::uint32_t>{0});
    CHECK(at(g, 61.0, 61.0) == std::vector<std::uint32_t>{1});
    CHECK(at(g, 66.0, 61.0) == std::vector<std::uint32_t>{1});
    CHECK(at(g, 90.0, 90.0) == std::vector<std::uint32_t>{1}); // the same cell: the caller's own test decides
    g.insert(3, {20.0, 20.0, 0.0}, 1.0);
    CHECK(at(g, 30.0, 30.0) == std::vector<std::uint32_t>{0, 3});
    CHECK(at(g, -100.5, 50.5) == std::vector<std::uint32_t>{2});
    CHECK(at(g, 500.0, 500.0).empty());

    std::vector<std::uint32_t> out{99};
    g.query({-200.0, -200.0}, {200.0, 200.0}, out);
    CHECK(out == std::vector<std::uint32_t>{0, 1, 2, 3}); // each once although 1 is in four cells, ascending
    g.query({65.0, 65.0}, {66.0, 66.0}, out);
    CHECK(out == std::vector<std::uint32_t>{1});
    g.query({200.0, 200.0}, {210.0, 210.0}, out);
    CHECK(out.empty());

    g.clear();
    CHECK(at(g, 12.0, 12.0).empty());
}

TEST_CASE("SphereGrid keeps huge and broken spheres in the list every query returns") {
    SphereGrid g;
    g.insert(0, {0.0, 0.0, 0.0}, 1e6);
    g.insert(1, {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0}, 1.0);
    g.insert(2, {0.0, 0.0, 0.0}, std::numeric_limits<double>::infinity());
    CHECK(at(g, 5000.0, -5000.0) == std::vector<std::uint32_t>{0, 1, 2});
    std::vector<std::uint32_t> out;
    g.query({1.0, 1.0}, {2.0, 2.0}, out);
    CHECK(out == std::vector<std::uint32_t>{0, 1, 2});
    // A query box wider than kMaxSpan cells still finds everything.
    g.insert(3, {10.0, 10.0, 0.0}, 1.0);
    g.query({-1e9, -1e9}, {1e9, 1e9}, out);
    CHECK(out == std::vector<std::uint32_t>{0, 1, 2, 3});
}
