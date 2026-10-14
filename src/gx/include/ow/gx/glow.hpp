#pragma once

// Full-screen glow, the original's ffxGlow effect (docs/re/glow.md):
//   blur  = gauss(box4x4(scene)) at a quarter of the screen size
//   out   = mix(scene, blur, blurAmount) + blur^2 * glow
// The scene is rendered into sceneImage(); record() then draws the result into the target.

#include "ow/gx/device.hpp"
#include "ow/gx/resources.hpp"

#include <array>
#include <cstddef>
#include <expected>
#include <memory>
#include <string>

namespace ow::gx {

struct GlowParams {
    float glow = 0.0f;       // LightParams glow of the zone (0 = no glow)
    float blurAmount = 0.0f; // lerp of the whole frame towards the blur (the drunk effect)
};

class Glow {
public:
    // Allocation can fail, so the class has a factory and no public constructor.
    [[nodiscard]] static std::expected<std::unique_ptr<Glow>, std::string>
    create(const Device& device, vk::Format format, vk::Extent2D extent);

    // The colour target the scene is rendered into (format and size as given to create()).
    const Image& sceneImage() const { return m_scene; }

    // Records the three passes. Expects the scene image in colour-attachment layout with the
    // scene written, and `target` in colour-attachment layout; leaves the scene image in
    // shader-read layout and `target` written.
    void record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const GlowParams& params) const;

private:
    Glow() = default;

    // Indices into m_sets: which image a descriptor set samples.
    static constexpr std::size_t kSceneSet = 0, kQuarterASet = 1, kQuarterBSet = 2, kSetCount = 3;

    vk::Extent2D m_extent{}, m_quarter{};
    Image m_scene, m_quarterA, m_quarterB;
    vk::raii::Sampler m_sampler{nullptr};
    vk::raii::DescriptorSetLayout m_setLayout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    std::array<vk::raii::DescriptorSet, kSetCount> m_sets{nullptr, nullptr, nullptr};
    vk::raii::PipelineLayout m_boxLayout{nullptr}, m_gaussLayout{nullptr}, m_compositeLayout{nullptr};
    vk::raii::Pipeline m_box{nullptr}, m_gauss{nullptr}, m_composite{nullptr};
};

} // namespace ow::gx
