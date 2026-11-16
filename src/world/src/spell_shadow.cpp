#include "ow/world/spell_shadow.hpp"

#include "ow/core/log.hpp"
#include "ow/formats/image.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/world.hpp"

#include "shaders/projector_frag.hpp"
#include "shaders/projector_vert.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <span>
#include <tuple>
#include <utility>

namespace ow::world {

namespace {

// The circle textures, by 0x004F66C0's state: 0 (a place in range) and 1 (not), loaded by CGWorldFrame's constructor
// (0x004FABD0) from the table at 0x00AC799C.
constexpr const char* kAcceptable = "Interface\\SpellShadow\\Spell-Shadow-Acceptable.blp";
constexpr const char* kUnacceptable = "Interface\\SpellShadow\\Spell-Shadow-Unacceptable.blp";
// The projector's second texture (0x007E4A40: 64 x 8, made by 0x007E36E0), a fade at the box's bottom and top.
constexpr std::uint32_t kShadowAddWidth = 64, kShadowAddHeight = 8;
// Vertices per pass in one frame. The client takes each query entry's triangles while they fit 0x10000 vertices
// (0x007E3E80); a 20-yard circle on terrain is about 4500.
constexpr std::uint32_t kMaxVertices = 0x10000;

struct PushConstants {
    std::int32_t circle;
    std::int32_t shadowAdd;
};

} // namespace

struct SpellShadowRenderer::Vertex {
    glm::vec3 position; // camera-relative
    glm::vec3 uv;       // the circle's (u, v), ShadowAdd's u
};

glm::vec3 SpellShadowRenderer::textureCoords(const glm::vec3& offset, float radius) {
    // 0x007E2D60, row vectors: the offset from the box centre, over the box's size, turned by -pi/2 about z
    // (0x009F1FF4) and moved by a half; the second matrix gives z over the box's height plus a half.
    const glm::vec2 s = glm::vec2(offset) / (2.0f * radius);
    return {s.y + 0.5f, -s.x + 0.5f, (offset.z / (2.0f * kHalfHeight)) + 0.5f};
}

std::uint8_t SpellShadowRenderer::shadowAddAlpha(std::uint32_t i) {
    // 0x007E36E0: t = i / (width - 1) * 12 (kSunDistance); t / 2 below 2 (g_defaultStepHeight), 1 below 10
    // (0x009E30CC), then (12 - t) / 2, never below 0; times 255, rounded.
    constexpr float kEnd = 12.0f;
    constexpr float kRampUp = 2.0f;
    constexpr float kRampDown = 10.0f;
    const float t = static_cast<float>(i) / static_cast<float>(kShadowAddWidth - 1) * kEnd;
    float a = 1.0f;
    if (t < kRampUp) {
        a = t * 0.5f;
    } else if (t >= kRampDown) {
        a = std::max((kEnd - t) * 0.5f, 0.0f);
    }
    return static_cast<std::uint8_t>(std::lrint(a * 255.0f));
}

SpellShadowRenderer::SpellShadowRenderer(const gx::Device& device, TextureCache& textures,
                                         const FrameUniforms& uniforms)
    : m_device(device), m_textures(textures), m_uniforms(uniforms) {}

SpellShadowRenderer::~SpellShadowRenderer() = default;

std::expected<std::unique_ptr<SpellShadowRenderer>, std::string>
SpellShadowRenderer::create(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms,
                            vk::Format colorFormat, vk::Format depthFormat) {
    auto renderer = std::unique_ptr<SpellShadowRenderer>(new SpellShadowRenderer(device, textures, uniforms));
    if (auto r = renderer->init(colorFormat, depthFormat); !r) {
        return std::unexpected(r.error());
    }
    return renderer;
}

std::expected<void, std::string> SpellShadowRenderer::init(vk::Format colorFormat, vk::Format depthFormat) try {
    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        auto buffer = gx::Buffer::create(m_device, std::size_t{kMaxVertices} * 2 * sizeof(Vertex),
                                         vk::BufferUsageFlagBits::eVertexBuffer, true);
        if (!buffer) {
            return std::unexpected("spell shadow: vertex buffer: " + buffer.error());
        }
        m_vertices.push_back(std::move(*buffer));
    }
    const vk::PushConstantRange push{.stageFlags = vk::ShaderStageFlagBits::eFragment, .size = sizeof(PushConstants)};
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout()};
    m_layout = vk::raii::PipelineLayout(m_device.device(), {
                                                               .setLayoutCount = setLayouts.size(),
                                                               .pSetLayouts = setLayouts.data(),
                                                               .pushConstantRangeCount = 1,
                                                               .pPushConstantRanges = &push,
                                                           });
    const std::array bindings = {
        vk::VertexInputBindingDescription{
            .binding = 0,
            .stride = sizeof(Vertex),
            .inputRate = vk::VertexInputRate::eVertex,
        },
    };
    const std::array attributes = {
        vk::VertexInputAttributeDescription{
            .location = 0,
            .binding = 0,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(Vertex, position),
        },
        vk::VertexInputAttributeDescription{
            .location = 1,
            .binding = 0,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(Vertex, uv),
        },
    };
    // Blending mode 2 (0x004F8A40 sets render state 6), no culling: the projector takes every triangle in the box,
    // those facing down too (its mode 5 has bit 4, 0x007E32F0).
    const gx::MeshPipelineDesc desc{
        .vertexShader = kProjectorVert,
        .fragmentShader = kProjectorFrag,
        .bindings = bindings,
        .attributes = attributes,
        .layout = *m_layout,
        .colorFormat = colorFormat,
        .depthFormat = depthFormat,
        .blend = gx::BlendKind::Alpha,
    };
    m_pipeline = gx::createMeshPipeline(m_device.device(), desc);
    return {};
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("spell shadow: {}", e.what()));
}

