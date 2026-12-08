#include "ow/world/ribbons.hpp"

#include "ow/core/log.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/world.hpp"

#include "shaders/particle_frag.hpp"
#include "shaders/particle_vert.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <type_traits>

namespace ow::world {

namespace detail {

template <typename T>
T sampleRibbonTrack(const formats::M2Track<T>& track, AnimTime t, std::span<const std::uint32_t> globalLoops,
                    T fallback) {
    if (track.globalSequence < 0 && t.sequence >= track.sequences.size() && !track.sequences.empty()) {
        t.sequence = 0;
    }
    if (track.sequences.empty() || t.sequence >= track.sequences.size()) {
        return fallback;
    }
    const auto& keys = track.sequences[t.sequence];
    if (keys.values.empty()) {
        return fallback;
    }
    std::uint32_t time = t.time;
    if (track.globalSequence >= 0 && static_cast<std::size_t>(track.globalSequence) < globalLoops.size()) {
        const std::uint32_t loop = globalLoops[static_cast<std::size_t>(track.globalSequence)];
        if (loop != 0) {
            time = static_cast<std::uint32_t>(t.global % loop);
        }
    }
    if (keys.times.empty() || time <= keys.times.front() || keys.times.size() == 1) {
        return keys.values.front();
    }
    if (time >= keys.times.back()) {
        return keys.values.back();
    }
    const auto next = static_cast<std::size_t>(std::ranges::upper_bound(keys.times, time) - keys.times.begin());
    const std::size_t prev = next - 1;
    const auto span = static_cast<float>(keys.times[next] - keys.times[prev]);
    const float f = span > 0.0f ? static_cast<float>(time - keys.times[prev]) / span : 0.0f;
    using V = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<V, formats::M2Vec3> || std::is_same_v<V, glm::vec3> ||
                  std::is_same_v<V, std::array<float, 3>>) {
        return {
            keys.values[prev][0] + (keys.values[next][0] - keys.values[prev][0]) * f,
            keys.values[prev][1] + (keys.values[next][1] - keys.values[prev][1]) * f,
            keys.values[prev][2] + (keys.values[next][2] - keys.values[prev][2]) * f,
        };
    } else if constexpr (std::is_integral_v<V>) {
        return static_cast<V>(
            std::lround(static_cast<float>(keys.values[prev]) +
                        (static_cast<float>(keys.values[next]) - static_cast<float>(keys.values[prev])) * f));
    } else {
        return keys.values[prev] + (keys.values[next] - keys.values[prev]) * f;
    }
}

template std::uint16_t sampleRibbonTrack(const formats::M2Track<std::uint16_t>&, AnimTime,
                                         std::span<const std::uint32_t>, std::uint16_t);

std::uint8_t colorByte(float x) { return static_cast<std::uint8_t>(std::clamp(x * 255.0f + 0.5f, 0.0f, 255.0f)); }

} // namespace detail

namespace {

constexpr std::uint32_t kMaxVertices = 1u << 17; // per frame
constexpr std::uint32_t kMaxIndices = kMaxVertices * 3;
constexpr std::uint64_t kForgetAfterFrames = 600;
// A corrupt rate or lifetime must not allocate without bound; the client's largest ring is far below this.
constexpr float kMaxCapacity = 65536.0f;

// The particle shaders' push constants (particle.frag); flags bit 0 skips the fog.
struct PushConstants {
    std::int32_t texture;
    std::int32_t blendMode;
    std::int32_t flags;
};
constexpr std::int32_t kNoFog = 1;

// M2Material flags (docs/formats/m2.md), as CM2Model_InitParticleEmitters (0x00832EA0) turns them into the
// ribbon's draw bits.
constexpr std::uint16_t kUnfogged = 0x2, kNoDepthTest = 0x8, kNoDepthWrite = 0x10;

} // namespace

