#include "ow/world/liquid_grid.hpp"
#include "ow/world/liquid.hpp"
#include "ow/world/scene_collision.hpp"

#include "ow/core/log.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace ow::world {

namespace {

// One cell of a liquid grid: bilinear between the four vertices around the point. The renderer
// interpolates the same grid (LiquidRenderer::addTile / addWmoLiquid), so the two cannot disagree.
float interpolate(const std::vector<float>& heights, int columns, int row, int column, float fr, float fc) {
    const auto at = [&](int r, int c) -> float {
        const auto i = (static_cast<std::size_t>(r) * static_cast<std::size_t>(columns)) + static_cast<std::size_t>(c);
        return i < heights.size() ? heights[i] : 0.0f;
    };
    const float top = at(row, column) * (1.0f - fc) + at(row, column + 1) * fc;
    const float bottom = at(row + 1, column) * (1.0f - fc) + at(row + 1, column + 1) * fc;
    return top * (1.0f - fr) + bottom * fr;
}

} // namespace

void LiquidGrid::addTile(int tx, int ty, const formats::AdtFile& adt, const LiquidTypes* types) {
    std::vector<TileLiquid> liquids;
    liquids.reserve(adt.liquids.size());
    for (const auto& l : adt.liquids) {
        if (l.chunk >= adt.chunks.size() || l.type == 0) {
            continue; // 0 = a type the client could not resolve
        }
        const auto& chunk = adt.chunks[l.chunk];
        TileLiquid copy;
        copy.chunkOrigin = {static_cast<double>(chunk.position[0]), static_cast<double>(chunk.position[1])};
        copy.type = l.type;
        copy.waterWalkable = types != nullptr && (types->find(l.type).flags & LiquidTypes::kFlagWaterWalkable) != 0;
        copy.vertexFormat = l.vertexFormat;
        copy.minHeight = l.minHeight;
        copy.x = l.x;
        copy.y = l.y;
        copy.width = l.width;
        copy.height = l.height;
        copy.cells = l.cells;
        copy.heights = l.heights; // format 2 has no heights: the surface is flat at minHeight
        liquids.push_back(std::move(copy));
    }
    // One line per MH2O instance, with the chunk it is in: docs/TESTING.md finds the water to walk into
    // from these (the chunk nearest the character is where to face).
    for (const auto& l : liquids) {
        const auto [low, high] = l.heights.empty()
                                     ? std::pair{l.minHeight, l.minHeight}
                                     : std::pair{std::ranges::min(l.heights), std::ranges::max(l.heights)};
        log::debug("liquid: tile {},{} instance type {} at chunk ({:.0f}, {:.0f}), heights {:.1f}..{:.1f}", tx, ty,
                   l.type, l.chunkOrigin.x, l.chunkOrigin.y, low, high);
    }
    if (liquids.empty()) {
        m_tiles.erase(tileKey(tx, ty));
    } else {
        m_tiles[tileKey(tx, ty)] = std::move(liquids);
    }
}

void LiquidGrid::removeTile(int tx, int ty) { m_tiles.erase(tileKey(tx, ty)); }

void LiquidGrid::addWmoLiquid(const formats::WmoLiquid& liquid, std::uint32_t type, const glm::dvec3& position,
                              const glm::mat3& rotation, std::uint32_t owner, const LiquidTypes* types) {
    if (liquid.tiles.empty() || type == 0) {
        return;
    }
    WmoGrid grid;
    grid.xVerts = liquid.xVerts;
    grid.yVerts = liquid.yVerts;
    grid.xTiles = liquid.xTiles;
    grid.yTiles = liquid.yTiles;
    grid.corner = liquid.corner;
    grid.type = type;
    grid.waterWalkable = types != nullptr && (types->find(type).flags & LiquidTypes::kFlagWaterWalkable) != 0;
    grid.heights = liquid.heights;
    grid.tiles = liquid.tiles;
    grid.position = position;
    grid.rotation = rotation;
    grid.owner = owner;
    m_wmos.push_back(std::move(grid));
}

void LiquidGrid::removeWmo(std::uint32_t owner) {
    std::erase_if(m_wmos, [owner](const WmoGrid& l) { return l.owner == owner; });
}

