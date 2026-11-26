#pragma once

// Sky: a fullscreen pass drawn first, shading each pixel's view direction with the zone
// light's five sky colours, plus the sun and moon sprites (Textures\sunCenter.blp, moon.blp,
// moon02.blp) where the original places them (skyBodies()). TODO: LightSkybox M2 skyboxes,
// clouds, stars.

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
    TextureRef m_sunTexture, m_moonTexture, m_moon2Texture;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
};

} // namespace ow::world
