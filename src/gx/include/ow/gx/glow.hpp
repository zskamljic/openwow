#pragma once

// Full-screen effects over the 3D scene (docs/re/glow.md): the original's ffxGlow, and its ffxDeath while the player is
// a ghost. Both blur the same way:
//   blur  = gauss(box4x4(scene)) at a quarter of the screen size
// glow:   out = mix(scene, blur, blurAmount) + blur^2 * glow
// death:  L = luma(scene + blur^2 * glow); out = L + tint * saturate(4 L (1 - L))
// The scene is rendered into sceneImage(); record() then draws the result into the target.

#include "ow/gx/device.hpp"
#include "ow/gx/resources.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>

namespace ow::gx {

// Which of the original's effects is active (orig: 0x008C02E0 sets it, *0x00D45780).
enum class ScreenEffect : std::uint8_t {
    Glow,  // EffectGlow (0x008BFE80)
    Death, // the ghost's: ffxDeath (0x007EA260; ScreenEffect.dbc type 1 in the world, 0x004F7020)
};

struct GlowParams {
    float glow = 0.0f;       // LightParams glow of the zone (0 = no glow); the death pass's blur^2 weight too
    float blurAmount = 0.0f; // lerp of the whole frame towards the blur (the drunk effect; not in the death pass)
    ScreenEffect effect = ScreenEffect::Glow;
};

class Glow {
public:
    // Allocation can fail, so the class has a factory and no public constructor.
    [[nodiscard]] static std::expected<std::unique_ptr<Glow>, std::string>
    create(const Device& device, vk::Format format, vk::Extent2D extent);

    // The colour target the scene is rendered into (format and size as given to create()).
    [[nodiscard]] const Image& sceneImage() const { return m_scene; }

    // Records the three passes (the last one the glow's or the death's, by params.effect). Expects the scene image in
    // colour-attachment layout with the scene written, and `target` in colour-attachment layout; leaves the scene image
    // in shader-read layout and `target` written.
    void record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const GlowParams& params) const;

private:
    Glow() = default;

    // Indices into m_sets: which image a descriptor set samples.
    static constexpr std::size_t kSceneSet = 0, kQuarterASet = 1, kQuarterBSet = 2, kSetCount = 3;

    vk::Extent2D m_extent{};
    vk::Extent2D m_quarter{};
    Image m_scene, m_quarterA, m_quarterB;
    vk::raii::Sampler m_sampler{nullptr};
    vk::raii::DescriptorSetLayout m_setLayout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    std::array<vk::raii::DescriptorSet, kSetCount> m_sets{nullptr, nullptr, nullptr};
    vk::raii::PipelineLayout m_boxLayout{nullptr}, m_gaussLayout{nullptr}, m_compositeLayout{nullptr};
    vk::raii::Pipeline m_box{nullptr}, m_gauss{nullptr}, m_composite{nullptr}, m_death{nullptr};
};

} // namespace ow::gx
