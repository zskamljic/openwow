#include "ow/gx/glow.hpp"

#include "shaders/glowBox_frag.hpp"
#include "shaders/glowComposite_frag.hpp"
#include "shaders/glowGauss_frag.hpp"
#include "shaders/post_vert.hpp"

#include <format>
#include <span>

namespace ow::gx {
namespace {

// The original renders the glow at a quarter of the screen size (the 4x4 box pass, docs/re/glow.md).
constexpr std::uint32_t kDownsample = 4;

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

vk::raii::Pipeline createPostPipeline(const vk::raii::Device& dev, vk::PipelineLayout layout, vk::Format format,
                                      std::span<const std::uint32_t> fragment) {
    const vk::raii::ShaderModule vert(dev, {.codeSize = sizeof(kPostVert), .pCode = kPostVert});
    const vk::raii::ShaderModule frag(dev, {.codeSize = fragment.size_bytes(), .pCode = fragment.data()});
    const std::array stages = {
        vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eVertex, .module = *vert, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment, .module = *frag, .pName = "main"},
    };
    const vk::PipelineVertexInputStateCreateInfo vertexInput{};
    const vk::PipelineInputAssemblyStateCreateInfo inputAssembly{.topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill, .cullMode = vk::CullModeFlagBits::eNone, .lineWidth = 1.0f};
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
    const vk::PipelineColorBlendAttachmentState blendAttachment{
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
    const vk::PipelineColorBlendStateCreateInfo blend{.attachmentCount = 1, .pAttachments = &blendAttachment};
    const std::array dynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{.dynamicStateCount = dynamicStates.size(),
                                                     .pDynamicStates = dynamicStates.data()};
    const vk::PipelineRenderingCreateInfo rendering{.colorAttachmentCount = 1, .pColorAttachmentFormats = &format};
    const vk::PipelineDepthStencilStateCreateInfo depth{};
    return vk::raii::Pipeline(dev, nullptr,
                              vk::GraphicsPipelineCreateInfo{
                                  .pNext = &rendering,
                                  .stageCount = stages.size(),
                                  .pStages = stages.data(),
                                  .pVertexInputState = &vertexInput,
                                  .pInputAssemblyState = &inputAssembly,
                                  .pViewportState = &viewport,
                                  .pRasterizationState = &raster,
                                  .pMultisampleState = &multisample,
                                  .pDepthStencilState = &depth,
                                  .pColorBlendState = &blend,
                                  .pDynamicState = &dynamic,
                                  .layout = layout,
                              });
}

// Draws one full-screen triangle into `target` (colour-attachment layout, contents discarded).
template <typename Bind>
void fullScreenPass(const vk::raii::CommandBuffer& cmd, vk::ImageView target, vk::Extent2D extent, const Bind& bind) {
    const vk::RenderingAttachmentInfo color{.imageView = target,
                                            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                            .loadOp = vk::AttachmentLoadOp::eDontCare,
                                            .storeOp = vk::AttachmentStoreOp::eStore};
    cmd.beginRendering(
        {.renderArea = {{0, 0}, extent}, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color});
    cmd.setViewport(0, vk::Viewport{0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0, 1});
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent});
    bind();
    cmd.draw(3, 1, 0, 0);
    cmd.endRendering();
}

// The image was just written as a colour attachment; make it readable by the next pass.
void toShaderRead(const vk::raii::CommandBuffer& cmd, const Image& image) {
    transitionImage(cmd, image.handle(), vk::ImageLayout::eColorAttachmentOptimal,
                    vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eColorAttachmentOutput,
                    Access::eColorAttachmentWrite, Stage::eFragmentShader, Access::eShaderSampledRead);
}

// The image is about to be overwritten as a colour attachment; earlier reads (also from the
// previous frame on the same queue) must finish first.
void toAttachment(const vk::raii::CommandBuffer& cmd, const Image& image) {
    transitionImage(cmd, image.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                    Stage::eFragmentShader | Stage::eColorAttachmentOutput, {}, Stage::eColorAttachmentOutput,
                    Access::eColorAttachmentWrite);
}

} // namespace