// The client samples colour, heights and slot only while their track is animated and keeps the setup
// value otherwise; sampling every time gives the same values, since an unanimated track is one key or none.
RibbonParams sampleRibbon(const formats::M2Ribbon& ribbon, const AnimTime& time,
                          std::span<const std::uint32_t> globalLoops, float modelAlpha) {
    RibbonParams p;
    p.color = sampleTrackOrFirstSequence(ribbon.color, time, globalLoops, p.color);
    // orig: 0x00828A00 scales the alpha by the model's alpha (+0x198) on every update.
    p.alpha = sampleTrackOrFirstSequence(ribbon.alpha, time, globalLoops, 1.0f) * modelAlpha;
    p.heightAbove = sampleTrackOrFirstSequence(ribbon.heightAbove, time, globalLoops, p.heightAbove);
    p.heightBelow = sampleTrackOrFirstSequence(ribbon.heightBelow, time, globalLoops, p.heightBelow);
    p.textureSlot = detail::sampleRibbonTrack(ribbon.textureSlot, time, globalLoops, std::uint16_t{0});
    p.visible = sampleTrackOrFirstSequence(ribbon.visible, time, globalLoops, std::uint8_t{1}) != 0;
    return p;
}

// ---- RibbonEmitterState -------------------------------------------------------------------

RibbonEmitterState::RibbonEmitterState(const formats::M2Ribbon& ribbon)
    // orig: CRibbonEmitter_Setup 0x009808A0: the rate is ceil()ed, the lifetime is at least 0.25 s
    // (0x00AA2D0C), and the ring holds ceil(lifetime * rate) + 2 edges (0x00A4040C). The gravity is set by
    // 0x0097F630 right after the setup.
    : m_rate(std::ceil(ribbon.edgesPerSecond)), m_lifetime(ribbon.edgeLifetime < 0.25f ? 0.25f : ribbon.edgeLifetime),
      m_gravity(ribbon.gravity),
      // The sheet cell size from the texture rect (0,0)-(1,1) and the record's rows/columns (+0x80/+0x82);
      // every ribbon in the 3.3.5a data is 1x1 (owtool m2 scan), a zero would divide by zero in the client.
      m_columns(std::max<std::uint16_t>(1, ribbon.tileColumns)),
      m_tile(1.0f / static_cast<float>(m_columns),
             1.0f / static_cast<float>(std::max<std::uint16_t>(1, ribbon.tileRows))),
      m_v1(m_tile.y) {
    const float edges = std::clamp(std::ceil(m_lifetime * m_rate) + 2.0f, 2.0f, kMaxCapacity);
    const auto capacity = static_cast<std::size_t>(edges);
    m_vertices.resize(capacity * 2);
    m_ages.assign(capacity, 0.0f);
}

std::size_t RibbonEmitterState::drawnEdges() const {
    // orig: CRibbonEmitter_Draw 0x00980B70 draws ((tail - head) mod capacity) * 2 + 2 indices from head * 2,
    // so the unadvanced tail edge (the current attachment) is the strip's last.
    return m_head == m_tail ? 0 : ((m_tail + capacity() - m_head) % capacity()) + 1;
}

void RibbonEmitterState::setVisible(bool visible) {
    m_flags = visible ? (m_flags | kVisible) : (m_flags & ~kVisible);
    if (!visible) {
        m_flags &= ~kPosed; // the next pose starts over: no streak from where it was hidden
    }
}

void RibbonEmitterState::setTextureSlot(std::uint16_t slot) {
    if (slot == m_slot) {
        return;
    }
    m_slot = slot;
    const auto column = static_cast<std::uint16_t>(slot % m_columns);
    const auto row = static_cast<std::uint16_t>(slot / m_columns);
    m_u0 = static_cast<float>(column) * m_tile.x;
    m_v0 = static_cast<float>(row) * m_tile.y;
    m_v1 = m_v0 + m_tile.y;
}

