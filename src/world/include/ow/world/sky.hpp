#pragma once

// Sky: a fullscreen pass drawn first, shading each pixel's view direction with the zone
// light's five sky colours, plus the sun disc and halo. TODO: LightSkybox M2 skyboxes,
// clouds, stars, moon.

#include "ow/gx/renderer.hpp"
#include "ow/world/world.hpp"

namespace ow::world {

class SkyRenderer {
public:
    SkyRenderer(const gx::Device& device, const FrameUniforms& uniforms, vk::Format colorFormat,
                vk::Format depthFormat);
    void draw(const gx::FrameContext& frame) const;

private:
    const FrameUniforms& m_uniforms;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
};

} // namespace ow::world