std::expected<std::unique_ptr<Glow>, std::string> Glow::create(const Device& device, vk::Format format,
                                                               vk::Extent2D extent) try {
    auto g = std::unique_ptr<Glow>(new Glow());
    g->m_extent = extent;
    g->m_quarter = vk::Extent2D{std::max(1u, extent.width / kDownsample), std::max(1u, extent.height / kDownsample)};
    const auto usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    auto scene =
        Image::create(device, {.format = format, .width = extent.width, .height = extent.height, .usage = usage});
    if (!scene) return std::unexpected("glow: scene image: " + scene.error());
    g->m_scene = std::move(*scene);
    for (Image* quarter : {&g->m_quarterA, &g->m_quarterB}) {
        auto img = Image::create(
            device, {.format = format, .width = g->m_quarter.width, .height = g->m_quarter.height, .usage = usage});
        if (!img) return std::unexpected("glow: quarter image: " + img.error());
        *quarter = std::move(*img);
    }

    const auto& dev = device.device();
    g->m_sampler = vk::raii::Sampler(dev, vk::SamplerCreateInfo{.magFilter = vk::Filter::eLinear,
                                                                .minFilter = vk::Filter::eLinear,
                                                                .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                                                .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                                                .addressModeW = vk::SamplerAddressMode::eClampToEdge});
    const vk::DescriptorSetLayoutBinding binding{.binding = 0,
                                                 .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                                 .descriptorCount = 1,
                                                 .stageFlags = vk::ShaderStageFlagBits::eFragment};
    g->m_setLayout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &binding});
    const vk::DescriptorPoolSize poolSize{vk::DescriptorType::eCombinedImageSampler, kSetCount};
    g->m_pool = vk::raii::DescriptorPool(dev, {.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                               .maxSets = kSetCount,
                                               .poolSizeCount = 1,
                                               .pPoolSizes = &poolSize});
    const std::array layouts{*g->m_setLayout, *g->m_setLayout, *g->m_setLayout};
    auto sets = dev.allocateDescriptorSets(
        {.descriptorPool = *g->m_pool, .descriptorSetCount = kSetCount, .pSetLayouts = layouts.data()});
    const std::array<const Image*, kSetCount> sources{&g->m_scene, &g->m_quarterA, &g->m_quarterB};
    for (std::size_t i = 0; i < kSetCount; ++i) {
        g->m_sets[i] = std::move(sets[i]);
        const vk::DescriptorImageInfo info{.sampler = *g->m_sampler,
                                           .imageView = sources[i]->view(),
                                           .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
        dev.updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = *g->m_sets[i],
                                                        .descriptorCount = 1,
                                                        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                                        .pImageInfo = &info},
                                 nullptr);
    }

    const vk::PushConstantRange gaussPush{.stageFlags = vk::ShaderStageFlagBits::eFragment, .size = 2 * sizeof(float)};
    const vk::PushConstantRange compositePush{.stageFlags = vk::ShaderStageFlagBits::eFragment,
                                              .size = sizeof(GlowParams)};
    const std::array compositeSets{*g->m_setLayout, *g->m_setLayout};
    g->m_boxLayout = vk::raii::PipelineLayout(dev, {.setLayoutCount = 1, .pSetLayouts = &*g->m_setLayout});
    g->m_gaussLayout = vk::raii::PipelineLayout(dev, {.setLayoutCount = 1,
                                                      .pSetLayouts = &*g->m_setLayout,
                                                      .pushConstantRangeCount = 1,
                                                      .pPushConstantRanges = &gaussPush});
    g->m_compositeLayout = vk::raii::PipelineLayout(dev, {.setLayoutCount = compositeSets.size(),
                                                          .pSetLayouts = compositeSets.data(),
                                                          .pushConstantRangeCount = 1,
                                                          .pPushConstantRanges = &compositePush});
    g->m_box = createPostPipeline(dev, *g->m_boxLayout, format, kGlowBoxFrag);
    g->m_gauss = createPostPipeline(dev, *g->m_gaussLayout, format, kGlowGaussFrag);
    g->m_composite = createPostPipeline(dev, *g->m_compositeLayout, format, kGlowCompositeFrag);
    return g;
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("glow: {}", e.what()));
}

void Glow::record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const GlowParams& params) const {
    const auto bindSet = [&](vk::PipelineLayout layout, std::size_t set, std::uint32_t slot = 0) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, slot, *m_sets[set], nullptr);
    };
    const auto gauss = [&](std::size_t source, const Image& dest, float dx, float dy) {
        toAttachment(cmd, dest);
        fullScreenPass(cmd, dest.view(), m_quarter, [&] {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_gauss);
            bindSet(*m_gaussLayout, source);
            const std::array<float, 2> direction{dx, dy};
            cmd.pushConstants<std::array<float, 2>>(*m_gaussLayout, vk::ShaderStageFlagBits::eFragment, 0, direction);
        });
        toShaderRead(cmd, dest);
    };

    toShaderRead(cmd, m_scene);
    toAttachment(cmd, m_quarterA);
    fullScreenPass(cmd, m_quarterA.view(), m_quarter, [&] {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_box);
        bindSet(*m_boxLayout, kSceneSet);
    });
    toShaderRead(cmd, m_quarterA);
    gauss(kQuarterASet, m_quarterB, 1.0f, 0.0f);
    gauss(kQuarterBSet, m_quarterA, 0.0f, 1.0f);
    fullScreenPass(cmd, target, m_extent, [&] {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_composite);
        bindSet(*m_compositeLayout, kSceneSet, 0);
        bindSet(*m_compositeLayout, kQuarterASet, 1);
        cmd.pushConstants<GlowParams>(*m_compositeLayout, vk::ShaderStageFlagBits::eFragment, 0, params);
    });
}

} // namespace ow::gx
