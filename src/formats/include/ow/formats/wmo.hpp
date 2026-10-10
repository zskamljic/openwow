#pragma once

// WMO (world map object: buildings, caves, dungeons) parsing for 3.3.5a (version 17).
// docs/formats/wmo.md. Model space is WoW world orientation: x north, y west, z up.

#include <array>
#include <cstdint>
#include <expected>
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

struct WmoGroup {
    std::uint32_t flags = 0; // 0x8 exterior, 0x2000 interior, 0x4 has MOCV …
    std::array<float, 6> bounds{};
    std::uint16_t transBatchCount = 0, intBatchCount = 0, extBatchCount = 0;
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 3>> normals;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> colors; // MOCV BGRA, empty if absent
    std::vector<std::uint16_t> indices;
    std::vector<WmoBatch> batches;

    bool exterior() const { return (flags & 0x8) != 0; }
    bool interior() const { return (flags & 0x2000) != 0; }
};

std::expected<WmoRoot, std::string> parseWmoRoot(std::span<const std::uint8_t> bytes);
std::expected<WmoGroup, std::string> parseWmoGroup(std::span<const std::uint8_t> bytes);

// "World\wmo\X\Foo.wmo" -> "World\wmo\X\Foo_003.wmo"
std::string wmoGroupPath(std::string_view rootPath, std::uint32_t index);

} // namespace ow::formats
