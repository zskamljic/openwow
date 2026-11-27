#pragma once

// Full-screen effects over the 3D scene (docs/re/glow.md). The client has one effect object per effect:
// EffectGlow (0x008BFE80), EffectDeath (0x007EA260), EffectNetherWorld (0x007EA470) and EffectSpecial (0x007EA5F0).
// They share the FFX render targets made by FFX_CreateTargets (0x008C15F0); openwow mirrors that with FfxTargets
// plus one class per effect. Glow is the frame-facing adapter: the scene image and record() callers stay as they were.
//   blur  = gauss(box4x4(scene)) at a quarter of the screen size
// glow:   out = mix(scene, blur, blurAmount) + blur^2 * glow
// death:  L = luma(scene + blur^2 * glow); out = L + tint * saturate(4 L (1 - L))
// nether world: two 4-tap blurs along a drifting direction field into the quarter images, then
//         r = 0.5 scene + blur; out = mix(scene, (0.5 r + (r.r + r.g + r.b) / 6) * tint, alpha)
// special: a fog image fed with noise at one edge and moved a row a frame, wrapped around the screen's centre, over
//         the scene desaturated and brightened

#include "ow/gx/device.hpp"
#include "ow/gx/resources.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ow::gx {

// Which of the original's effects is active (orig: 0x008C02E0 sets it, *0x00D45780).
enum class ScreenEffect : std::uint8_t {
    Glow,        // EffectGlow (0x008BFE80)
    Death,       // the ghost's: ffxDeath (0x007EA260; ScreenEffect.dbc type 1 in the world, 0x004F7020)
    NetherWorld, // invisibility's: ffxNetherWorld (0x007EA470; ScreenEffect.dbc type 2)
    Special,     // ffxSpecial (0x007EA5F0; ScreenEffect.dbc type 3: mists, the zombie's vision, Death Gate)
};

// The nether world's per-frame state (orig: its blur pass 0x007E9B10 and combine pass 0x007E8C80), kept by the app.
struct NetherParams {
    static constexpr std::size_t kGridVertices = 36; // a 6x6 grid, row by row from the top
    // Each vertex's byte of the direction field, round((v + 1) * 127.5) for v in [-1, 1], four to a word (the shader
    // reads them as uvec4[3]).
    std::array<std::uint32_t, 12> grid{};
    float baseAngle = 0.0f; // radians: the camera's angle plus 0.5 cos T
    float alpha = 0.0f;     // the combine's fade in, 0 .. 0.75
};

// The special effect's per-frame state (orig: its passes 0x007E92A0, 0x007E9080, 0x007E9670), kept by the app.
struct SpecialParams {
    std::array<float, 4> color{}; // the row's colour (rgba), modulating the noise fed into the fog
    float decay = 0.0f;           // alpha the fog loses a frame (the row's int1 / 255)
    float desaturate = 0.0f;      // the scene's desaturation (int2 / 100, fading in)
    float brighten = 0.0f;        // the scene's lerp towards white (0.1, fading in)
    std::uint32_t noiseRow = 0;   // the noise texture's row fed in this frame, 0..256
    bool reset = false;           // the fog image starts empty (orig: 0x007E7FE0 on activation)
};

// The special effect's noise texture, 256x256 alpha values row by row (orig: 0x007E8E40): five octaves of the
// client's smoothed value noise at (x, y) / 4 (0x00985580), (n + 3) / 4 as a byte. Pure, so it is tested.
inline constexpr std::uint32_t kSpecialNoiseSize = 256;
[[nodiscard]] std::vector<std::uint8_t> specialNoise();
// One sample of that noise (0x00985580 with 5 octaves), for the tests.
[[nodiscard]] float specialNoiseValue(float x, float y);

// EffectGlow's own parameters (orig: 0x008BFDE0, called from 0x004F8770): the zone's LightParams glow (also the
// death pass's blur^2 weight) and the drunk blur's lerp. The other effects have their own structs above; the client
// keeps one effect object per effect, not one object with all four effects' fields.
struct GlowParams {
    float glow = 0.0f;
    float blurAmount = 0.0f;
};

// Which effect is active and that effect's parameters (orig: FFX_SetActiveEffect 0x008C02E0, *0x00D45780). The
// frame still passes one aggregate so callers do not have to know which effect the player's row selected.
struct FfxParams {
    ScreenEffect effect = ScreenEffect::Glow;
    GlowParams glow;
    NetherParams nether;
    SpecialParams special;
};