void RibbonEmitterState::pose(const glm::mat4& frame) {
    if ((m_flags & kVisible) == 0 || (m_flags & kEnabled) == 0) {
        return;
    }
    const glm::vec3 point(frame[3]);
    const glm::vec3 up(frame[1]);
    const glm::vec3 axis(frame[2]);
    if ((m_flags & kPosed) == 0) {
        m_prevPoint = point;
        m_prevUp = up;
        m_prevAxis = axis;
        m_fraction = 0.0f;
        m_flags |= kPosed;
    } else {
        m_prevPoint = m_curPoint;
        m_prevUp = m_curUp;
        m_prevAxis = m_curAxis;
    }
    m_curPoint = point;
    m_curUp = up;
    m_curAxis = axis;
}

void RibbonEmitterState::buildEdgeEndpoints() {
    const float distance = glm::length(m_prevPoint - m_curPoint);
    m_prevBelow = m_prevPoint - m_prevUp * m_heightBelow;
    m_curBelow = m_curPoint - m_curUp * m_heightBelow;
    m_prevAbove = m_prevPoint + m_prevUp * m_heightAbove;
    m_curAbove = m_curPoint + m_curUp * m_heightAbove;
    m_prevTangent = m_prevAxis * distance;
    m_curTangent = m_curAxis * distance;
}

void RibbonEmitterState::writeEdge(float age, float weight, bool advance) {
    // Weight 0 is the previous attachment, 1 the current one; the tangents bend the path between them.
    const float rest = 1.0f - weight;
    const auto blend = [&](const glm::vec3& prev, const glm::vec3& cur) {
        return (prev + m_prevTangent * weight) * rest + (cur - m_curTangent * rest) * weight;
    };
    m_vertices[m_tail * 2].position = blend(m_prevBelow, m_curBelow);
    m_vertices[(m_tail * 2) + 1].position = blend(m_prevAbove, m_curAbove);
    m_ages[m_tail] = age;
    if (advance) {
        m_tail = (m_tail + 1) % capacity();
    }
}

void RibbonEmitterState::step(float dt, bool writeEdges) {
    // The first update after the setup steps one edge (1/rate, plus 1e-4 at 0x009E8CD0); later ones the frame's dt.
    float step = dt;
    if ((m_flags & kStepped) == 0 && m_rate > 0.0f) {
        step = (1.0f / m_rate) + 1e-4f;
    }
    step = step >= 0.0f ? std::min(step, m_lifetime) : 0.0f;

    const std::size_t cap = capacity();
    while (m_head != m_tail && !(m_ages[m_head] + step <= m_lifetime)) {
        m_head = (m_head + 1) % cap;
    }

    if (writeEdges && (m_flags & kVisible) != 0 && (m_flags & kEnabled) != 0 && (m_flags & kPosed) != 0) {
        const float owed = (step * m_rate) + m_fraction;
        buildEdgeEndpoints();
        if (owed >= 1.0f) {
            // The edges passed since the last update, oldest first, at weights (k - fraction) / (owed - fraction).
            const auto count = static_cast<long>(std::floor(owed - 1.0f)) + 1;
            float k = 1.0f;
            for (long n = 0; n < count; ++n) {
                const float weight = (k - m_fraction) * (1.0f / (owed - m_fraction));
                m_vertices[m_tail * 2].color = m_color;
                m_vertices[(m_tail * 2) + 1].color = m_color;
                writeEdge(-(weight * step), weight, true);
                k += 1.0f;
            }
        }
        m_fraction = owed - std::floor(owed);
        writeEdge(0.0f, 1.0f, false);
        RibbonVertex& below = m_vertices[m_tail * 2];
        RibbonVertex& above = m_vertices[(m_tail * 2) + 1];
        below.uv = {m_u0, m_v0};
        above.uv = {m_u0, m_v1};
        below.color = m_color;
        above.color = m_color;
    }

    // Every live edge before the tail: gravity on z, age, and u along the texture over the lifetime.
    // (The client also folds the edges into a bounding box here; we do not cull ribbons by it.)
    for (std::size_t i = m_head; i != m_tail; i = (i + 1) % cap) {
        const float pull = ((m_ages[i] * 2.0f) + step) * m_gravity * step;
        RibbonVertex& below = m_vertices[i * 2];
        RibbonVertex& above = m_vertices[(i * 2) + 1];
        below.position.z += pull;
        above.position.z += pull;
        m_ages[i] += step;
        const float u = (m_ages[i] * m_tile.x * (1.0f / m_lifetime)) + m_u0;
        below.uv = {u, m_v0};
        above.uv = {u, m_v1};
    }
    m_flags = (m_flags & ~kDirty) | kStepped;
}

