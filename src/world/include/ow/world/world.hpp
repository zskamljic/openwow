#pragma once

// The rendered world: owns the bindless texture table, the per-frame scene uniforms and the
// terrain/WMO renderers, and loads map tiles into them. Descriptor set convention for every
// world pipeline: set 0 = scene uniforms (FrameUniforms), set 1 = bindless textures
// (TextureCache), set 2+ = renderer-specific.

#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/textures.hpp"

#include <glm/glm.hpp>

#include <expected>
#include <memory>
#include <string>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

class TerrainRenderer;
class WmoRenderer;
class M2Renderer;

struct SceneLighting {
    glm::vec3 sunDirection = glm::normalize(glm::vec3(-0.3f, 0.4f, 0.85f)); // towards the sun
    glm::vec3 sunColor{0.75f, 0.72f, 0.65f};
    glm::vec3 ambientColor{0.45f, 0.45f, 0.50f};
    glm::vec3 fogColor{0.55f, 0.68f, 0.85f};
    float fogStart = 300.0f;
    float fogEnd = 900.0f;
};

// Matches the `Scene` uniform block in the world shaders (std140).
struct SceneUniformData {
    glm::mat4 viewProj;
    glm::vec4 sunDirection;
    glm::vec4 sunColor;
    glm::vec4 ambientColor;
    glm::vec4 fogColor;
    glm::vec4 fogRange; // x start, y end
};

class FrameUniforms {
public:
    explicit FrameUniforms(const gx::Device& device);
    ~FrameUniforms();
    void update(std::uint32_t frameSlot, const SceneUniformData& data);
    vk::DescriptorSetLayout layout() const { return *m_layout; }
    vk::DescriptorSet set(std::uint32_t frameSlot) const { return *m_frames[frameSlot].set; }

private:
    struct Frame {
        gx::Buffer buffer;
        vk::raii::DescriptorSet set{nullptr};
    };
    const gx::Device& m_device;
    vk::raii::DescriptorSetLayout m_layout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    std::vector<Frame> m_frames;
};

class World {
public:
    World(const gx::Device& device, const vfs::FileSystem& fs, vk::Format colorFormat, vk::Format depthFormat);
    ~World();

    // Loads terrain and WMOs of the (2r+1)^2 tiles of `mapDirectory` around world (x, y).
    std::expected<std::size_t, std::string> loadAround(std::string_view mapDirectory, double x, double y, int radius);

    void draw(const gx::FrameContext& frame, const Camera& camera);

    SceneLighting lighting;

private:
    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache m_textures;
    FrameUniforms m_uniforms;
    std::unique_ptr<TerrainRenderer> m_terrain;
    std::unique_ptr<WmoRenderer> m_wmos;
    std::unique_ptr<M2Renderer> m_m2s;
};

} // namespace ow::world
