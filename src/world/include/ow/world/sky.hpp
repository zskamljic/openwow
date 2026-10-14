#pragma once

// Sky: a fullscreen pass drawn first, shading each pixel's view direction with the zone
// light's five sky colours, plus the sun and moon sprites (Textures\sunCenter.blp, moon.blp)
// where the original places them (skyBodies()). TODO: LightSkybox M2 skyboxes, clouds, stars,
// the second moon.

#include "ow/gx/renderer.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/world.hpp"

namespace ow::world {

class TextureCache;

class SkyRenderer {
public:
    SkyRenderer(const gx::Device& device, const FrameUniforms& uniforms, TextureCache& textures, vk::Format colorFormat,
                vk::Format depthFormat);
    void draw(const gx::FrameContext& frame, const LightState& light) const;

private:
    const FrameUniforms& m_uniforms;
    const TextureCache& m_textures;
    std::uint32_t m_sunTexture = 0, m_moonTexture = 0;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
};

} // namespace ow::world