void RibbonEmitterState::update(const RibbonParams& params, const glm::mat4& frame, float dt) {
    // orig: the ribbon loop of CM2Model_RegisterLights 0x00828A00, in its order: colour and alpha
    // (0x0097FB60/0x0097FBA0), heights (0x0097F610/0x0097F620), slot (0x0097F5F0), visibility (0x0097F570),
    // pose (0x0097F940), update (0x00980090; EDX = "not visible").
    m_color = detail::colorByte(params.color.r) | (detail::colorByte(params.color.g) << 8) |
              (detail::colorByte(params.color.b) << 16) |
              (static_cast<std::uint32_t>(detail::colorByte(params.alpha)) << 24);
    m_heightAbove = params.heightAbove;
    m_heightBelow = params.heightBelow;
    setTextureSlot(params.textureSlot);
    setVisible(params.visible);
    pose(frame);
    step(dt, params.visible);
}

// ---- RibbonSystem -------------------------------------------------------------------------

struct RibbonSystem::Vertex { // particle.vert's input
    glm::vec3 position;       // camera-relative
    glm::vec2 uv;
    std::uint32_t color; // RGBA8
};

RibbonSystem::RibbonSystem(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms)
    : m_device(device), m_textures(textures), m_uniforms(uniforms) {}

RibbonSystem::~RibbonSystem() = default;

std::expected<std::unique_ptr<RibbonSystem>, std::string>
RibbonSystem::create(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms,
                     vk::Format colorFormat, vk::Format depthFormat) {
    auto system = std::unique_ptr<RibbonSystem>(new RibbonSystem(device, textures, uniforms));
    if (auto r = system->init(colorFormat, depthFormat); !r) {
        return std::unexpected(r.error());
    }
    return system;
}

std::expected<void, std::string> RibbonSystem::init(vk::Format colorFormat, vk::Format depthFormat) try {
    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        auto vertices = gx::Buffer::create(m_device, std::size_t{kMaxVertices} * sizeof(Vertex),
                                           vk::BufferUsageFlagBits::eVertexBuffer, true);
        if (!vertices) {
            return std::unexpected("ribbons: vertex buffer: " + vertices.error());
        }
        m_vertices.push_back(std::move(*vertices));
        auto indices = gx::Buffer::create(m_device, std::size_t{kMaxIndices} * sizeof(std::uint32_t),
                                          vk::BufferUsageFlagBits::eIndexBuffer, true);
        if (!indices) {
            return std::unexpected("ribbons: index buffer: " + indices.error());
        }
        m_indices.push_back(std::move(*indices));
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
            .format = vk::Format::eR32G32Sfloat,
            .offset = offsetof(Vertex, uv),
        },
        vk::VertexInputAttributeDescription{
            .location = 2,
            .binding = 0,
            .format = vk::Format::eR8G8B8A8Unorm,
            .offset = offsetof(Vertex, color),
        },
    };
    gx::MeshPipelineDesc desc{
        .vertexShader = kParticleVert,
        .fragmentShader = kParticleFrag,
        .bindings = bindings,
        .attributes = attributes,
        .layout = *m_layout,
        .colorFormat = colorFormat,
        .depthFormat = depthFormat,
        .blend = gx::BlendKind::Alpha,
        .dynamicDepth = true,
    };
    m_alpha = gx::createMeshPipeline(m_device.device(), desc);
    desc.blend = gx::BlendKind::Additive;
    m_additive = gx::createMeshPipeline(m_device.device(), desc);
    return {};
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("ribbons: {}", e.what()));
}

