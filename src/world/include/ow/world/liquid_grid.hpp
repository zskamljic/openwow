#pragma once

// The water (and magma, and slime) surfaces of the loaded tiles, kept so something can ask how deep
// the ground is under a position. `LiquidRenderer` draws them and throws the data away; swimming needs
// it every frame, and the original asks the same question of the same data (LiquidGlobals in the client,
// CMapChunk_CreateLiquids @ 0x007C5690 for the ADT side, CMapObjGroup_InitLiquidPositions @ 0x007C8C60 for
// the WMO side - see docs/re/liquids.md).
//
// The heights come from ADT MH2O instances and WMO MLIQ grids, in both cases bilinearly interpolated
// between the four vertices around the point, which is what the client's height lookup does.

#include "ow/formats/adt.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/world/collision.hpp"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>

#include <unordered_map>
#include <vector>

namespace ow::world {

struct LiquidTypes;

// The answer for one position: is there liquid under it, how high, and what kind.
struct LiquidSurface {
    bool has = false;
    float height = 0.0f;    // world z of the surface
    bool wmo = false;       // it came from a WMO group (interior water), not the terrain
    std::uint32_t type = 0; // LiquidType.dbc's id: 1 water, 2 ocean, 3 magma, 4 slime
};

class LiquidGrid {
public:
    // ADT MH2O: one tile's liquids, positioned by the tile. Only what the query needs is copied - the
    // renderer keeps its own copy of the vertices.
    // `types` supplies LiquidType.dbc so the water-walking query can select flag-4 instances; without it
    // none are marked walkable. The surface and the ordinary collision queries do not need it.
    void addTile(int tx, int ty, const formats::AdtFile& adt, const LiquidTypes* types = nullptr);
    void removeTile(int tx, int ty);
    // A WMO group's MLIQ, placed the way the renderer places it (rotation * model + position), with
    // the same arguments LiquidRenderer::addWmoLiquid takes, so World can hand both the same values.
    void addWmoLiquid(const formats::WmoLiquid& liquid, std::uint32_t type, const glm::dvec3& position,
                      const glm::mat3& rotation, std::uint32_t owner, const LiquidTypes* types = nullptr);
    void removeWmo(std::uint32_t owner);

    // The surface under (x, y), or `has == false`. The higher of the candidates wins, which is what
    // standing in an indoor pool over the terrain's water means.
    [[nodiscard]] LiquidSurface surfaceAt(const glm::dvec2& xz) const;
    // Appends the terrain liquids' surface triangles in the box [lo, hi] around `origin` to `out`,
    // positions relative to `origin`: two per MH2O cell, split from vertex (row, column) to
    // (row + 1, column + 1), as the client's world intersect tests them (0x007A3570, docs/re/camera.md).
    // The WMO liquids are not in it: their intersect path is not read yet.
    // `waterWalkableOnly` applies query flag 0x10000's LiquidType flag-4 filter (T-0464); the ordinary camera,
    // swim and flight queries pass false and take every liquid.
    void triangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                   std::vector<CollisionTriangle>& out, bool waterWalkableOnly = false) const;
    // Appends the WMO groups' liquid triangles that reach into the box, likewise: two per MLIQ tile with liquid,
    // split from vertex (row, column) to (row + 1, column + 1), dropped when all three corners are outside one face
    // of the box. orig: 0x007C94B0, CMapObjGroup_QueryCollision's step for query flags & 0x30000 (0x10000 alone
    // takes only flag-4 liquids; 0x20000 takes every liquid; the texture projector asks for the latter, the ground
    // circle's second pass).
    void wmoTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                      std::vector<CollisionTriangle>& out, bool waterWalkableOnly = false) const;

    [[nodiscard]] std::size_t tileCount() const { return m_tiles.size(); }
    [[nodiscard]] std::size_t wmoCount() const { return m_wmos.size(); }

private:
    // One MH2O instance with the chunk it lives in, which is what turns a world position into grid
    // coordinates (the cells run towards -x and -y from the chunk's high corner).
    struct TileLiquid {
        glm::dvec2 chunkOrigin{};
        std::uint32_t type = 0;
        bool waterWalkable = false; // LiquidType byte +8 & 0x4, for query flag 0x10000
        std::uint16_t vertexFormat = 0;
        float minHeight = 0.0f;
        std::uint8_t x = 0, y = 0, width = 8, height = 8;
        std::uint64_t cells = 0;
        std::vector<float> heights;

        [[nodiscard]] bool hasCell(int column, int row) const { return ((cells >> (row * 8 + column)) & 1) != 0; }
    };
    struct WmoGrid {
        std::uint32_t xVerts = 0, yVerts = 0, xTiles = 0, yTiles = 0;
        std::array<float, 3> corner{};
        std::uint32_t type = 0;
        bool waterWalkable = false; // LiquidType byte +8 & 0x4, for query flag 0x10000
        std::vector<float> heights;
        std::vector<std::uint8_t> tiles;
        glm::dvec3 position{};
        glm::mat3 rotation{1.0f};
        std::uint32_t owner = 0;

        [[nodiscard]] bool hasTile(std::uint32_t x, std::uint32_t y) const {
            return (tiles[y * xTiles + x] & 0x0F) != 0x0F;
        }
    };

    // One instance's part of triangles().
    static void appendTriangles(const TileLiquid& l, const glm::dvec3& origin, const glm::dvec3& low,
                                const glm::dvec3& high, std::vector<CollisionTriangle>& out);
    static void appendWmoTriangles(const WmoGrid& g, const glm::dvec3& origin, const glm::dvec3& low,
                                   const glm::dvec3& high, std::vector<CollisionTriangle>& out);

    std::unordered_map<std::uint32_t, std::vector<TileLiquid>> m_tiles;
    std::vector<WmoGrid> m_wmos;

    [[nodiscard]] static std::uint32_t tileKey(int tx, int ty) {
        return static_cast<std::uint32_t>((static_cast<std::uint16_t>(ty) << 16) | static_cast<std::uint16_t>(tx));
    }
};

} // namespace ow::world
