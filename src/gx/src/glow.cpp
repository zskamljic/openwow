#include "ow/gx/glow.hpp"

#include "ow/gx/pipelines.hpp"

#include "shaders/glowBox_frag.hpp"
#include "shaders/glowComposite_frag.hpp"
#include "shaders/glowDeath_frag.hpp"
#include "shaders/glowGauss_frag.hpp"
#include "shaders/netherBlur_frag.hpp"
#include "shaders/netherBlur_vert.hpp"
#include "shaders/netherCombine_frag.hpp"
#include "shaders/post_vert.hpp"
#include "shaders/specialCombine_frag.hpp"
#include "shaders/specialCombine_vert.hpp"
#include "shaders/specialInject_frag.hpp"
#include "shaders/specialPropagate_frag.hpp"

#include <cmath>
#include <format>
#include <span>

namespace ow::gx {
namespace {

// The composite passes' push constants (glowComposite.frag, glowDeath.frag).
struct CompositePush {
    float glow;
    float blurAmount;
};

// The original renders the glow at a quarter of the screen size (the 4x4 box pass, docs/re/glow.md).
constexpr std::uint32_t kDownsample = 4;

// netherBlur.vert's push constants.
struct NetherBlurPush {
    std::array<std::uint32_t, 12> grid;
    std::array<float, 2> step;
    float baseAngle;
};
// The nether blur's grid: 5x5 cells of two triangles (0x008C0F00(6, 6)).
constexpr std::uint32_t kNetherGridVertices = 5 * 5 * 6;
// One tap of the nether blur, in scene pixels: c1.x = 8 texels of the scene in 0x007E9B10 (in the RECT path the
// same 8 pixels on both axes; the pow2 2D path scales the vertical step by its texture's height / width).
constexpr float kNetherTapPixels = 8.0f;

// The special effect (docs/re/glow.md "The special effect"): its fog image's size (0x007EA5F0), the rows its first
// pass writes, and its combine grid (0x007E8410: 33x33 vertices).
constexpr vk::Extent2D kFogExtent{.width = 256, .height = 128};
constexpr std::int32_t kFogFirstRow = 124; // specialInject.frag writes 124 (noise) and 127 (the colour)
constexpr std::uint32_t kFogRows = 4;
constexpr std::uint32_t kSpecialGridVertices = 32 * 32 * 6;
constexpr vk::Format kFogFormat = vk::Format::eR8G8B8A8Unorm; // the original's ARGB8 render target

// specialInject.frag's push constants.
struct InjectPush {
    std::array<float, 4> color;
    std::uint32_t noiseRow;
};
// specialCombine's: the fragment shader's two, then the vertex shader's at offset 8.
struct SpecialCombinePush {
    float desaturate;
    float brighten;
    std::array<float, 2> fogTexel;
};

// orig: 0x009852A0 (docs/re/glow.md "The special effect"): the hash of the cell and its eight neighbours, centre
// 1/4, sides 1/8, corners 1/16. The hash is an integer one in [-1, 1] (n = y * 57 + x), with the client's constant.
double smoothedNoise(std::int32_t ix, std::int32_t iy) {
    const auto hash = [](std::uint32_t m) {
        m ^= m << 13U;
        const std::uint32_t v = (((m * m * 15731U) + 789221U) * m + 0xD208DD03U) & 0x7FFFFFFFU;
        return 1.0 - static_cast<double>(v) / 1073741824.0; // 0x00AA2E8C = 2^-30
    };
    const std::uint32_t n = (static_cast<std::uint32_t>(iy) * 57U) + static_cast<std::uint32_t>(ix);
    const double corners = hash(n - 58U) + hash(n - 56U) + hash(n + 56U) + hash(n + 58U);
    const double sides = hash(n - 1U) + hash(n + 1U) + hash(n - 57U) + hash(n + 57U);
    return (hash(n) * 0.25) + (corners * 0.0625) + (sides * 0.125);
}

// orig: 0x009854D0: the smoothed noise at the four corners around (x, y), interpolated bilinearly (no fade curve).
double interpolatedNoise(float x, float y) {
    const double fx = std::floor(x);
    const double fy = std::floor(y);
    const auto ix = static_cast<std::int32_t>(fx);
    const auto iy = static_cast<std::int32_t>(fy);
    const auto tx = static_cast<float>(x - fx);
    const auto ty = static_cast<float>(y - fy);
    const auto a = static_cast<float>(smoothedNoise(ix, iy));
    const auto b = static_cast<float>(smoothedNoise(ix, iy + 1));
    const auto c = static_cast<float>(smoothedNoise(ix + 1, iy));
    const auto d = static_cast<float>(smoothedNoise(ix + 1, iy + 1));
    const double ac = a + ((c - a) * tx);
    const double bd = b + ((d - b) * tx);
    return ac + ((bd - ac) * ty);
}

using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

vk::raii::Pipeline createPostPipeline(const vk::raii::Device& dev, vk::PipelineLayout layout, vk::Format format,
                                      std::span<const std::uint32_t> fragment,
                                      std::span<const std::uint32_t> vertex = kPostVert) {
    return createMeshPipeline(dev, {
                                       .vertexShader = vertex,
                                       .fragmentShader = fragment,
                                       .bindings = {},
                                       .attributes = {},
                                       .layout = layout,
                                       .colorFormat = format,
                                       .depthTest = false,
                                   });
}

// Draws one full-screen triangle (or `vertices` of the bound vertex shader's own) into `target` (colour-attachment
// layout, contents discarded).
// `load` keeps (eLoad) or clears to zero (eClear) the target instead; `bind` may narrow the scissor.
template <typename Bind>
void fullScreenPass(const vk::raii::CommandBuffer& cmd, vk::ImageView target, vk::Extent2D extent, const Bind& bind,
                    std::uint32_t vertices = 3, vk::AttachmentLoadOp load = vk::AttachmentLoadOp::eDontCare) {
    const vk::RenderingAttachmentInfo color{
        .imageView = target,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = load,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = vk::ClearValue{.color = vk::ClearColorValue(std::array{0.0f, 0.0f, 0.0f, 0.0f})},
    };
    cmd.beginRendering({
        .renderArea = {.offset = {.x = 0, .y = 0}, .extent = extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
    });
    cmd.setViewport(0, vk::Viewport{
                           .x = 0,
                           .y = 0,
                           .width = static_cast<float>(extent.width),
                           .height = static_cast<float>(extent.height),
                           .minDepth = 0,
                           .maxDepth = 1,
                       });
    cmd.setScissor(0, vk::Rect2D{.offset = {.x = 0, .y = 0}, .extent = extent});
    bind();
    cmd.draw(vertices, 1, 0, 0);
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

// orig: 0x00985580 with 5 octaves, as 0x007E8E40 calls it
float specialNoiseValue(float x, float y) {
    float sum = 0.0f; // the client keeps the running sum as a float between octaves
    float amplitude = 1.0f;
    for (int octave = 0; octave < 5; ++octave) {
        const auto frequency = static_cast<float>(1U << static_cast<unsigned>(octave));
        sum = static_cast<float>((interpolatedNoise(frequency * x, y * frequency) * amplitude) + sum);
        amplitude *= 0.5f;
    }
    return sum;
}

namespace detail {

CompositePlan compositePlan(ScreenEffect effect, const GlowParams& glow, const NetherParams& nether) {
    switch (effect) {
    case ScreenEffect::NetherWorld:
        // PassNetherCombine's alpha sits in the composite push's glow slot (0x007E8C80).
        return {.glow = nether.alpha, .blurAmount = 0.0f};
    case ScreenEffect::Glow:
    case ScreenEffect::Death:
    case ScreenEffect::Special:
        // The death shader ignores blurAmount, but the original still pushes the frame's value for both passes.
        return {.glow = glow.glow, .blurAmount = glow.blurAmount};
    }
    return {.glow = glow.glow, .blurAmount = glow.blurAmount};
}

NetherBlurPlan netherBlurPlan(const NetherParams& nether, std::uint32_t width, std::uint32_t height) {
    return {
        .grid = nether.grid,
        .step =
            {
                kNetherTapPixels / static_cast<float>(width),
                kNetherTapPixels / static_cast<float>(height),
            },
        .baseAngle = nether.baseAngle,
    };
}

SpecialPlan specialPlan(const SpecialParams& special, std::uint32_t fogWidth, std::uint32_t fogHeight) {
    return {
        .color = special.color,
        .noiseRow = special.noiseRow,
        .decay = special.decay,
        .desaturate = special.desaturate,
        .brighten = special.brighten,
        .fogTexel = {1.0f / static_cast<float>(fogWidth), 1.0f / static_cast<float>(fogHeight)},
    };
}

} // namespace detail

// orig: 0x007E8E40 (the noise texture's fill callback, set by EffectSpecial_Construct 0x007EA5F0)
std::vector<std::uint8_t> specialNoise() {
    constexpr std::uint32_t kN = kSpecialNoiseSize;
    constexpr float kScale = 64.0f / static_cast<float>(kN); // 0x009E8DD8 / the size, both axes
    std::vector<std::uint8_t> out(static_cast<std::size_t>(kN) * kN);
    for (std::uint32_t y = 0; y < kN; ++y) {
        for (std::uint32_t x = 0; x < kN; ++x) {
            const double v = specialNoiseValue(static_cast<float>(x) * kScale, static_cast<float>(y) * kScale);
            // (v + 3) * 0.25 * 255 + 0.5, rounded by the FPU and stored as a byte: values over 255 wrap, as there.
            const long rounded = std::lrint(((v + 3.0) * 0.25 * 255.0) + 0.5);
            out[(static_cast<std::size_t>(y) * kN) + x] = static_cast<std::uint8_t>(rounded & 0xFF);
        }
    }
    return out;
}

std::expected<std::unique_ptr<Glow>, std::string> Glow::create(const Device& device, vk::Format format,
                                                               vk::Extent2D extent) try {
    auto g = std::unique_ptr<Glow>(new Glow());
    g->m_extent = extent;
    g->m_quarter = vk::Extent2D{
        .width = std::max(1u, extent.width / kDownsample),
        .height = std::max(1u, extent.height / kDownsample),
    };
    const auto usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    auto scene =
        Image::create(device, {.format = format, .width = extent.width, .height = extent.height, .usage = usage});
    if (!scene) {
        return std::unexpected("glow: scene image: " + scene.error());
    }
    g->m_scene = std::move(*scene);
    for (Image* quarter : {&g->m_quarterA, &g->m_quarterB}) {
        auto img = Image::create(
            device, {.format = format, .width = g->m_quarter.width, .height = g->m_quarter.height, .usage = usage});
        if (!img) {
            return std::unexpected("glow: quarter image: " + img.error());
        }
        *quarter = std::move(*img);
    }

    for (Image& fog : g->m_fog) {
        auto img = Image::create(
            device, {.format = kFogFormat, .width = kFogExtent.width, .height = kFogExtent.height, .usage = usage});
        if (!img) {
            return std::unexpected("glow: fog image: " + img.error());
        }
        fog = std::move(*img);
    }
    {
        auto noise = Image::create(
            device, {.format = vk::Format::eR8Unorm, .width = kSpecialNoiseSize, .height = kSpecialNoiseSize});
        if (!noise) {
            return std::unexpected("glow: noise image: " + noise.error());
        }
        g->m_noise = std::move(*noise);
        // Made once (the original makes it with the effect, at world load) and kept across resizes.
        static const std::vector<std::uint8_t> kNoise = specialNoise();
        Uploader uploader(device);
        const std::array region{Uploader::Region{.size = kNoise.size()}};
        uploader.upload(g->m_noise, kNoise, region);
        uploader.flush();
        if (!uploader.ok()) {
            return std::unexpected("glow: noise upload: " + uploader.error());
        }
    }

    const auto& dev = device.device();
    g->m_sampler = vk::raii::Sampler(dev, vk::SamplerCreateInfo{
                                              .magFilter = vk::Filter::eLinear,
                                              .minFilter = vk::Filter::eLinear,
                                              .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                              .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                              .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                          });
    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
    };
    g->m_setLayout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &binding});
    const vk::DescriptorPoolSize poolSize{
        .type = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = kSetCount,
    };
    g->m_pool = vk::raii::DescriptorPool(dev, {
                                                  .flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                  .maxSets = kSetCount,
                                                  .poolSizeCount = 1,
                                                  .pPoolSizes = &poolSize,
                                              });
    std::array<vk::DescriptorSetLayout, kSetCount> layouts{};
    layouts.fill(*g->m_setLayout);
    auto sets = dev.allocateDescriptorSets(
        {.descriptorPool = *g->m_pool, .descriptorSetCount = kSetCount, .pSetLayouts = layouts.data()});
    const std::array<const Image*, kSetCount> sources{
        &g->m_scene, &g->m_quarterA, &g->m_quarterB, &g->m_noise, g->m_fog.data(), &g->m_fog[1],
    };
    for (std::size_t i = 0; i < kSetCount; ++i) {
        g->m_sets[i] = std::move(sets[i]);
        const vk::DescriptorImageInfo info{
            .sampler = *g->m_sampler,
            .imageView = sources[i]->view(),
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        dev.updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet = *g->m_sets[i],
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &info,
            },
            nullptr);
    }