void RibbonSystem::update(std::uint64_t key, const formats::M2Model& model, std::span<const std::uint32_t> textures,
                          const AnimTime& time, std::span<const glm::mat4> bones, const glm::mat3& rotationScale,
                          const glm::dvec3& position, float modelAlpha, float dt) {
    auto& inst = m_instances[key];
    if (inst.model != &model || inst.emitters.size() != model.ribbons.size()) {
        inst = Instance{.model = &model, .origin = position, .emitters = {}, .lastFrame = 0};
        inst.emitters.reserve(model.ribbons.size());
        for (std::size_t i = 0; i < model.ribbons.size(); ++i) {
            const auto& r = model.ribbons[i];
            // Draw: one pass per texture with material i (0x00832EA0); every ribbon in the data has one of each.
            const formats::M2Material material = !r.materials.empty() && r.materials[0] < model.materials.size()
                                                     ? model.materials[r.materials[0]]
                                                     : formats::M2Material{};
            inst.emitters.push_back({
                .state = RibbonEmitterState(r),
                .texture = i < textures.size() ? textures[i] : 0,
                .materialFlags = material.flags,
                .blendMode = static_cast<std::uint8_t>(material.blendMode),
            });
        }
    }
    inst.lastFrame = m_frame;
    // The client keeps the edges in world space (model +0x10 bit 0x8000, the model has a world frame); we
    // keep them relative to the instance's first position, for float precision.
    glm::mat4 toOrigin(rotationScale);
    toOrigin[3] = glm::vec4(glm::vec3(position - inst.origin), 1.0f);
    for (std::size_t i = 0; i < model.ribbons.size(); ++i) {
        const auto& r = model.ribbons[i];
        const glm::mat4 bone = r.bone < bones.size() ? bones[r.bone] : glm::mat4(1.0f);
        const glm::mat4 frame =
            toOrigin * bone * glm::translate(glm::mat4(1.0f), glm::vec3(r.position[0], r.position[1], r.position[2]));
        inst.emitters[i].state.update(sampleRibbon(r, time, model.globalLoops, modelAlpha), frame, dt);
    }
}

void RibbonSystem::writeEmitter(const DrawItem& item, const glm::vec3& originToCamera, std::span<Vertex> vertices,
                                std::span<std::uint32_t> indices) {
    const Emitter& em = item.instance->emitters[item.emitter];
    const RibbonEmitterState& s = em.state;
    const auto edges = static_cast<std::uint32_t>(s.drawnEdges());
    if (m_vertexCount + (edges * 2) > kMaxVertices || m_indexCount + ((edges - 1) * 6) > kMaxIndices) {
        return; // the frame's buffers are full
    }
    const std::uint32_t base = m_vertexCount;
    const auto ring = s.vertices();
    for (std::uint32_t k = 0; k < edges; ++k) {
        const std::size_t edge = (s.head() + k) % s.capacity();
        for (std::size_t v = 0; v < 2; ++v) {
            const RibbonVertex& src = ring[(edge * 2) + v];
            vertices[base + (k * 2) + v] = {
                .position = src.position + originToCamera,
                .uv = src.uv,
                .color = src.color,
            };
        }
    }
    // The client's triangle strip over 2*head.., as a list: (a, a+1, a+2) and (a+1, a+3, a+2) per edge pair.
    Batch batch{
        .firstIndex = m_indexCount,
        .texture = em.texture,
        .materialFlags = em.materialFlags,
        .blendMode = em.blendMode,
    };
    for (std::uint32_t k = 0; k + 1 < edges; ++k) {
        const std::uint32_t a = base + (k * 2);
        const std::array quad{a, a + 1, a + 2, a + 1, a + 3, a + 2};
        std::ranges::copy(quad, indices.begin() + m_indexCount);
        m_indexCount += 6;
    }
    m_vertexCount += edges * 2;
    batch.indexCount = m_indexCount - batch.firstIndex;
    m_batches.push_back(batch);
}

