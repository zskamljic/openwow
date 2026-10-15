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

class TerrainRenderer {
public:
    TerrainRenderer(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms,
                    vk::Format colorFormat, vk::Format depthFormat);
    ~TerrainRenderer();

    std::expected<void, std::string> addTile(const formats::AdtFile& adt, int tx, int ty, gx::Uploader& uploader);
    // Frees the tile's GPU resources: the caller makes sure no frame in flight still uses them.
    void removeTile(int tx, int ty);
    void draw(const gx::FrameContext& frame, const Camera& camera) const;
    std::size_t tileCount() const { return m_tiles.size(); }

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