namespace {

// A WMO group's MLIQ height at xz, in the group's model space (the renderer places its vertices with
// rotation * model + position); nothing off its grid or on a tile without liquid.
template <typename Group> std::optional<float> wmoLiquidHeight(const Group& g, const glm::dvec2& xz) {
    const auto unit = static_cast<double>(formats::kUnitSize);
    const glm::dvec3 local = Placement{.position = g.position, .rotation = g.rotation}.toModel({xz.x, xz.y, 0.0});
    const double gx = (local.x - g.corner[0]) / unit;
    const double gy = (local.y - g.corner[1]) / unit;
    const int column = static_cast<int>(std::floor(gx));
    const int row = static_cast<int>(std::floor(gy));
    if (column < 0 || row < 0 || std::cmp_greater_equal(column, g.xTiles) || std::cmp_greater_equal(row, g.yTiles)) {
        return std::nullopt;
    }
    if (!g.hasTile(static_cast<std::uint32_t>(column), static_cast<std::uint32_t>(row))) {
        return std::nullopt;
    }
    return interpolate(g.heights, static_cast<int>(g.xVerts), row, column, static_cast<float>(gy - row),
                       static_cast<float>(gx - column)) +
           static_cast<float>(g.position.z);
}

// An MH2O instance's height at xz. Vertex (r, c) is at (chunk.x - (y + r) * kUnitSize, chunk.y - (x + c) *
// kUnitSize), which is what LiquidRenderer::addTile builds, so the two grids are the same grid.
template <typename Liquid> std::optional<float> tileLiquidHeight(const Liquid& l, const glm::dvec2& xz) {
    const auto unit = static_cast<double>(formats::kUnitSize);
    const double r = (l.chunkOrigin.x - xz.x) / unit - l.y;
    const double c = (l.chunkOrigin.y - xz.y) / unit - l.x;
    if (r < 0.0 || c < 0.0) {
        return std::nullopt;
    }
    const int row = static_cast<int>(std::floor(r));
    const int column = static_cast<int>(std::floor(c));
    if (std::cmp_greater_equal(column, l.width) || std::cmp_greater_equal(row, l.height) || !l.hasCell(column, row)) {
        return std::nullopt;
    }
    if (l.vertexFormat == 2) {
        return l.minHeight;
    }
    return interpolate(l.heights, l.width + 1, row, column, static_cast<float>(r - row),
                       static_cast<float>(c - column));
}

} // namespace

LiquidSurface LiquidGrid::surfaceAt(const glm::dvec2& xz) const {
    LiquidSurface best;
    for (const auto& g : m_wmos) {
        if (const auto height = wmoLiquidHeight(g, xz); height && (!best.has || *height > best.height)) {
            best = {.has = true, .height = *height, .wmo = true, .type = g.type};
        }
    }
    // The MH2O of the tile under the point (a tile's instances never reach past it).
    const auto tile = formats::TileCoord::at(static_cast<float>(xz.x), static_cast<float>(xz.y));
    if (const auto it = m_tiles.find(tileKey(tile.tx, tile.ty)); it != m_tiles.end()) {
        for (const auto& l : it->second) {
            if (const auto height = tileLiquidHeight(l, xz); height && (!best.has || *height > best.height)) {
                best = {.has = true, .height = *height, .wmo = false, .type = l.type};
            }
        }
    }
    return best;
}

void LiquidGrid::triangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                           std::vector<CollisionTriangle>& out, bool waterWalkableOnly) const {
    const glm::dvec3 low = origin + glm::dvec3(lo);
    const glm::dvec3 high = origin + glm::dvec3(hi);
    // Only the tiles under the box: a tile's instances never reach past it (surfaceAt).
    const auto a = formats::TileCoord::at(static_cast<float>(low.x), static_cast<float>(low.y));
    const auto b = formats::TileCoord::at(static_cast<float>(high.x), static_cast<float>(high.y));
    for (int ty = std::min(a.ty, b.ty); ty <= std::max(a.ty, b.ty); ++ty) {
        for (int tx = std::min(a.tx, b.tx); tx <= std::max(a.tx, b.tx); ++tx) {
            const auto it = m_tiles.find(tileKey(tx, ty));
            if (it == m_tiles.end()) {
                continue;
            }
            for (const auto& l : it->second) {
                if (waterWalkableOnly && !l.waterWalkable) {
                    continue;
                }
                appendTriangles(l, origin, low, high, out);
            }
        }
    }
}

void LiquidGrid::appendTriangles(const TileLiquid& l, const glm::dvec3& origin, const glm::dvec3& low,
                                 const glm::dvec3& high, std::vector<CollisionTriangle>& out) {
    const auto unit = static_cast<double>(formats::kUnitSize);
    // Rows run towards -x and columns towards -y from the chunk's high corner (surfaceAt).
    const auto cellOf = [&](double fromCorner, int offset) {
        return static_cast<int>(std::floor(fromCorner / unit)) - offset;
    };
    const int rowFirst = std::max(0, cellOf(l.chunkOrigin.x - high.x, l.y));
    const int rowLast = std::min(l.height - 1, cellOf(l.chunkOrigin.x - low.x, l.y));
    const int colFirst = std::max(0, cellOf(l.chunkOrigin.y - high.y, l.x));
    const int colLast = std::min(l.width - 1, cellOf(l.chunkOrigin.y - low.y, l.x));
    const auto vertex = [&](int r, int c) {
        float z = l.minHeight;
        if (l.vertexFormat != 2) {
            const auto i =
                (static_cast<std::size_t>(r) * (static_cast<std::size_t>(l.width) + 1)) + static_cast<std::size_t>(c);
            z = i < l.heights.size() ? l.heights[i] : l.minHeight;
        }
        const glm::dvec3 p(l.chunkOrigin.x - (l.y + r) * unit, l.chunkOrigin.y - (l.x + c) * unit, z);
        return glm::vec3(p - origin);
    };
    const auto add = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
        if (const auto t = CollisionTriangle::make(a, b, c)) {
            out.push_back(*t);
        }
    };
    for (int r = rowFirst; r <= rowLast; ++r) {
        for (int c = colFirst; c <= colLast; ++c) {
            if (!l.hasCell(c, r)) {
                continue;
            }
            const glm::vec3 a = vertex(r, c);
            const glm::vec3 e = vertex(r + 1, c + 1);
            add(a, e, vertex(r + 1, c));
            add(a, vertex(r, c + 1), e);
        }
    }
}

