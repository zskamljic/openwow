#include "ow/gx/pipelines.hpp"

#include <array>

namespace ow::gx {

vk::raii::Pipeline createMeshPipeline(const vk::raii::Device& dev, const MeshPipelineDesc& d) {
    vk::raii::ShaderModule const vert(dev, {.codeSize = d.vertexShader.size_bytes(), .pCode = d.vertexShader.data()});
    vk::raii::ShaderModule const frag(dev,
                                      {.codeSize = d.fragmentShader.size_bytes(), .pCode = d.fragmentShader.data()});
    const std::array stages = {
        vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eVertex, .module = *vert, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment, .module = *frag, .pName = "main"},
    };
    const vk::PipelineVertexInputStateCreateInfo vertexInput{
        .vertexBindingDescriptionCount = static_cast<std::uint32_t>(d.bindings.size()),
        .pVertexBindingDescriptions = d.bindings.data(),
        .vertexAttributeDescriptionCount = static_cast<std::uint32_t>(d.attributes.size()),
        .pVertexAttributeDescriptions = d.attributes.data()};
    const vk::PipelineInputAssemblyStateCreateInfo inputAssembly{.topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{.polygonMode = vk::PolygonMode::eFill,
                                                          .cullMode = d.cullMode,
                                                          .frontFace = vk::FrontFace::eCounterClockwise,
                                                          .lineWidth = 1.0f};
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
    const bool opaque = d.blend == BlendKind::Opaque;
    const vk::PipelineDepthStencilStateCreateInfo depth{.depthTestEnable = d.depthTest ? vk::True : vk::False,
                                                        .depthWriteEnable =
                                                            (opaque && d.depthTest) ? vk::True : vk::False,
                                                        .depthCompareOp = vk::CompareOp::eLessOrEqual};
    vk::PipelineColorBlendAttachmentState blendAttachment{
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
    if (!opaque) {
        blendAttachment.blendEnable = vk::True;
        blendAttachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
        blendAttachment.dstColorBlendFactor =
            d.blend == BlendKind::Additive ? vk::BlendFactor::eOne : vk::BlendFactor::eOneMinusSrcAlpha;
        blendAttachment.colorBlendOp = vk::BlendOp::eAdd;
        blendAttachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
        blendAttachment.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
        blendAttachment.alphaBlendOp = vk::BlendOp::eAdd;
    }
    const vk::PipelineColorBlendStateCreateInfo blend{.attachmentCount = 1, .pAttachments = &blendAttachment};
    const std::array dynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor,
                                      vk::DynamicState::eCullMode};
    const vk::PipelineDynamicStateCreateInfo dynamic{
        .dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size() - (d.dynamicCullMode ? 0 : 1)),
        .pDynamicStates = dynamicStates.data()};
    const vk::PipelineRenderingCreateInfo rendering{
        .colorAttachmentCount = 1, .pColorAttachmentFormats = &d.colorFormat, .depthAttachmentFormat = d.depthFormat};
    return vk::raii::Pipeline(dev, nullptr,
                              vk::GraphicsPipelineCreateInfo{.pNext = &rendering,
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
                                                             .layout = d.layout});
}

} // namespace ow::gx
