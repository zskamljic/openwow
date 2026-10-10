#pragma once

// ADT terrain rendering. Original counterpart: CMapArea / CMapChunk (one draw per MCNK).
//
// Per tile: one vertex buffer (256 chunks x 145 vertices, positions relative to the tile
// origin), one index buffer (holes removed), its MTEX textures, and a 64x64x256 RGBA8 array
// holding each chunk's layer-1..3 alpha in RGB and the MCSH shadow in A.
// Drawing: one draw per chunk with the chunk's texture indices in push constants.

#include "ow/formats/adt.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/textures.hpp"

#include <expected>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

struct TerrainLighting {
    glm::vec3 sunDirection = glm::normalize(glm::vec3(-0.3f, 0.4f, 0.85f)); // towards the sun
    glm::vec3 sunColor{0.75f, 0.72f, 0.65f};
    glm::vec3 ambientColor{0.45f, 0.45f, 0.50f};
    glm::vec3 fogColor{0.55f, 0.68f, 0.85f};
    float fogStart = 300.0f;
    float fogEnd = 900.0f;
};

class TerrainRenderer {
public:
    TerrainRenderer(const gx::Device& device, const vfs::FileSystem& fs, vk::Format colorFormat, vk::Format depthFormat);
    ~TerrainRenderer();

    // Loads the (2r+1)^2 tiles of `mapDirectory` around world (x, y) that exist in the WDT.
    std::expected<std::size_t, std::string> loadAround(std::string_view mapDirectory, double x, double y, int radius);

    void draw(const gx::FrameContext& frame, const Camera& camera);

    TerrainLighting lighting;
    std::size_t tileCount() const { return m_tiles.size(); }

private:
    struct Tile;
    struct FrameData;
    std::expected<void, std::string> loadTile(const formats::AdtFile& adt, int tx, int ty, gx::Uploader& uploader);
    void createPipeline(vk::Format colorFormat, vk::Format depthFormat);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache m_textures;
    vk::raii::Sampler m_textureSampler{nullptr};
    vk::raii::Sampler m_alphaSampler{nullptr};
    vk::raii::DescriptorSetLayout m_frameLayout{nullptr};
    vk::raii::DescriptorSetLayout m_tileLayout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::vector<std::unique_ptr<FrameData>> m_frames; // per frame in flight
    std::vector<std::unique_ptr<Tile>> m_tiles;
};

} // namespace ow::world