    const vk::PushConstantRange gaussPush{.stageFlags = vk::ShaderStageFlagBits::eFragment, .size = 2 * sizeof(float)};
    const vk::PushConstantRange compositePush{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .size = sizeof(CompositePush),
    };
    const std::array compositeSets{*g->m_setLayout, *g->m_setLayout};
    g->m_boxLayout = vk::raii::PipelineLayout(dev, {.setLayoutCount = 1, .pSetLayouts = &*g->m_setLayout});
    g->m_gaussLayout = vk::raii::PipelineLayout(dev, {
                                                         .setLayoutCount = 1,
                                                         .pSetLayouts = &*g->m_setLayout,
                                                         .pushConstantRangeCount = 1,
                                                         .pPushConstantRanges = &gaussPush,
                                                     });
    g->m_compositeLayout = vk::raii::PipelineLayout(dev, {
                                                             .setLayoutCount = compositeSets.size(),
                                                             .pSetLayouts = compositeSets.data(),
                                                             .pushConstantRangeCount = 1,
                                                             .pPushConstantRanges = &compositePush,
                                                         });
    g->m_box = createPostPipeline(dev, *g->m_boxLayout, format, kGlowBoxFrag);
    g->m_gauss = createPostPipeline(dev, *g->m_gaussLayout, format, kGlowGaussFrag);
    g->m_composite = createPostPipeline(dev, *g->m_compositeLayout, format, kGlowCompositeFrag);
    g->m_death = createPostPipeline(dev, *g->m_compositeLayout, format, kGlowDeathFrag);
    const vk::PushConstantRange netherPush{
        .stageFlags = vk::ShaderStageFlagBits::eVertex,
        .size = sizeof(NetherBlurPush),
    };
    g->m_netherBlurLayout = vk::raii::PipelineLayout(dev, {
                                                              .setLayoutCount = 1,
                                                              .pSetLayouts = &*g->m_setLayout,
                                                              .pushConstantRangeCount = 1,
                                                              .pPushConstantRanges = &netherPush,
                                                          });
    g->m_netherBlur = createPostPipeline(dev, *g->m_netherBlurLayout, format, kNetherBlurFrag, kNetherBlurVert);
    // The combine takes the composite's two sets; its one push constant, alpha, sits where CompositePush::glow does.
    g->m_netherCombine = createPostPipeline(dev, *g->m_compositeLayout, format, kNetherCombineFrag);

