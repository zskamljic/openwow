#pragma once

// The rendered world: owns the bindless texture table, the per-frame scene uniforms and the
// terrain/WMO renderers, and loads map tiles into them. Descriptor set convention for every
// world pipeline: set 0 = scene uniforms (FrameUniforms), set 1 = bindless textures
// (TextureCache), set 2+ = renderer-specific.

#include "ow/core/random.hpp"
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
class LightSystem;
class SkyRenderer;
class WmoRenderer;
class M2Renderer;
class DetailDoodadRenderer;
class LiquidRenderer;

// Matches the `Scene` uniform block in src/world/shaders/scene.glsl (std140).
struct SceneUniformData {
    glm::mat4 viewProj;
    glm::mat4 invViewProj;    // for the sky pass (camera-relative, so no translation)
    glm::vec4 sunDirection;   // towards the sun
    glm::vec4 directColor;    // LightIntBand 0
    glm::vec4 ambientColor;   // LightIntBand 1
    glm::vec4 fogColor;       // LightIntBand 7
    glm::vec4 fogRange;       // x start, y end (yards)
    glm::vec4 sky[5];         // top, middle, band1, band2, smog (LightIntBand 2..6)
    glm::vec4 sunColor;       // LightIntBand 9
    glm::vec4 sunHaloColor;   // LightIntBand 10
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
    // `randomTable` drives ground clutter placement (core::loadRandomTable, or the fallback).
    World(const gx::Device& device, const vfs::FileSystem& fs, vk::Format colorFormat, vk::Format depthFormat,
          const core::RandomTable& randomTable = core::fallbackRandomTable());
    ~World();

    // Loads terrain and WMOs of the (2r+1)^2 tiles of `mapDirectory` around world (x, y).
    std::expected<std::size_t, std::string> loadAround(std::string_view mapDirectory, double x, double y, int radius);

    void draw(const gx::FrameContext& frame, const Camera& camera);

    // Ground clutter: the groundEffectDensity (0 = off, else 16..256) and groundEffectDist CVars.
    void setGroundEffects(std::uint32_t density, float distance);

    // Time of day in [0, 1): 0 = midnight, 0.5 = noon. Drives the light keyframes and the sun.
    float timeOfDay = 0.5f;

private:
    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache m_textures;
    FrameUniforms m_uniforms;
    std::unique_ptr<LightSystem> m_lights;
    std::uint32_t m_mapId = 0;
    std::unique_ptr<SkyRenderer> m_sky;
    std::unique_ptr<TerrainRenderer> m_terrain;
    std::unique_ptr<WmoRenderer> m_wmos;
    std::unique_ptr<M2Renderer> m_m2s;
    std::unique_ptr<DetailDoodadRenderer> m_details; // null when the ground effect DBCs are missing
    std::unique_ptr<LiquidRenderer> m_liquids;        // null when LiquidType.dbc is missing
    bool m_outdoor = true;                            // last frame's indoor culling state (for logging)
};

} // namespace ow::world
