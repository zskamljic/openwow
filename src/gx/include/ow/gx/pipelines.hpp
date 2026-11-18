#pragma once

// Shared graphics-pipeline construction for every renderer (world meshes, full-screen passes):
// dynamic rendering, dynamic viewport/scissor, depth test, and one of the blend setups the
// original client's materials need. A pass without a depth attachment uses depthTest = false and
// depthFormat = eUndefined.

#include "ow/gx/vk.hpp"

#include <cstdint>
#include <span>

namespace ow::gx {

enum class BlendKind : std::uint8_t {
    Opaque,    // depth write on, no blending (alpha keying happens in the shader)
    Alpha,     // src*a + dst*(1-a), depth write off
    Additive,  // src*a + dst, depth write off
    DepthOnly, // depth write on, colour writes off (a depth prepass; alpha keying happens in the shader)
};

struct MeshPipelineDesc {
    std::span<const std::uint32_t> vertexShader;
    std::span<const std::uint32_t> fragmentShader;
    std::span<const vk::VertexInputBindingDescription> bindings;
    std::span<const vk::VertexInputAttributeDescription> attributes;
    vk::PipelineLayout layout;
    vk::Format colorFormat = vk::Format::eUndefined;
    vk::Format depthFormat = vk::Format::eUndefined;
    BlendKind blend = BlendKind::Opaque;
    vk::CullModeFlags cullMode = vk::CullModeFlagBits::eNone;
    // The cull mode is set with cmd.setCullMode (core in Vulkan 1.3) before each draw; `cullMode` is then ignored.
    bool dynamicCullMode = false;
    // Depth test and depth write are set with cmd.setDepthTestEnable/setDepthWriteEnable (core in Vulkan 1.3) before
    // each draw; the blend kind's defaults are then ignored.
    bool dynamicDepth = false;
    bool depthTest = true; // false: no depth test and no depth write (sky)
};

vk::raii::Pipeline createMeshPipeline(const vk::raii::Device& device, const MeshPipelineDesc& desc);

} // namespace ow::gx
