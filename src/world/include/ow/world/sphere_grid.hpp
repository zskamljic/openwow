#pragma once

// A uniform grid over the world's xy plane that finds the placed models whose bounding sphere may
// reach a point or a box, so the floor and collision queries (M2Renderer::floorBelow,
// M2Renderer::collisionTriangles) test those few instead of every doodad loaded. It only narrows the
// candidates: the caller still runs its own exact test on each, so results do not depend on it.
//
// Not client behaviour: an index of our own (how the client picks its candidates is not decompiled
// yet), and it changes no answer.

#include <cstdint>
#include <glm/glm.hpp>

#include <unordered_map>
#include <vector>

namespace ow::world {

class SphereGrid {
public:
    // Side of a cell in yards (a map chunk is 33.33 yards).
    static constexpr double kCellSize = 32.0;
    // A sphere wider than this many cells per axis (or not finite) goes into a list every query
    // returns, rather than into thousands of cells.
    static constexpr int kMaxSpan = 64;

    void clear();
    // Item `item` (the caller's index) covers the xy square around `centre` of half-side `radius`.
    void insert(std::uint32_t item, const glm::dvec3& centre, double radius);
    // The items whose square overlaps the xy rectangle [lo, hi], each once, ascending, into `out`
    // (cleared first). Callers keep `out` to reuse its memory.
    void query(const glm::dvec2& lo, const glm::dvec2& hi, std::vector<std::uint32_t>& out) const;
    // The items whose square holds the xy point `p`, each once, unordered.
    template <class Visit> void forEachAt(const glm::dvec2& p, const Visit& visit) const {
        for (const auto i : m_big) {
            visit(i);
        }
        const auto it = m_cells.find(key(cellOf(p.x), cellOf(p.y)));
        if (it == m_cells.end()) {
            return;
        }
        for (const auto i : it->second) {
            visit(i);
        }
    }

private:
    static int cellOf(double v);
    static std::uint64_t key(int x, int y) {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
    }
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> m_cells;
    std::vector<std::uint32_t> m_big; // spheres too wide for the cells
};

} // namespace ow::world