namespace {

// The MLIQ tiles under the box [low, high]: the box's corners in the group's model space, as 0x007C94B0 turns the
// query box. Columns first..last, then rows; empty when last < first.
template <typename Grid> std::array<int, 4> wmoTileRange(const Grid& g, const glm::dvec3& low, const glm::dvec3& high) {
    const auto unit = static_cast<double>(formats::kUnitSize);
    const Placement at{.position = g.position, .rotation = g.rotation};
    glm::dvec2 modelLow(std::numeric_limits<double>::max());
    glm::dvec2 modelHigh(std::numeric_limits<double>::lowest());
    for (int i = 0; i < 8; ++i) {
        const glm::dvec3 corner((i & 1) != 0 ? high.x : low.x, (i & 2) != 0 ? high.y : low.y,
                                (i & 4) != 0 ? high.z : low.z);
        const glm::dvec2 m(at.toModel(corner));
        modelLow = glm::min(modelLow, m);
        modelHigh = glm::max(modelHigh, m);
    }
    const auto tileOf = [&](double v, float corner) { return static_cast<int>(std::floor((v - corner) / unit)); };
    return {
        std::max(0, tileOf(modelLow.x, g.corner[0])),
        std::min(static_cast<int>(g.xTiles) - 1, tileOf(modelHigh.x, g.corner[0])),
        std::max(0, tileOf(modelLow.y, g.corner[1])),
        std::min(static_cast<int>(g.yTiles) - 1, tileOf(modelHigh.y, g.corner[1])),
    };
}

} // namespace

void LiquidGrid::wmoTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                              std::vector<CollisionTriangle>& out, bool waterWalkableOnly) const {
    const glm::dvec3 low = origin + glm::dvec3(lo);
    const glm::dvec3 high = origin + glm::dvec3(hi);
    for (const auto& g : m_wmos) {
        if (waterWalkableOnly && !g.waterWalkable) {
            continue;
        }
        appendWmoTriangles(g, origin, low, high, out);
    }
}

void LiquidGrid::appendWmoTriangles(const WmoGrid& g, const glm::dvec3& origin, const glm::dvec3& low,
                                    const glm::dvec3& high, std::vector<CollisionTriangle>& out) {
    const auto unit = static_cast<double>(formats::kUnitSize);
    const auto [colFirst, colLast, rowFirst, rowLast] = wmoTileRange(g, low, high);
    const auto vertex = [&](int r, int c) {
        const auto i = (static_cast<std::size_t>(r) * g.xVerts) + static_cast<std::size_t>(c);
        const float z = i < g.heights.size() ? g.heights[i] : 0.0f;
        const glm::vec3 model(g.corner[0] + static_cast<float>(c * unit), g.corner[1] + static_cast<float>(r * unit),
                              z);
        return glm::dvec3(g.rotation * model) + g.position;
    };
    // A triangle is kept unless its three corners are all outside one face of the box (0x007C7790's outcodes).
    const auto outcode = [&](const glm::dvec3& p) {
        return static_cast<unsigned>((p.x < low.x ? 1 : 0) | (p.x > high.x ? 2 : 0) | (p.y < low.y ? 4 : 0) |
                                     (p.y > high.y ? 8 : 0) | (p.z < low.z ? 16 : 0) | (p.z > high.z ? 32 : 0));
    };
    const auto add = [&](const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c) {
        if ((outcode(a) & outcode(b) & outcode(c)) != 0) {
            return;
        }
        if (const auto t =
                CollisionTriangle::make(glm::vec3(a - origin), glm::vec3(b - origin), glm::vec3(c - origin))) {
            out.push_back(*t);
        }
    };
    for (int r = rowFirst; r <= rowLast; ++r) {
        for (int c = colFirst; c <= colLast; ++c) {
            if (!g.hasTile(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r))) {
                continue;
            }
            // Split from vertex (r, c) to (r + 1, c + 1), as 0x007C94B0 indexes them: (0, xVerts + 1, xVerts) and
            // (0, 1, xVerts + 1) from the tile's first vertex.
            const glm::dvec3 a = vertex(r, c);
            const glm::dvec3 e = vertex(r + 1, c + 1);
            add(a, e, vertex(r + 1, c));
            add(a, vertex(r, c + 1), e);
        }
    }
}
} // namespace ow::world