void RibbonSystem::prepare(const gx::FrameContext& frame, const Camera& camera) {
    std::erase_if(m_instances, [&](const auto& kv) { return kv.second.lastFrame + kForgetAfterFrames < m_frame; });
    m_batches.clear();
    m_drawOrder.clear();
    m_vertexCount = 0;
    m_indexCount = 0;
    for (const auto& [key, inst] : m_instances) {
        if (inst.lastFrame != m_frame) {
            continue; // not visible this frame
        }
        const glm::vec3 originToCamera(inst.origin - camera.position);
        for (std::size_t i = 0; i < inst.emitters.size(); ++i) {
            const auto& s = inst.emitters[i].state;
            if (s.drawnEdges() < 2) {
                continue;
            }
            const glm::vec3 at = originToCamera + s.vertices()[s.tail() * 2].position;
            m_drawOrder.push_back({.instance = &inst, .emitter = i, .distanceSquared = glm::dot(at, at)});
        }
    }
    std::ranges::sort(m_drawOrder, std::greater{}, &DrawItem::distanceSquared); // far to near
    const auto vertices = m_vertices[frame.frameSlot].mappedAs<Vertex>();
    const auto indices = m_indices[frame.frameSlot].mappedAs<std::uint32_t>();
    for (const auto& item : m_drawOrder) {
        writeEmitter(item, glm::vec3(item.instance->origin - camera.position), vertices, indices);
    }
    ++m_frame;
}

void RibbonSystem::draw(const gx::FrameContext& frame) const {
    if (m_batches.empty()) {
        return;
    }
    const auto& cmd = frame.cmd;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    cmd.bindVertexBuffers(0, {m_vertices[frame.frameSlot].handle()}, {0});
    cmd.bindIndexBuffer(m_indices[frame.frameSlot].handle(), 0, vk::IndexType::eUint32);
    const vk::Pipeline* bound = nullptr;
    for (const auto& b : m_batches) {
        // orig: CRibbonEmitter_Draw 0x00980B70 per material: depth test (GX state 0xD), depth write (0xF),
        // culling (0x11), blend (6), fog, lighting. Not applied: culling (every ribbon material in the data is
        // two-sided, owtool m2 scan) and lighting (57 ribbons are lit; the vertices carry no normal). Blend
        // modes 3/4 are additive, the rest (2, and 6 mod2x for 12 ribbons) alpha, as for M2 batches.
        const vk::Pipeline* want = (b.blendMode == 3 || b.blendMode == 4) ? &*m_additive : &*m_alpha;
        if (want != bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *want);
            bound = want;
        }
        const bool depthTest = (b.materialFlags & kNoDepthTest) == 0;
        cmd.setDepthTestEnable(depthTest ? vk::True : vk::False);
        cmd.setDepthWriteEnable(depthTest && (b.materialFlags & kNoDepthWrite) == 0 ? vk::True : vk::False);
        const PushConstants pc{
            .texture = static_cast<std::int32_t>(b.texture),
            .blendMode = b.blendMode,
            .flags = (b.materialFlags & kUnfogged) != 0 ? kNoFog : 0,
        };
        cmd.pushConstants<PushConstants>(*m_layout, vk::ShaderStageFlagBits::eFragment, 0, pc);
        cmd.drawIndexed(b.indexCount, 1, b.firstIndex, 0, 0);
    }
}

} // namespace ow::world
