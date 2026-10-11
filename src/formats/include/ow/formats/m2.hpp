#pragma once

// M2 models (doodads, creatures, characters) for 3.3.5a (version 264) and their .skin LOD
// files. Only what static rendering needs is parsed so far; animation data comes later.
// docs/formats/m2.md. Model space: x forward, y left, z up (same handedness as the world).

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::formats {

struct M2Vertex {
    std::array<float, 3> position{};
    std::array<std::uint8_t, 4> boneWeights{};
    std::array<std::uint8_t, 4> boneIndices{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv0{}, uv1{};
};

struct M2Texture {
    std::uint32_t type = 0;  // 0 = filename below; others are replaceable (skin, hair, cape, ...)
    std::uint32_t flags = 0; // 0x1 wrap U, 0x2 wrap V
    std::string filename;
};

struct M2Material {
    std::uint16_t flags = 0;     // 0x1 unlit, 0x2 unfogged, 0x4 two-sided, 0x8 billboard, 0x10 no depth write
    std::uint16_t blendMode = 0; // 0 opaque, 1 alpha key, 2 alpha, 3 no-alpha add, 4 add, 5 mod, 6 mod2x
};

struct M2Model {
    std::uint32_t version = 0;
    std::string name;
    std::uint32_t globalFlags = 0;
    std::vector<M2Vertex> vertices;
    std::vector<M2Texture> textures;
    std::vector<M2Material> materials;
    std::vector<std::int16_t> textureLookup;
    std::uint32_t skinCount = 0;
    std::array<float, 6> bounds{}; // min xyz, max xyz
    float boundsRadius = 0;
};

struct M2SkinSection {
    std::uint16_t id = 0;
    std::uint32_t vertexStart = 0, vertexCount = 0;
    std::uint32_t indexStart = 0, indexCount = 0; // into M2Skin::indices; includes the "level" high bits
};

struct M2Batch {
    std::uint8_t flags = 0;
    std::int8_t priorityPlane = 0;
    std::uint16_t shaderId = 0;
    std::uint16_t skinSectionIndex = 0;
    std::uint16_t geosetIndex = 0;
    std::int16_t colorIndex = -1;
    std::uint16_t materialIndex = 0;
    std::uint16_t materialLayer = 0;
    std::uint16_t textureCount = 0;
    std::uint16_t textureComboIndex = 0; // into M2Model::textureLookup
    std::uint16_t textureCoordComboIndex = 0;
    std::uint16_t transparencyComboIndex = 0;
    std::uint16_t textureTransformComboIndex = 0;
};

struct M2Skin {
    std::vector<std::uint16_t> vertices; // skin vertex -> model vertex
    std::vector<std::uint16_t> indices;  // triangles, indexing `vertices`
    std::vector<M2SkinSection> sections;
    std::vector<M2Batch> batches;
};

std::expected<M2Model, std::string> parseM2(std::span<const std::uint8_t> bytes);
std::expected<M2Skin, std::string> parseM2Skin(std::span<const std::uint8_t> bytes);

// "Foo\\Bar.mdx" / ".mdl" / ".m2" -> "Foo\\Bar.m2"
std::string m2Path(std::string_view modelPath);
// "Foo\\Bar.m2", 0 -> "Foo\\Bar00.skin"
std::string m2SkinPath(std::string_view modelPath, std::uint32_t index);

} // namespace ow::formats