// Pure pass parameters shared by the recording code and its tests: these are the exact values pushed into the
// shaders, so keeping them identical across the split is the no-behaviour-change evidence.
namespace detail {

struct CompositePlan {
    float glow;
    float blurAmount;
};
[[nodiscard]] CompositePlan compositePlan(ScreenEffect effect, const GlowParams& glow, const NetherParams& nether);

struct NetherBlurPlan {
    std::array<std::uint32_t, 12> grid;
    std::array<float, 2> step;
    float baseAngle;
};
[[nodiscard]] NetherBlurPlan netherBlurPlan(const NetherParams& nether, std::uint32_t width, std::uint32_t height);

struct SpecialPlan {
    std::array<float, 4> color;
    std::uint32_t noiseRow;
    float decay;
    float desaturate;
    float brighten;
    std::array<float, 2> fogTexel;
};
[[nodiscard]] SpecialPlan specialPlan(const SpecialParams& special, std::uint32_t fogWidth, std::uint32_t fogHeight);

} // namespace detail

// The images and sampler shared by all four effects (orig: FFX_CreateTargets 0x008C15F0: scene 0x00D457A0,
// quarter A 0x00D45810, quarter B 0x00D4582C). The special effect's private noise and fog are owned by EffectSpecial,
// as they are by EffectSpecial_Construct 0x007EA5F0.
class FfxTargets {
public:
    enum class Target : std::uint8_t { Scene = 0, QuarterA, QuarterB, Count };

    // Allocation can fail, so the class has a factory and no public constructor.
    [[nodiscard]] static std::expected<std::unique_ptr<FfxTargets>, std::string>
    create(const Device& device, vk::Format format, vk::Extent2D extent);

    [[nodiscard]] const Image& sceneImage() const { return m_scene; }
    [[nodiscard]] vk::Extent2D extent() const { return m_extent; }
    [[nodiscard]] vk::Extent2D quarter() const { return m_quarter; }
    [[nodiscard]] const Image& image(Target target) const {
        const std::array<const Image*, kSetCount> images{&m_scene, &m_quarterA, &m_quarterB};
        return *images[std::to_underlying(target)];
    }
    [[nodiscard]] vk::DescriptorSetLayout layout() const { return *m_setLayout; }
    [[nodiscard]] const vk::raii::DescriptorSet& set(Target target) const {
        return m_sets[static_cast<std::size_t>(target)];
    }

    FfxTargets(const FfxTargets&) = delete;
    FfxTargets& operator=(const FfxTargets&) = delete;
    FfxTargets(FfxTargets&&) = delete;
    FfxTargets& operator=(FfxTargets&&) = delete;
    ~FfxTargets() = default;

private:
    FfxTargets() = default;

    static constexpr std::size_t kSetCount = std::to_underlying(Target::Count);
    vk::Extent2D m_extent{};
    vk::Extent2D m_quarter{};
    Image m_scene, m_quarterA, m_quarterB;
    vk::raii::Sampler m_sampler{nullptr};
    vk::raii::DescriptorSetLayout m_setLayout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    std::array<vk::raii::DescriptorSet, kSetCount> m_sets{nullptr, nullptr, nullptr};
};

// orig: EffectGlow_Create @ 0x008BFE80 (docs/re/glow.md): Box4 -> Gauss4 (twice) -> FFXGlow.
class EffectGlow {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<EffectGlow>, std::string>
    create(const Device& device, const FfxTargets& targets, vk::Format format);

    // Expects the scene image in shader-read layout; leaves quarter A shader-read for the composite.
    void record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const FfxTargets& targets,
                const GlowParams& params) const;

    EffectGlow(const EffectGlow&) = delete;
    EffectGlow& operator=(const EffectGlow&) = delete;
    EffectGlow(EffectGlow&&) = delete;
    EffectGlow& operator=(EffectGlow&&) = delete;
    ~EffectGlow() = default;

private:
    EffectGlow() = default;

    vk::Extent2D m_quarter{};
    vk::raii::PipelineLayout m_boxLayout{nullptr}, m_gaussLayout{nullptr}, m_compositeLayout{nullptr};
    vk::raii::Pipeline m_box{nullptr}, m_gauss{nullptr}, m_composite{nullptr};
};

// orig: EffectDeath_Create @ 0x007EA260 (docs/re/glow.md): Box4 -> Gauss4 -> FFXDeath.
class EffectDeath {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<EffectDeath>, std::string>
    create(const Device& device, const FfxTargets& targets, vk::Format format);

