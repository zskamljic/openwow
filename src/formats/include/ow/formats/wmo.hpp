#pragma once

// WMO (world map object: buildings, caves, dungeons) parsing for 3.3.5a (version 17).
// docs/formats/wmo.md. Model space is WoW world orientation: x north, y west, z up.

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ow::formats {

struct WmoMaterial {
    std::uint32_t flags = 0;     // 0x1 unlit, 0x4 two-sided, 0x10 sidn (night glow), 0x40 clamp S, 0x80 clamp T …
    std::uint32_t shader = 0;
    std::uint32_t blendMode = 0; // 0 opaque, 1 alpha key, 2 alpha blend, 3+ additive/mod variants
    std::string texture1, texture2;
    std::uint32_t color1 = 0;    // BGRA emissive/sidn colour
};

struct WmoGroupInfo {
    std::uint32_t flags = 0;
    std::array<float, 6> bounds{};
};

struct WmoDoodadDef {
    std::uint32_t nameOffset = 0; // into the MODN string block (24 bits) + flags
    std::array<float, 3> position{};
    std::array<float, 4> rotation{}; // quaternion x, y, z, w
    float scale = 1.0f;
    std::uint32_t color = 0;
};

struct WmoDoodadSet {
    std::string name;
    std::uint32_t first = 0, count = 0;
};

struct WmoRoot {
    std::uint32_t groupCount = 0;
    std::uint32_t ambientColor = 0; // BGRA
    std::uint16_t flags = 0;
    std::vector<WmoMaterial> materials;
    std::vector<WmoGroupInfo> groups;
    std::vector<WmoDoodadSet> doodadSets;
    std::vector<WmoDoodadDef> doodads;
    std::vector<char> doodadNames; // MODN block
};

struct WmoBatch {
    std::uint32_t startIndex = 0;
    std::uint16_t indexCount = 0;
    std::uint16_t minVertex = 0, maxVertex = 0;
    std::uint8_t flags = 0;
    std::uint8_t material = 0;
};

// MLIQ: a group's liquid, a grid of xVerts × yVerts vertices (xTiles × yTiles cells) starting at
// `corner` in model space, one cell = kUnitSize. docs/formats/wmo.md#mliq
struct WmoLiquid {
    std::uint32_t xVerts = 0, yVerts = 0, xTiles = 0, yTiles = 0;
    std::array<float, 3> corner{};
    std::uint16_t material = 0; // MOMT index
    // 8 bytes per vertex: 4 bytes of per-kind data, then the height. Water keeps a depth/flow byte
    // in data[0]; magma and slime keep s16 u, v texture coordinates.
    std::vector<std::array<std::uint8_t, 4>> data;
    std::vector<float> heights;
    // One byte per cell: low nibble = liquid kind (0xF = no liquid), 0x40 fishable, 0x80 the cell is
    // clipped against portals by the original.
    std::vector<std::uint8_t> tiles;

    bool hasTile(std::uint32_t x, std::uint32_t y) const { return (tiles[y * xTiles + x] & 0x0F) != 0x0F; }
    // Magma/slime texture coordinate of vertex i, in texture repeats (s16 / 256).
    std::array<float, 2> uv(std::size_t i) const;
};

struct WmoGroup {
    std::uint32_t flags = 0; // 0x8 exterior, 0x2000 interior, 0x4 has MOCV, 0x1000 has MLIQ …
    std::array<float, 6> bounds{};
    std::uint16_t transBatchCount = 0, intBatchCount = 0, extBatchCount = 0;
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 3>> normals;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> colors; // MOCV BGRA, empty if absent
    std::vector<std::uint16_t> indices;
    std::vector<WmoBatch> batches;
    std::uint32_t groupLiquid = 0; // MOGP +0x34, see wmoLiquidType()
    std::optional<WmoLiquid> liquid;

    bool exterior() const { return (flags & 0x8) != 0; }
    bool interior() const { return (flags & 0x2000) != 0; }
};

std::expected<WmoRoot, std::string> parseWmoRoot(std::span<const std::uint8_t> bytes);
std::expected<WmoGroup, std::string> parseWmoGroup(std::span<const std::uint8_t> bytes);

// The LiquidType id of a group's liquid, as the client resolves it while reading the group.
// `rootFlags` is MOHD's flags (0x4: groupLiquid already is a LiquidType id).
// orig: CMapObjGroup read @ 0x7D82E0, type mapping @ 0x7D7310 (docs/re/liquids.md#wmo-liquids-mliq)
std::uint32_t wmoLiquidType(std::uint16_t rootFlags, const WmoGroup& group);

// "World\wmo\X\Foo.wmo" -> "World\wmo\X\Foo_003.wmo"
std::string wmoGroupPath(std::string_view rootPath, std::uint32_t index);

} // namespace ow::formats