    const vk::PushConstantRange injectPush{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .size = sizeof(InjectPush),
    };
    g->m_injectLayout = vk::raii::PipelineLayout(dev, {
                                                          .setLayoutCount = 1,
                                                          .pSetLayouts = &*g->m_setLayout,
                                                          .pushConstantRangeCount = 1,
                                                          .pPushConstantRanges = &injectPush,
                                                      });
    const vk::PushConstantRange propagatePush{.stageFlags = vk::ShaderStageFlagBits::eFragment, .size = sizeof(float)};
    g->m_propagateLayout = vk::raii::PipelineLayout(dev, {
                                                             .setLayoutCount = 1,
                                                             .pSetLayouts = &*g->m_setLayout,
                                                             .pushConstantRangeCount = 1,
                                                             .pPushConstantRanges = &propagatePush,
                                                         });
    const vk::PushConstantRange specialPush{
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
        .size = sizeof(SpecialCombinePush),
    };
    g->m_specialCombineLayout = vk::raii::PipelineLayout(dev, {
                                                                  .setLayoutCount = compositeSets.size(),
                                                                  .pSetLayouts = compositeSets.data(),
                                                                  .pushConstantRangeCount = 1,
                                                                  .pPushConstantRanges = &specialPush,
                                                              });
    g->m_inject = createPostPipeline(dev, *g->m_injectLayout, kFogFormat, kSpecialInjectFrag);
    g->m_propagate = createPostPipeline(dev, *g->m_propagateLayout, kFogFormat, kSpecialPropagateFrag);
    g->m_specialCombine =
        createPostPipeline(dev, *g->m_specialCombineLayout, format, kSpecialCombineFrag, kSpecialCombineVert);
    return g;
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("glow: {}", e.what()));
}