    // Expects the scene image in shader-read layout.
    void record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const FfxTargets& targets,
                const GlowParams& params) const;

    EffectDeath(const EffectDeath&) = delete;
    EffectDeath& operator=(const EffectDeath&) = delete;
    EffectDeath(EffectDeath&&) = delete;
    EffectDeath& operator=(EffectDeath&&) = delete;
    ~EffectDeath() = default;

private:
    EffectDeath() = default;

    vk::Extent2D m_quarter{};
    vk::raii::PipelineLayout m_boxLayout{nullptr}, m_gaussLayout{nullptr}, m_compositeLayout{nullptr};
    vk::raii::Pipeline m_box{nullptr}, m_gauss{nullptr}, m_death{nullptr};
};

// orig: EffectNetherWorld_Construct @ 0x007EA470 (docs/re/glow.md): PassNetherBlur twice -> PassNetherCombine.
class EffectNetherWorld {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<EffectNetherWorld>, std::string>
    create(const Device& device, const FfxTargets& targets, vk::Format format);

    // Expects the scene image in shader-read layout.
    void record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const FfxTargets& targets,
                const NetherParams& params) const;

    EffectNetherWorld(const EffectNetherWorld&) = delete;
    EffectNetherWorld& operator=(const EffectNetherWorld&) = delete;
    EffectNetherWorld(EffectNetherWorld&&) = delete;
    EffectNetherWorld& operator=(EffectNetherWorld&&) = delete;
    ~EffectNetherWorld() = default;

private:
    EffectNetherWorld() = default;

    vk::Extent2D m_quarter{};
    vk::Extent2D m_extent{};
    vk::raii::PipelineLayout m_blurLayout{nullptr}, m_combineLayout{nullptr};
    vk::raii::Pipeline m_blur{nullptr}, m_combine{nullptr};
};

// orig: EffectSpecial_Construct @ 0x007EA5F0 (docs/re/glow.md): its noise/fog textures and three passes.
class EffectSpecial {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<EffectSpecial>, std::string>
    create(const Device& device, const FfxTargets& targets, vk::Format format);

    // Expects the scene image in shader-read layout. The fog image carries over between frames.
    void record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const FfxTargets& targets,
                const SpecialParams& params);

    EffectSpecial(const EffectSpecial&) = delete;
    EffectSpecial& operator=(const EffectSpecial&) = delete;
    EffectSpecial(EffectSpecial&&) = delete;
    EffectSpecial& operator=(EffectSpecial&&) = delete;
    ~EffectSpecial() = default;

private:
    enum class FogSet : std::uint8_t { Noise = 0, FogA, FogB, Count };
    EffectSpecial() = default;

    static constexpr std::size_t kSetCount = std::to_underlying(FogSet::Count);
    vk::Extent2D m_extent{};
    Image m_noise;
    std::array<Image, 2> m_fog;
    std::size_t m_fogCurrent = 0; // which m_fog holds the fog
    bool m_fogValid = false;      // m_fog[m_fogCurrent] has been written (else it is cleared first)
    vk::raii::Sampler m_sampler{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    std::array<vk::raii::DescriptorSet, kSetCount> m_sets{nullptr, nullptr, nullptr};
    vk::raii::PipelineLayout m_injectLayout{nullptr}, m_propagateLayout{nullptr}, m_combineLayout{nullptr};
    vk::raii::Pipeline m_inject{nullptr}, m_propagate{nullptr}, m_combine{nullptr};
};

// The frame-facing adapter: the renderer keeps rendering into sceneImage() and calling record() with the frame's
// selected effect, while the passes are owned by the four effect classes above.
class Glow {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<Glow>, std::string>
    create(const Device& device, vk::Format format, vk::Extent2D extent);

    // The colour target the scene is rendered into (format and size as given to create()).
    [[nodiscard]] const Image& sceneImage() const { return m_targets->sceneImage(); }

    // Records the passes of the selected effect into `target`. Expects the scene image in colour-attachment layout
    // with the scene written, and `target` in colour-attachment layout; leaves the scene image in shader-read layout.
    void record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const FfxParams& params);

    Glow(const Glow&) = delete;
    Glow& operator=(const Glow&) = delete;
    Glow(Glow&&) = delete;
    Glow& operator=(Glow&&) = delete;
    ~Glow() = default;

private:
    Glow() = default;

    std::unique_ptr<FfxTargets> m_targets;
    std::unique_ptr<EffectGlow> m_glow;
    std::unique_ptr<EffectDeath> m_death;
    std::unique_ptr<EffectNetherWorld> m_nether;
    std::unique_ptr<EffectSpecial> m_special;
};

} // namespace ow::gx
