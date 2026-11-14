#pragma once

// ADT terrain rendering. Original counterpart: CMapArea / CMapChunk (one draw per MCNK).
//
// Per tile: one vertex buffer (256 chunks x 145 vertices, positions relative to the tile
// origin), one index buffer (holes removed) and a 64x64x256 RGBA8 array with each chunk's
// layer-1..3 alpha in RGB and the MCSH shadow in A (descriptor set 2). Layer textures come
// from the bindless table (set 1); one draw per chunk with its texture slots in push constants.

#include "ow/formats/adt.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/world.hpp"

#include <expected>
#include <memory>
#include <string>
#include <vector>

namespace ow::world {

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays) GPU vertex layout: terrain.vert reads these
// floats and the colour as its stride; pinned by the sizeof static_assert below.
// The vertex layout of terrain.vert.
struct TerrainVertex {
    float pos[3];
    float normal[3];
    float uv[2];
    // MCCV vertex colour, R,G,B,A. The file stores B,G,R,A (D3DDECLTYPE_D3DCOLOR's memory layout,
    // and the order our own ground-clutter tint already reads, src/world/src/detail.cpp); the build
    // swaps it so the shader sees R,G,B,A like the client's terrain vertex program does.
    // Chunks without MCCV leave it at 255 and the shader ignores it (pc.vertexColors).
    std::uint8_t color[4];
};
static_assert(sizeof(TerrainVertex) == 36);
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)

struct TerrainChunkDraw {
    std::uint32_t firstIndex = 0, indexCount = 0;
    glm::ivec4 textures{-1}; // MTEX indices of layers 0..3 until the tile is added, then bindless slots
    glm::vec3 centre{0.0f};  // bounding sphere, tile-relative
    float radius = 0.0f;
    bool vertexColors = false; // the chunk has MCCV
};

// A tile's mesh and alpha layers built on the CPU, so the streaming thread can build it (T-0202).
struct TerrainMesh {
    glm::dvec3 origin{0.0}; // the tile's high corner (chunk 0's position), z = 0; vertices are relative to it
    std::vector<TerrainVertex> vertices;
    std::vector<std::uint32_t> indices; // holes left out
    std::vector<TerrainChunkDraw> chunks;
    std::vector<std::uint8_t> alpha; // 256 layers of 64x64 RGBA: alpha of layers 1..3, A = shadow
};
TerrainMesh buildTerrainMesh(const formats::AdtFile& adt, int tx, int ty);

class TerrainRenderer {
public:
    TerrainRenderer(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms,
                    vk::Format colorFormat, vk::Format depthFormat);
    ~TerrainRenderer();
    TerrainRenderer(const TerrainRenderer&) = delete;
    TerrainRenderer& operator=(const TerrainRenderer&) = delete;
    TerrainRenderer(TerrainRenderer&&) = delete;
    TerrainRenderer& operator=(TerrainRenderer&&) = delete;

    // `prepared`: the mesh the streaming thread built for this tile (taken), or null to build it here.
    std::expected<void, std::string> addTile(const formats::AdtFile& adt, int tx, int ty, gx::Uploader& uploader,
                                             TerrainMesh* prepared = nullptr);
    // Frees the tile's GPU resources: the caller makes sure no frame in flight still uses them.
    void removeTile(int tx, int ty);
    void draw(const gx::FrameContext& frame, const Camera& camera) const;
    [[nodiscard]] std::size_t tileCount() const { return m_tiles.size(); }

    // The client's `specular` CVar: MTEX textures are loaded as their "<name>_s.blp" sibling (same
    // RGB, alpha = the specular mask) and the highlight term is applied. Tiles already built keep
    // their textures, so set this before addTile().
    void setSpecular(bool enabled) { m_specular = enabled; }

private:
    struct Tile;
    void createPipeline(vk::Format colorFormat, vk::Format depthFormat);

    const gx::Device& m_device;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    vk::raii::Sampler m_alphaSampler{nullptr};
    vk::raii::DescriptorSetLayout m_tileLayout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::vector<std::unique_ptr<Tile>> m_tiles;
    bool m_specular = true;
};

} // namespace ow::world
