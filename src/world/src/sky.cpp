#include "ow/world/sky.hpp"

#include "ow/gx/device.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/world/textures.hpp"

#include "shaders/sky_frag.hpp"
#include "shaders/sky_vert.hpp"

namespace ow::world {
namespace {

struct PushConstants {
    glm::vec4 sun;       // xyz towards the sun, w sprite size at 12 units
    glm::vec4 moon;      // the same for the moon
    glm::vec4 moon2;     // the same for the second moon
    glm::ivec4 textures; // sun, moon, moon2
};

} // namespace

SkyRenderer::SkyRenderer(const gx::Device& device, const FrameUniforms& uniforms, TextureCache& textures,
                         vk::Format colorFormat, vk::Format depthFormat)
    : m_uniforms(uniforms), m_textures(textures) {
    gx::Uploader uploader(device); // orig: Sky_Init 0x007F2790 loads all three sprites
    m_sunTexture = textures.acquire("Textures\\sunCenter.blp", uploader, SamplerMode::Clamp);
    m_moonTexture = textures.acquire("Textures\\moon.blp", uploader, SamplerMode::Clamp);
    m_moon2Texture = textures.acquire("Textures\\moon02.blp", uploader, SamplerMode::Clamp);
    uploader.flush();
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout()};
    const vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eFragment, .size = sizeof(PushConstants)};
    m_layout = vk::raii::PipelineLayout(device.device(), {
                                                             .setLayoutCount = setLayouts.size(),
                                                             .pSetLayouts = setLayouts.data(),
                                                             .pushConstantRangeCount = 1,
                                                             .pPushConstantRanges = &push,
                                                         });
    m_pipeline = gx::createMeshPipeline(device.device(), {
                                                             .vertexShader = kSkyVert,
                                                             .fragmentShader = kSkyFrag,
                                                             .bindings = {},
                                                             .attributes = {},
                                                             .layout = *m_layout,
                                                             .colorFormat = colorFormat,
                                                             .depthFormat = depthFormat,
                                                             .blend = gx::BlendKind::Opaque,
                                                             .depthTest = false,
                                                         });
}

void SkyRenderer::draw(const gx::FrameContext& frame, const LightState& light) const {
    frame.cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    frame.cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                                 {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    const PushConstants pc{
        .sun = glm::vec4(light.sunDirection, light.sunSize),
        .moon = glm::vec4(light.moonDirection, light.moonSize),
        .moon2 = glm::vec4(light.moon2Direction, light.moon2Size),
        .textures = glm::ivec4(static_cast<int>(m_sunTexture.slot()), static_cast<int>(m_moonTexture.slot()),
                               static_cast<int>(m_moon2Texture.slot()), 0),
    };
    frame.cmd.pushConstants<PushConstants>(*m_layout, vk::ShaderStageFlagBits::eFragment, 0, pc);
    frame.cmd.draw(3, 1, 0, 0); // fullscreen triangle generated in the vertex shader
}

} // namespace ow::world
