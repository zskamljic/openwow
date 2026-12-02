#pragma once

// WDT (map tile table) and ADT (terrain tile) parsing for 3.3.5a. docs/formats/adt.md.
//
// Coordinates are WoW world coordinates as stored: x = north, y = west, z = up. A map is
// 64x64 tiles of 533.33 yards; tile (tx, ty) from "Map_tx_ty.adt" spans
// x in [(32-ty-1)*T, (32-ty)*T], y in [(32-tx-1)*T, (32-tx)*T].

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ow::formats {

inline constexpr float kTileSize = 1600.0f / 3.0f;     // 533.333 yards
inline constexpr int kTilesPerRow = 64;                // tiles per map row (NOT chunks per tile)
inline constexpr float kChunkSize = kTileSize / 16.0f; // 33.333 yards
inline constexpr float kUnitSize = kChunkSize / 8.0f;  // 4.1667 yards between outer vertices
inline constexpr int kChunkVertices = 9 * 9 + 8 * 8;   // 145: 9 outer rows of 9 + 8 inner rows of 8

// A tile coordinate, with the arithmetic that goes with it.
//
// The point of the type is WoW's transposition, stated once: tile (tx, ty) spans
// x in [(32-ty-1)*T, (32-ty)*T], y in [(32-tx-1)*T, (32-tx)*T]. So `tx` comes from the world's
// **y** and `ty` from its **x**. That was open-coded in tileAt, in the terrain renderer's tile
// origin, and in the `ty * 64 + tx` tile map key - three places where the swap is easy to get
// backwards. (The other 64 in an ADT is 64x64 chunks per tile, an unrelated constant.)
struct TileCoord {
    int tx = 0;
    int ty = 0;

    // The tile containing a world position.
    [[nodiscard]] static constexpr TileCoord at(float worldX, float worldY) noexcept {
        constexpr float kHalf = static_cast<float>(kTilesPerRow) / 2.0f;
        return TileCoord{
            .tx = static_cast<int>(std::floor(kHalf - worldY / kTileSize)),
            .ty = static_cast<int>(std::floor(kHalf - worldX / kTileSize)),
        };
    }

    // World position of the tile's **high** corner (largest x and y), which is chunk 0's position;
    // vertices are stored relative to it. Note the transposition: x comes from ty, y from tx.
    // Returns a pair rather than a glm type because ow_formats does not depend on glm.
    //
    // The tile spans x in [(32-ty-1)*T, (32-ty)*T] and y in [(32-tx-1)*T, (32-tx)*T], so this is the
    // upper bound, not the lower one - `at(origin - epsilon)` is the tile that owns it.
    [[nodiscard]] constexpr std::pair<float, float> origin() const noexcept {
        constexpr float kHalf = static_cast<float>(kTilesPerRow) / 2.0f;
        return {(kHalf - static_cast<float>(ty)) * kTileSize, (kHalf - static_cast<float>(tx)) * kTileSize};
    }

    // Inside the 64x64 map grid.
    [[nodiscard]] constexpr bool inMap() const noexcept {
        return tx >= 0 && ty >= 0 && tx < kTilesPerRow && ty < kTilesPerRow;
    }

    // Distance from a world position to the nearest point of the tile (0 inside it). In double, like
    // the world positions it is used with: float puts points near a tile edge in the wrong tile.
    [[nodiscard]] double distanceTo(double worldX, double worldY) const noexcept {
        constexpr double kHalf = kTilesPerRow / 2.0;
        constexpr double kSize = 1600.0 / 3.0;
        const double maxX = (kHalf - ty) * kSize;
        const double maxY = (kHalf - tx) * kSize; // the high corner, as origin()
        const double dx = std::max({maxX - kSize - worldX, 0.0, worldX - maxX});
        const double dy = std::max({maxY - kSize - worldY, 0.0, worldY - maxY});
        return std::hypot(dx, dy);
    }

    // The tile and the chunk inside it at a world position: chunkY counts from the high x edge and
    // chunkX from the high y edge (an ADT's MCNK indexY / indexX, 0..15). Double, see distanceTo.
    struct Chunk;
    [[nodiscard]] static Chunk chunkAt(double worldX, double worldY) noexcept;

    // Single-integer key, for the tile maps. Only meaningful for in-range coordinates.
    [[nodiscard]] constexpr int key() const noexcept { return ty * kTilesPerRow + tx; }
    [[nodiscard]] static constexpr TileCoord fromKey(int key) noexcept {
        return {.tx = key % kTilesPerRow, .ty = key / kTilesPerRow};
    }

    [[nodiscard]] constexpr bool operator==(const TileCoord&) const noexcept = default;
    // Row-major, so a std::map of tiles iterates in a predictable order.
    [[nodiscard]] constexpr std::strong_ordering operator<=>(const TileCoord& o) const noexcept {
        if (const auto c = ty <=> o.ty; c != nullptr) {
            return c;
        }
        return tx <=> o.tx;
    }
};

struct TileCoord::Chunk {
    TileCoord tile;
    int chunkX = 0, chunkY = 0;
    // Index into a tile's 256 chunks stored row-major by (chunkY, chunkX).
    [[nodiscard]] constexpr std::size_t index() const noexcept {
        return (static_cast<std::size_t>(chunkY) * 16) + static_cast<std::size_t>(chunkX);
    }
};

inline TileCoord::Chunk TileCoord::chunkAt(double worldX, double worldY) noexcept {
    constexpr double kHalf = kTilesPerRow / 2.0;
    constexpr double kSize = 1600.0 / 3.0;
    const double fx = kHalf - worldX / kSize;
    const double fy = kHalf - worldY / kSize; // tile units; ty from x, tx from y
    Chunk c;
    c.tile = {.tx = static_cast<int>(std::floor(fy)), .ty = static_cast<int>(std::floor(fx))};
    c.chunkY = std::clamp(static_cast<int>((fx - c.tile.ty) * 16.0), 0, 15);
    c.chunkX = std::clamp(static_cast<int>((fy - c.tile.tx) * 16.0), 0, 15);
    return c;
}

struct WdtFile {
    std::uint32_t flags = 0;                      // MPHD flags
    std::array<std::uint32_t, 64UZ * 64> tiles{}; // MAIN flags, indexed [ty * 64 + tx]; bit 0 = ADT exists
    std::string globalWmo;                        // MWMO: set for WMO-only maps (instances)

    [[nodiscard]] bool hasTile(int tx, int ty) const {
        return (tiles[static_cast<std::size_t>(ty) * 64 + tx] & 1) != 0;
    }
    // MPHD flag 0x4: alpha maps are 8-bit (4096 bytes per layer) instead of 4-bit.
    [[nodiscard]] bool bigAlpha() const { return (flags & 0x4) != 0; }
};

struct AdtLayer {
    std::uint32_t textureId = 0; // index into AdtFile::textures
    std::uint32_t flags = 0;     // 0x100 uses alpha map, 0x200 compressed alpha, 0x40 animated …
    std::uint32_t alphaOffset = 0;
    std::uint32_t effectId = 0;
};

// Height of the MCNK surface given its corner `position` (highest x and y), `heights` (145,
// relative to position[2]) and 4x4 `holes`: see AdtChunk::heightAt.
std::optional<float> terrainHeight(const std::array<float, 3>& position,
                                   const std::array<float, kChunkVertices>& heights, std::uint16_t holes, float x,
                                   float y);

// MCNR vertex normal at world (x, y), interpolated with the same barycentric weights as terrainHeight
// (the client's ground normal, orig: CMovement's surface normal through FUN_00987490). The stored bytes are
// signed /127; nullopt in a hole or outside the chunk.
std::optional<std::array<float, 3>> terrainNormal(const std::array<float, 3>& position,
                                                  const std::array<std::array<std::int8_t, 3>, kChunkVertices>& normals,
                                                  std::uint16_t holes, float x, float y);

struct AdtChunk {
    std::uint32_t flags = 0; // 0x1 has MCSH, 0x8000 "do not fix alpha map" …
    std::uint32_t indexX = 0, indexY = 0;
    std::uint32_t areaId = 0;
    std::uint16_t holes = 0; // 4x4 low-resolution hole mask
    // Per 8x8 cell (row y, column x): bits 2x..2x+1 of lowQualityLayer[y] are the dominant layer,
    // which picks the ground effect (detail doodads); bit x of noEffect[y] suppresses them.
    std::array<std::uint16_t, 8> lowQualityLayer{};
    std::array<std::uint8_t, 8> noEffect{};
    std::array<float, 3> position{};             // corner with the highest x and y; z is the height base
    std::array<float, kChunkVertices> heights{}; // relative to position[2]
    // World-space (x, y, z); 127 = 1.0. Verified against height-derived normals on 32_48
    // (wowdev.wiki documents x, z, y; the 12340 data disagrees).
    std::array<std::array<std::int8_t, 3>, kChunkVertices> normals{};
    std::vector<AdtLayer> layers; // up to 4
    // One 64x64 alpha map per layer (layer 0 is implicitly opaque and gets all 255s).
    std::vector<std::array<std::uint8_t, 64UZ * 64>> alpha;
    std::optional<std::array<std::uint8_t, 64UZ * 64>> shadow; // 0 or 255 per texel
    // MCCV: per-vertex BGRA, 0x7F = 1.0 (absent when the chunk has no MCCV).
    std::optional<std::array<std::array<std::uint8_t, 4>, kChunkVertices>> vertexColors;

    // World position of vertex `i` (0..144) in the 9/8 alternating layout.
    [[nodiscard]] std::array<float, 3> vertexPosition(int i) const;
    // Terrain height at world (x, y) on this chunk's triangles (4 per cell, around the inner
    // vertex), or nullopt outside the chunk or in a hole.
    [[nodiscard]] std::optional<float> heightAt(float x, float y) const {
        return terrainHeight(position, heights, holes, x, y);
    }
};

// MODF entry: a WMO placed in the tile. Position/rotation are in "placement" space
// (x, y = up, z); use wmoPlacementToWorld() / placementRotation in the world module.
struct AdtWmoPlacement {
    std::string model;          // MWMO path via MWID
    std::uint32_t uniqueId = 0; // the same WMO crossing tile borders appears in each tile
    std::array<float, 3> position{};
    std::array<float, 3> rotation{}; // degrees
    std::array<float, 6> bounds{};
    std::uint16_t flags = 0;
    std::uint16_t doodadSet = 0;
    std::uint16_t nameSet = 0;
};

// MDDF entry: an M2 doodad placed in the tile (same placement space as MODF).
struct AdtDoodadPlacement {
    std::string model; // MMDX path via MMID (may end in .mdx; see m2Path())
    std::uint32_t uniqueId = 0;
    std::array<float, 3> position{};
    std::array<float, 3> rotation{}; // degrees
    float scale = 1.0f;              // stored as u16 / 1024
    std::uint16_t flags = 0;
};

// One MH2O liquid instance (a rectangle of cells within a chunk). orig: read in CMapChunk's
// liquid setup @ 0x7C5690 (docs/re/liquids.md).
struct AdtLiquid {
    std::uint32_t chunk = 0;        // index into AdtFile::chunks
    std::uint16_t type = 0;         // LiquidType.dbc id
    std::uint16_t vertexFormat = 0; // 0 height+depth, 1 height+uv, 2 depth only
    float minHeight = 0.0f, maxHeight = 0.0f;
    std::uint8_t x = 0, y = 0, width = 8, height = 8; // cells, within the chunk's 8x8
    std::uint64_t cells = ~0ull; // bit (row * 8 + column) set = cell has liquid (chunk cell coordinates)
    // (width + 1) * (height + 1) vertices, row-major from (x, y). Empty heights = flat at minHeight;
    // empty depths = 0 (format 1). Format 2 without data gets depth 255 like the client.
    std::vector<float> heights;
    std::vector<std::uint8_t> depths;
    std::vector<std::array<std::uint16_t, 2>> uvs;

    [[nodiscard]] bool hasCell(int column, int row) const { return ((cells >> (row * 8 + column)) & 1) != 0; }
};

struct AdtFile {
    std::vector<std::string> textures;       // MTEX
    std::vector<AdtWmoPlacement> wmos;       // MODF
    std::vector<AdtDoodadPlacement> doodads; // MDDF
    std::vector<AdtChunk> chunks;            // 256, ordered by MCIN (row-major by indexY, indexX)
    std::vector<AdtLiquid> liquids;          // MH2O, then MCLQ (the pre-WotLK layers old instance maps still use)
    // MFBO, the flight bounds: 3x3 heights of the ceiling (`max`) and the floor (`min`) a flier collides with, in
    // whole yards, corner i = row * 3 + col at (high x - row * kTileSize / 2, high y - col * kTileSize / 2). Only
    // where MHDR's flags have 0x1, found through MHDR's offset as the client finds it (orig: 0x007D6EF0).
    struct FlightBounds {
        std::array<std::int16_t, 9> max{};
        std::array<std::int16_t, 9> min{};
    };
    std::optional<FlightBounds> flightBounds;
};

std::expected<WdtFile, std::string> parseWdt(std::span<const std::uint8_t> bytes);
// `mapId` (Map.dbc) only matters for MCLQ: Outland's (530) magma layers are Green Lava (15).
std::expected<AdtFile, std::string> parseAdt(std::span<const std::uint8_t> bytes, bool bigAlpha,
                                             std::uint32_t mapId = 0);

// MPQ path of a map's WDT / ADT tile.
std::string wdtPath(std::string_view dir);
std::string adtPath(std::string_view dir, int tx, int ty);

// Tile containing world position (x, y).

} // namespace ow::formats
