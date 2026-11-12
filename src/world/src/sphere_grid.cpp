#include "ow/world/sphere_grid.hpp"

#include <algorithm>
#include <cmath>

namespace ow::world {

namespace {
// Cells past the map's edge (17066 yards) are all the same to us; the clamp keeps the cast defined.
constexpr double kCellLimit = 1 << 20;
} // namespace

int SphereGrid::cellOf(double v) {
    const double c = std::floor(v / kCellSize);
    if (!(c > -kCellLimit)) { // also NaN
        return -static_cast<int>(kCellLimit);
    }
    return static_cast<int>(std::min(c, kCellLimit));
}

void SphereGrid::clear() {
    m_cells.clear();
    m_big.clear();
}

void SphereGrid::insert(std::uint32_t item, const glm::dvec3& centre, double radius) {
    const bool finite = std::isfinite(centre.x) && std::isfinite(centre.y) && std::isfinite(radius);
    const int x0 = cellOf(centre.x - radius);
    const int x1 = cellOf(centre.x + radius);
    const int y0 = cellOf(centre.y - radius);
    const int y1 = cellOf(centre.y + radius);
    if (!finite || x1 - x0 >= kMaxSpan || y1 - y0 >= kMaxSpan) {
        m_big.push_back(item);
        return;
    }
    for (int x = x0; x <= x1; ++x) {
        for (int y = y0; y <= y1; ++y) {
            m_cells[key(x, y)].push_back(item);
        }
    }
}

void SphereGrid::query(const glm::dvec2& lo, const glm::dvec2& hi, std::vector<std::uint32_t>& out) const {
    out.assign(m_big.begin(), m_big.end());
    const int x0 = cellOf(lo.x);
    const int x1 = cellOf(hi.x);
    const int y0 = cellOf(lo.y);
    const int y1 = cellOf(hi.y);
    if (x1 - x0 >= kMaxSpan || y1 - y0 >= kMaxSpan) {
        // A box this wide (none of ours is): every cell, rather than walking millions of empty ones.
        for (const auto& [k, items] : m_cells) {
            out.insert(out.end(), items.begin(), items.end());
        }
    } else {
        for (int x = x0; x <= x1; ++x) {
            for (int y = y0; y <= y1; ++y) {
                if (const auto it = m_cells.find(key(x, y)); it != m_cells.end()) {
                    out.insert(out.end(), it->second.begin(), it->second.end());
                }
            }
        }
    }
    std::ranges::sort(out);
    const auto [first, last] = std::ranges::unique(out);
    out.erase(first, last);
}

} // namespace ow::world