void Glow::record(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const FfxParams& params) {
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
    if (params.effect == ScreenEffect::NetherWorld) {
        recordNether(cmd, target, params.nether);
        return;
    }
    if (params.effect == ScreenEffect::Special) {
        recordSpecial(cmd, target, params.special);
        return;
    }
    toAttachment(cmd, m_quarterA);
    fullScreenPass(cmd, m_quarterA.view(), m_quarter, [&] {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_box);
        bindSet(*m_boxLayout, kSceneSet);
    });
    toShaderRead(cmd, m_quarterA);
    gauss(kQuarterASet, m_quarterB, 1.0f, 0.0f);
    gauss(kQuarterBSet, m_quarterA, 0.0f, 1.0f);
    fullScreenPass(cmd, target, m_extent, [&] {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                         params.effect == ScreenEffect::Death ? *m_death : *m_composite);
        bindSet(*m_compositeLayout, kSceneSet, 0);
        bindSet(*m_compositeLayout, kQuarterASet, 1);
        const auto composite = detail::compositePlan(params.effect, params.glow, params.nether);
        cmd.pushConstants<CompositePush>(*m_compositeLayout, vk::ShaderStageFlagBits::eFragment, 0,
                                         CompositePush{.glow = composite.glow, .blurAmount = composite.blurAmount});
    });
}

