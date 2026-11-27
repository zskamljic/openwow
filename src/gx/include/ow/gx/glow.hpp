#pragma once

// Full-screen effects over the 3D scene (docs/re/glow.md): the original's ffxGlow, its ffxDeath while the player is
// a ghost, and its ffxNetherWorld while invisible. The glow and the death effect blur the same way:
//   blur  = gauss(box4x4(scene)) at a quarter of the screen size
// glow:   out = mix(scene, blur, blurAmount) + blur^2 * glow
// death:  L = luma(scene + blur^2 * glow); out = L + tint * saturate(4 L (1 - L))
// nether world: two 4-tap blurs along a drifting direction field into the quarter images, then
//         r = 0.5 scene + blur; out = mix(scene, (0.5 r + (r.r + r.g + r.b) / 6) * tint, alpha)
// special: a fog image fed with noise at one edge and moved a row a frame, wrapped around the screen's centre, over
//         the scene desaturated and brightened
// The scene is rendered into sceneImage(); record() then draws the result into the target.

#include "ow/gx/device.hpp"
#include "ow/gx/resources.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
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

// EffectGlow's own parameters (orig: 0x008BFDE0): the zone's LightParams glow (also the death pass's blur^2 weight)
// and the drunk blur's lerp. The other effects have their own structs above; the client keeps one effect object per
// effect, not one object with all four effects' fields.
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

class Glow {
public:
    // Allocation can fail, so the class has a factory and no public constructor.
    [[nodiscard]] static std::expected<std::unique_ptr<Glow>, std::string>
    create(const Device& device, vk::Format format, vk::Extent2D extent);

    // The colour target the scene is rendered into (format and size as given to create()).
    [[nodiscard]] const Image& sceneImage() const { return m_scene; }

    // Records the passes of params.effect: box, two Gauss and the glow's or the death's composite; or the nether
    // world's two blurs and its combine. Expects the scene image in
    // colour-attachment layout with the scene written, and `target` in colour-attachment layout; leaves the scene image
    // in shader-read layout and `target` written. The special effect's fog image carries over from frame to frame.
    void record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const FfxParams& params);

private:
    Glow() = default;
    void recordNether(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const NetherParams& nether) const;
    void recordSpecial(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const SpecialParams& special);

    // Indices into m_sets: which image a descriptor set samples.
    static constexpr std::size_t kSceneSet = 0, kQuarterASet = 1, kQuarterBSet = 2, kNoiseSet = 3, kFogSet = 4,
                                 kSetCount = 6; // kFogSet + i samples m_fog[i]

    vk::Extent2D m_extent{};
    vk::Extent2D m_quarter{};
    Image m_scene, m_quarterA, m_quarterB;
    Image m_noise;                // the special effect's noise (R8)
    std::array<Image, 2> m_fog;   // its fog, last frame's and this frame's (the original has one, read and written)
    std::size_t m_fogCurrent = 0; // which m_fog holds the fog
    bool m_fogValid = false;      // m_fog[m_fogCurrent] has been written (else it is cleared first)
    vk::raii::Sampler m_sampler{nullptr};
    vk::raii::DescriptorSetLayout m_setLayout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    std::array<vk::raii::DescriptorSet, kSetCount> m_sets{nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    vk::raii::PipelineLayout m_boxLayout{nullptr}, m_gaussLayout{nullptr}, m_compositeLayout{nullptr};
    vk::raii::PipelineLayout m_netherBlurLayout{nullptr};
    vk::raii::PipelineLayout m_injectLayout{nullptr}, m_propagateLayout{nullptr}, m_specialCombineLayout{nullptr};
    vk::raii::Pipeline m_box{nullptr}, m_gauss{nullptr}, m_composite{nullptr}, m_death{nullptr};
    vk::raii::Pipeline m_netherBlur{nullptr}, m_netherCombine{nullptr};
    vk::raii::Pipeline m_inject{nullptr}, m_propagate{nullptr}, m_specialCombine{nullptr};
};

} // namespace ow::gx
