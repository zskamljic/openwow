#include "ow/world/sky.hpp"

#include "ow/gx/device.hpp"
#include "ow/world/pipelines.hpp"

#include "shaders/sky_frag.hpp"
#include "shaders/sky_vert.hpp"

namespace ow::world {

SkyRenderer::SkyRenderer(const gx::Device& device, const FrameUniforms& uniforms, vk::Format colorFormat,
                         vk::Format depthFormat)
    : m_uniforms(uniforms) {
    const vk::DescriptorSetLayout setLayout = m_uniforms.layout();
    m_layout = vk::raii::PipelineLayout(device.device(), {.setLayoutCount = 1, .pSetLayouts = &setLayout});
    m_pipeline = createMeshPipeline(device.device(), {.vertexShader = kSkyVert,
                                                      .fragmentShader = kSkyFrag,
                                                      .bindings = {},
                                                      .attributes = {},
                                                      .layout = *m_layout,
                                                      .colorFormat = colorFormat,
                                                      .depthFormat = depthFormat,
                                                      .blend = BlendKind::Opaque,
                                                      .depthTest = false});
}

void SkyRenderer::draw(const gx::FrameContext& frame) const {
    frame.cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    frame.cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0, {m_uniforms.set(frame.frameSlot)}, {});
    frame.cmd.draw(3, 1, 0, 0); // fullscreen triangle generated in the vertex shader
}

} // namespace ow::world