void SpellShadowRenderer::loadTextures() {
    // Clamped: the projected coordinates run past [0, 1] on the triangles that reach out of the box, and the
    // textures' edges are clear there.
    gx::Uploader uploader(m_device);
    m_acceptable = m_textures.acquire(kAcceptable, uploader, SamplerMode::Clamp);
    m_unacceptable = m_textures.acquire(kUnacceptable, uploader, SamplerMode::Clamp);
    m_shadowAdd = m_textures.acquire(
        "openwow:ShadowAdd",
        [] {
            auto image = formats::Image::create(kShadowAddWidth, kShadowAddHeight);
            for (std::uint32_t y = 0; y < kShadowAddHeight; ++y) {
                const auto row = image.row(y);
                for (std::uint32_t x = 0; x < kShadowAddWidth; ++x) {
                    const std::size_t at = std::size_t{x} * 4;
                    row[at] = row[at + 1] = row[at + 2] = 0xFF; // 0x007E36E0 keeps the colour white
                    row[at + 3] = shadowAddAlpha(x);
                }
            }
            return image;
        },
        uploader, SamplerMode::Clamp);
    uploader.flush();
    m_texturesLoaded = true;
}

void SpellShadowRenderer::prepare(const gx::FrameContext& frame, const glm::dvec3& cameraPosition,
                                  const std::optional<GroundCircle>& circle, std::vector<CollisionTriangle>& solid,
                                  std::vector<CollisionTriangle>& liquid) {
    m_count = {};
    if (!circle) {
        return;
    }
    if (!m_texturesLoaded) {
        loadTextures();
    }
    m_circleTexture = (circle->acceptable ? m_acceptable : m_unacceptable).slot();
    const auto vertices = m_vertices[frame.frameSlot].mappedAs<Vertex>();
    const glm::vec3 shift(circle->centre - cameraPosition);
    std::uint32_t written = 0;
    const auto write = [&](std::vector<CollisionTriangle>& triangles, std::size_t pass) {
        // A WMO face can sit in several BSP leaves; the client's walk marks each face it took (0x80), so it is
        // drawn once. Blending it twice would show.
        std::ranges::sort(triangles, {}, [](const CollisionTriangle& t) {
            return std::tie(t.v[0].x, t.v[0].y, t.v[0].z, t.v[1].x, t.v[1].y, t.v[1].z, t.v[2].x, t.v[2].y, t.v[2].z);
        });
        const auto same = [](const CollisionTriangle& a, const CollisionTriangle& b) { return a.v == b.v; };
        const auto [last, end] = std::ranges::unique(triangles, same);
        triangles.erase(last, end);
        m_first.at(pass) = written;
        const std::uint32_t limit = written + kMaxVertices;
        for (const auto& t : triangles) {
            if (written + 3 > limit) {
                log::debug("spell shadow: {} triangles, past {} vertices", triangles.size(), kMaxVertices);
                break;
            }
            for (const auto& v : t.v) {
                vertices[written++] = {.position = v + shift, .uv = textureCoords(v, circle->radius)};
            }
        }
        m_count.at(pass) = written - m_first.at(pass);
    };
    write(solid, std::to_underlying(ShadowPass::Solid));
    write(liquid, std::to_underlying(ShadowPass::Liquid));
}

void SpellShadowRenderer::draw(const gx::FrameContext& frame, ShadowPass pass) const {
    const auto at = std::to_underlying(pass);
    if (m_count.at(at) == 0) {
        return;
    }
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    cmd.bindVertexBuffers(0, {m_vertices[frame.frameSlot].handle()}, {0});
    const PushConstants pc{
        .circle = static_cast<std::int32_t>(m_circleTexture),
        .shadowAdd = static_cast<std::int32_t>(m_shadowAdd.slot()),
    };
    cmd.pushConstants<PushConstants>(*m_layout, vk::ShaderStageFlagBits::eFragment, 0, pc);
    cmd.draw(m_count.at(at), 1, m_first.at(at), 0);
}

} // namespace ow::world