// orig: PassNetherBlur render @ 0x007E9B10, PassNetherCombine render @ 0x007E8C80 (docs/re/glow.md "Nether world"):
// the scene blurred into quarter B, B blurred again into quarter A, then A combined with the scene. Expects the scene
// image in shader-read layout.
void Glow::recordNether(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const NetherParams& nether) const {
    const auto plan = detail::netherBlurPlan(nether, m_extent.width, m_extent.height);
    const NetherBlurPush push{
        .grid = plan.grid,
        .step = plan.step,
        .baseAngle = plan.baseAngle,
    };
    const auto blur = [&](std::size_t source, const Image& dest) {
        toAttachment(cmd, dest);
        fullScreenPass(
            cmd, dest.view(), m_quarter,
            [&] {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_netherBlur);
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_netherBlurLayout, 0, *m_sets[source],
                                       nullptr);
                cmd.pushConstants<NetherBlurPush>(*m_netherBlurLayout, vk::ShaderStageFlagBits::eVertex, 0, push);
            },
            kNetherGridVertices);
        toShaderRead(cmd, dest);
    };
    blur(kSceneSet, m_quarterB);
    blur(kQuarterBSet, m_quarterA);
    fullScreenPass(cmd, target, m_extent, [&] {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_netherCombine);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_compositeLayout, 0, *m_sets[kSceneSet], nullptr);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_compositeLayout, 1, *m_sets[kQuarterASet], nullptr);
        const auto composite = detail::compositePlan(ScreenEffect::NetherWorld, {}, nether);
        cmd.pushConstants<CompositePush>(*m_compositeLayout, vk::ShaderStageFlagBits::eFragment, 0,
                                         CompositePush{.glow = composite.glow, .blurAmount = composite.blurAmount});
    });
}

// orig: the special effect's passes, rendered in order (docs/re/glow.md "The special effect"): 0x007E92A0 feeds a
// row of noise and a row of colour into the fog image, PassPropagateFog 0x007E9080 moves it a row on, PassFogCombine
// 0x007E9670 lays it over the scene. Expects the scene image in shader-read layout.
void Glow::recordSpecial(const vk::raii::CommandBuffer& cmd, vk::ImageView target, const SpecialParams& special) {
    const auto plan = detail::specialPlan(special, kFogExtent.width, kFogExtent.height);
    // The fog image lives in shader-read layout between frames; cleared (the original's 0x007E7FE0 flag) it starts
    // from nothing.
    const bool clear = special.reset || !m_fogValid;
    const Image& fog = m_fog[m_fogCurrent];
    transitionImage(cmd, fog.handle(), clear ? vk::ImageLayout::eUndefined : vk::ImageLayout::eShaderReadOnlyOptimal,
                    vk::ImageLayout::eColorAttachmentOptimal, Stage::eFragmentShader | Stage::eColorAttachmentOutput,
                    {}, Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite | Access::eColorAttachmentRead);
    fullScreenPass(
        cmd, fog.view(), kFogExtent,
        [&] {
            cmd.setScissor(0, vk::Rect2D{
                                  .offset = {.x = 0, .y = kFogFirstRow},
                                  .extent = {.width = kFogExtent.width, .height = kFogRows},
                              });
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_inject);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_injectLayout, 0, *m_sets[kNoiseSet], nullptr);
            cmd.pushConstants<InjectPush>(*m_injectLayout, vk::ShaderStageFlagBits::eFragment, 0,
                                          InjectPush{.color = plan.color, .noiseRow = plan.noiseRow});
        },
        3, clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad);
    toShaderRead(cmd, fog);
    m_fogValid = true;

    const std::size_t next = 1 - m_fogCurrent;
    toAttachment(cmd, m_fog[next]);
    fullScreenPass(cmd, m_fog[next].view(), kFogExtent, [&] {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_propagate);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_propagateLayout, 0, *m_sets[kFogSet + m_fogCurrent],
                               nullptr);
        cmd.pushConstants<float>(*m_propagateLayout, vk::ShaderStageFlagBits::eFragment, 0, plan.decay);
    });
    toShaderRead(cmd, m_fog[next]);
    m_fogCurrent = next;

    fullScreenPass(
        cmd, target, m_extent,
        [&] {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_specialCombine);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_specialCombineLayout, 0,
                                   *m_sets[kFogSet + m_fogCurrent], nullptr);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_specialCombineLayout, 1, *m_sets[kSceneSet],
                                   nullptr);
            cmd.pushConstants<SpecialCombinePush>(
                *m_specialCombineLayout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0,
                SpecialCombinePush{
                    .desaturate = plan.desaturate,
                    .brighten = plan.brighten,
                    .fogTexel = plan.fogTexel,
                });
        },
        kSpecialGridVertices);
}

} // namespace ow::gx
