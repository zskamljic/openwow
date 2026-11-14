#include "ow/world/particles.hpp"

#include "ow/core/log.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/world.hpp"

#include "shaders/particle_frag.hpp"
#include "shaders/particle_vert.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <numbers>

namespace ow::world {
namespace {

// File flags (docs/re/particles.md "Flags").
constexpr std::uint32_t kSortParticles = 0x2;
constexpr std::uint32_t kModelSpace = 0x10;
constexpr std::uint32_t kScaleWithModel = 0x20; // runtime 0x400: size x model scale [0x1EC]
constexpr std::uint32_t kSphereUp = 0x100;      // sphere emitters only
constexpr std::uint32_t kRandomSpinDir = 0x200; // runtime 0x10000
constexpr std::uint32_t kTailToAge = 0x400;     // runtime 0x20000: the tail no longer than the particle's age
constexpr std::uint32_t kFlatQuad = 0x1000;     // runtime 0x4000: head quads in particle space's XY plane
constexpr std::uint32_t kNoEmission = 0x8000;
constexpr std::uint32_t kRandomCell = 0x10000;
constexpr std::uint32_t kHead = 0x20000;
constexpr std::uint32_t kTail = 0x40000;
constexpr std::uint32_t kSeparateScale = 0x80000;

constexpr std::uint8_t kPlane = 1, kSphere = 2;
constexpr float kMinLife = 1e-4f;
constexpr float kMinScale = 1e-4f;         // orig: 0x009E8CD0
constexpr float kAngleEpsilon = 0x1p-22f;  // orig: 0x009EA27C
constexpr std::uint32_t kMaxQuads = 65536; // per frame
constexpr std::uint64_t kForgetAfterFrames = 600;

struct PushConstants {
    std::int32_t texture;
    std::int32_t blendMode;
};

// Piecewise linear over the particle's life; one key is a constant (orig: 0x009794F0 & co.).
template <typename T> T sampleCurve(const formats::M2LifeCurve<T>& c, float t, T fallback) {
    if (c.values.empty()) {
        return fallback;
    }
    if (c.values.size() == 1 || t <= c.times.front()) {
        return c.values.front();
    }
    if (t >= c.times.back()) {
        return c.values.back();
    }
    const auto next = static_cast<std::size_t>(std::ranges::upper_bound(c.times, t) - c.times.begin());
    const std::size_t prev = next - 1;
    const float span = c.times[next] - c.times[prev];
    const float f = span > 0.0f ? (t - c.times[prev]) / span : 0.0f;
    if constexpr (std::is_same_v<T, formats::M2Vec3>) {
        return {
            c.values[prev][0] + (c.values[next][0] - c.values[prev][0]) * f,
            c.values[prev][1] + (c.values[next][1] - c.values[prev][1]) * f,
            c.values[prev][2] + (c.values[next][2] - c.values[prev][2]) * f,
        };
    } else if constexpr (std::is_same_v<T, formats::M2Vec2>) {
        return {
            c.values[prev][0] + (c.values[next][0] - c.values[prev][0]) * f,
            c.values[prev][1] + (c.values[next][1] - c.values[prev][1]) * f,
        };
    } else if constexpr (std::is_same_v<T, std::uint16_t>) {
        return static_cast<std::uint16_t>(
            std::lround(c.values[prev] + (static_cast<float>(c.values[next]) - c.values[prev]) * f));
    } else {
        return c.values[prev] + (c.values[next] - c.values[prev]) * f;
    }
}

// The client's 128-entry twinkle table (0x00DCE690) is random; any fixed random table behaves alike.
float twinkleTable(std::uint32_t index) {
    ParticleEmitterState::Random r{0x9E3779B9u ^ (index * 0x85EBCA6Bu)};
    return r.rand01();
}

} // namespace

namespace detail {

std::uint32_t packColor(const glm::vec4& c) {
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return byte(c.r) | byte(c.g) << 8 | byte(c.b) << 16 | byte(c.a) << 24;
}

QuadAxes headAxes(std::uint32_t fileFlags, bool modelSpace, const glm::mat4& toOrigin, float modelScale,
                  const glm::vec3& cameraRight, const glm::vec3& cameraUp) {
    if ((fileFlags & kFlatQuad) == 0) {
        return {.right = cameraRight, .up = cameraUp};
    }
    if (!modelSpace) {
        return {.right = {1.0f, 0.0f, 0.0f}, .up = {0.0f, 1.0f, 0.0f}};
    }
    // The client divides by the model scale only when it is not near zero (0x0097A390).
    const float unscale = std::abs(modelScale) >= kAngleEpsilon ? 1.0f / modelScale : 1.0f;
    return {.right = glm::vec3(toOrigin[0]) * unscale, .up = glm::vec3(toOrigin[1]) * unscale};
}

} // namespace detail

std::uint32_t ParticleEmitterState::Random::next() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

float ParticleEmitterState::Random::rand01() { return std::bit_cast<float>((next() & 0x7FFFFFu) | 0x3F800000u) - 1.0f; }

float ParticleEmitterState::Random::randSigned() {
    const std::uint32_t r = next();
    const auto f = std::bit_cast<float>((r & 0x7FFFFFu) | 0x3F800000u);
    return (r & 0x80000000u) != 0 ? 1.0f - f : f - 1.0f;
}

namespace {
// An emitter track with keys for fewer sequences than the one playing reads its first sequence's: many models key
// their emitters for sequence 0 only (the imp's flames, Creature\Imp\Imp.m2, keyed for its Walk only, burn in its
// Stand in the original's character screen). orig: the emitter update 0x008309C0 copies a parameter from the
// animated values only for a track with more than one sequence (or one, under a condition on the model's +0x90 not
// read yet); otherwise the emitter keeps the value it has. openwow takes the first sequence's value instead of
// keeping one: the same while that is the only keyed sequence, which is the case seen.
template <typename T, typename R>
R sampleEmitterTrack(const formats::M2Track<T>& track, AnimTime t, std::span<const std::uint32_t> loops, R fallback) {
    if (track.globalSequence < 0 && t.sequence >= track.sequences.size() && !track.sequences.empty()) {
        t.sequence = 0;
    }
    return sampleTrack(track, t, loops, fallback);
}
} // namespace

EmitterParams sampleEmitter(const formats::M2ParticleEmitter& e, const AnimTime& t,
                            std::span<const std::uint32_t> loops) {
    EmitterParams p;
    p.speed = sampleEmitterTrack(e.speed, t, loops, 0.0f);
    p.speedVariation = sampleEmitterTrack(e.speedVariation, t, loops, 0.0f);
    p.verticalRange = sampleEmitterTrack(e.verticalRange, t, loops, 0.0f);
    p.horizontalRange = sampleEmitterTrack(e.horizontalRange, t, loops, 0.0f);
    p.gravity = sampleEmitterTrack(e.gravity, t, loops, 0.0f);
    p.lifespan = sampleEmitterTrack(e.lifespan, t, loops, 1.0f);
    p.rate = sampleEmitterTrack(e.emissionRate, t, loops, 0.0f);
    p.areaLength = sampleEmitterTrack(e.areaLength, t, loops, 0.0f);
    p.areaWidth = sampleEmitterTrack(e.areaWidth, t, loops, 0.0f);
    p.zSource = sampleEmitterTrack(e.zSource, t, loops, 0.0f);
    p.enabled = sampleEmitterTrack(e.enabled, t, loops, std::uint8_t{1}) != 0;
    return p;
}

// orig: plane 0x009815C0, sphere 0x00981950 (docs/re/particles.md "Spawning").
Particle ParticleEmitterState::spawn(const formats::M2ParticleEmitter& e, const EmitterParams& params,
                                     const glm::mat4& emitterToSpace, float dt) {
    Particle p;
    p.age = m_random.rand01() * dt; // spread over the step
    p.seed = static_cast<std::uint16_t>(m_random.next());
    p.life = std::max(kMinLife, params.lifespan + m_random.randSigned() * e.lifespanVariation);
    const float speed = params.speed * (1.0f + m_random.randSigned() * params.speedVariation);
    glm::vec3 dir{0.0f, 0.0f, 1.0f};
    if (e.emitterType == kSphere) {
        const float r = params.areaLength + m_random.rand01() * (params.areaWidth - params.areaLength);
        const float lat = m_random.randSigned() * params.verticalRange;
        const float lon = m_random.randSigned() * params.horizontalRange;
        const glm::vec3 out(std::cos(lon) * std::cos(lat), std::sin(lon) * std::cos(lat), std::sin(lat));
        p.position = out * r;
        dir = (e.flags & kSphereUp) != 0 ? glm::vec3(0.0f, 0.0f, 1.0f) : out;
    } else {
        if (e.emitterType != kPlane && !e.splinePoints.empty()) { // spline: a random point on the curve
            const auto& pts = e.splinePoints;
            const float f = m_random.rand01() * static_cast<float>(pts.size() - 1);
            const auto i = std::min(static_cast<std::size_t>(f), pts.size() - 1);
            const auto j = std::min(i + 1, pts.size() - 1);
            const float k = f - static_cast<float>(i);
            p.position =
                glm::mix(glm::vec3(pts[i][0], pts[i][1], pts[i][2]), glm::vec3(pts[j][0], pts[j][1], pts[j][2]), k);
        } else {
            p.position = {m_random.randSigned() * params.areaLength * 0.5f,
                          m_random.randSigned() * params.areaWidth * 0.5f, 0.0f};
        }
        const float polar = m_random.randSigned() * params.verticalRange;
        const float azimuth = m_random.randSigned() * params.horizontalRange;
        dir = {std::cos(azimuth) * std::sin(polar), std::sin(azimuth) * std::sin(polar), std::cos(polar)};
    }
    if (params.zSource != 0.0f) {
        const glm::vec3 away = p.position - glm::vec3(0.0f, 0.0f, params.zSource);
        if (glm::dot(away, away) > 1e-12f) {
            dir = glm::normalize(away);
        }
    }
    p.velocity = dir * speed;
    if (!m_modelSpace) {
        p.position = glm::vec3(emitterToSpace * glm::vec4(p.position, 1.0f));
        p.velocity = glm::mat3(emitterToSpace) * p.velocity;
    }
    return p;
}

// orig: 0x0097DD20 (one sub-step): emit, then age and move every particle.
void ParticleEmitterState::step(const formats::M2ParticleEmitter& e, const EmitterParams& params,
                                const glm::mat4& emitterToSpace, float dt, float rateFactor) {
    if (params.enabled && (e.flags & kNoEmission) == 0) {
        const float rate = (params.rate + m_random.randSigned() * e.emissionRateVariation) * rateFactor;
        m_accumulator += rate * dt;
        auto n = static_cast<long>(std::nearbyint(m_accumulator + 0.5f));
        n = std::clamp(n, 0L, static_cast<long>(kMaxParticles - m_particles.size()));
        for (long i = 0; i < n; ++i) {
            m_particles.push_back(spawn(e, params, emitterToSpace, dt));
        }
        m_accumulator -= static_cast<float>(n);
        m_accumulator = std::max(m_accumulator, -1.0f); // a full emitter would otherwise owe forever
    }
    // orig: 0x00979BB0 (physics), removal by swapping in the last particle.
    for (std::size_t i = 0; i < m_particles.size();) {
        auto& p = m_particles[i];
        p.age += dt;
        if (p.age >= p.life) {
            p = m_particles.back();
            m_particles.pop_back();
            continue;
        }
        if (p.age < e.windTime) {
            p.velocity += glm::vec3(e.wind[0], e.wind[1], e.wind[2]) * dt;
        }
        p.position += p.velocity * dt;
        p.position.z -= 0.5f * params.gravity * dt * dt;
        p.velocity.z -= params.gravity * dt;
        if (e.drag != 0.0f) {
            p.velocity -= p.velocity * std::min(dt * e.drag, 1.0f);
        }
        ++i;
    }
}

// orig: 0x0097ACB0 (sub-steps of at most 0.1 s) and 0x0097D8C0 (the rate).
void ParticleEmitterState::update(const formats::M2ParticleEmitter& e, const EmitterParams& params,
                                  const glm::mat4& emitterToSpace, float dt, float cameraDistance) {
    m_modelSpace = (e.flags & kModelSpace) != 0;
    const float rateFactor = std::clamp(1.0f - (cameraDistance - 50.0f) * 0.02f, 0.25f, 1.0f);
    while (dt > 0.0f) {
        const float s = std::min(dt, kMaxStep);
        step(e, params, emitterToSpace, s, rateFactor);
        dt -= s;
    }
}

// orig: 0x00979E90 (life curves, size variation), 0x0097BE80 (twinkle), 0x0097A130 (spin).
ParticleLook particleLook(const formats::M2ParticleEmitter& e, const Particle& p, float modelScale) {
    ParticleLook look;
    const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
    ParticleEmitterState::Random r{0x2545F491u ^ (std::uint32_t{p.seed} * 0x9E3779B1u)};
    const auto rgb = sampleCurve(e.color, t, formats::M2Vec3{255.0f, 255.0f, 255.0f});
    look.color = {rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, sampleCurve(e.alpha, t, 1.0f)};
    const auto size = sampleCurve(e.scale, t, formats::M2Vec2{1.0f, 1.0f});
    if ((e.flags & kSeparateScale) != 0) {
        const float sx = std::max(kMinScale, 1.0f + r.randSigned() * e.scaleVariation[0]);
        const float sy = std::max(kMinScale, 1.0f + r.randSigned() * e.scaleVariation[1]);
        look.size = {size[0] * sx, size[1] * sy};
    } else {
        const float s = std::max(kMinScale, 1.0f + r.randSigned() * e.scaleVariation[0]);
        look.size = {size[0] * s, size[1] * s};
    }
    if ((e.flags & kScaleWithModel) != 0) {
        look.size *= modelScale;
    }
    if (e.twinklePercent < 1.0f || e.twinkleScale[0] != e.twinkleScale[1]) {
        const auto index = (p.seed + static_cast<std::uint32_t>(std::lround(e.twinkleSpeed * p.age))) & 127u;
        const float v = twinkleTable(index);
        if (e.twinklePercent < 1.0f && e.twinklePercent < v) {
            look.visible = false;
        }
        look.size *= e.twinkleScale[0] + v * (e.twinkleScale[1] - e.twinkleScale[0]);
    }
    const std::uint32_t cells = std::uint32_t{e.tileRows} * e.tileColumns;
    if (!e.headCell.values.empty()) {
        look.headCell = sampleCurve(e.headCell, t, std::uint16_t{0});
    } else if ((e.flags & kRandomCell) != 0 && cells > 1) {
        look.headCell = static_cast<std::uint16_t>(r.next() % cells);
    }
    look.tailCell = sampleCurve(e.tailCell, t, std::uint16_t{0});
    const float base = e.baseSpin + r.randSigned() * e.baseSpinVariation;
    const float spin = e.spin + r.randSigned() * e.spinVariation;
    look.spin = base + spin * p.age;
    if ((e.flags & kRandomSpinDir) != 0 && (p.seed & 1u) != 0) {
        look.spin = -look.spin;
    }
    return look;
}

// ---- ParticleSystem -----------------------------------------------------------------------

struct ParticleSystem::Vertex {
    glm::vec3 position; // camera-relative
    glm::vec2 uv;
    std::uint32_t color; // RGBA8
};

ParticleSystem::ParticleSystem(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms)
    : m_device(device), m_textures(textures), m_uniforms(uniforms) {}

ParticleSystem::~ParticleSystem() = default;

std::expected<std::unique_ptr<ParticleSystem>, std::string>
ParticleSystem::create(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms,
                       vk::Format colorFormat, vk::Format depthFormat) {
    auto system = std::unique_ptr<ParticleSystem>(new ParticleSystem(device, textures, uniforms));
    if (auto r = system->init(colorFormat, depthFormat); !r) {
        return std::unexpected(r.error());
    }
    return system;
}

std::expected<void, std::string> ParticleSystem::init(vk::Format colorFormat, vk::Format depthFormat) try {
    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        auto buffer = gx::Buffer::create(m_device, std::size_t{kMaxQuads} * 4 * sizeof(Vertex),
                                         vk::BufferUsageFlagBits::eVertexBuffer, true);
        if (!buffer) {
            return std::unexpected("particles: vertex buffer: " + buffer.error());
        }
        m_vertices.push_back(std::move(*buffer));
    }
    auto indices = gx::Buffer::create(m_device, std::size_t{kMaxQuads} * 6 * sizeof(std::uint32_t),
                                      vk::BufferUsageFlagBits::eIndexBuffer, true);
    if (!indices) {
        return std::unexpected("particles: index buffer: " + indices.error());
    }
    m_indices = std::move(*indices);
    const auto idx = m_indices.mappedAs<std::uint32_t>();
    for (std::uint32_t q = 0; q < kMaxQuads; ++q) {
        const std::uint32_t v = q * 4;
        const std::array<std::uint32_t, 6> quad{v, v + 1, v + 2, v, v + 2, v + 3};
        std::ranges::copy(quad, idx.begin() + (static_cast<std::ptrdiff_t>(q) * 6));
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
    };
    m_alpha = gx::createMeshPipeline(m_device.device(), desc);
    desc.blend = gx::BlendKind::Additive;
    m_additive = gx::createMeshPipeline(m_device.device(), desc);
    return {};
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("particles: {}", e.what()));
}

void ParticleSystem::update(std::uint64_t key, const formats::M2Model& model, std::span<const std::uint32_t> textures,
                            const AnimTime& time, std::span<const glm::mat4> bones, const glm::mat3& rotationScale,
                            const glm::dvec3& position, const Camera& camera, float dt) {
    auto& inst = m_instances[key];
    if (inst.model != &model || inst.emitters.size() != model.particleEmitters.size()) {
        inst = Instance{.model = &model, .origin = position, .emitters = {}, .lastFrame = 0};
        for (std::size_t i = 0; i < model.particleEmitters.size(); ++i) {
            inst.emitters.push_back(
                {.state = ParticleEmitterState(static_cast<std::uint32_t>(key * 2654435761u + i * 40503u))});
        }
    }
    inst.lastFrame = m_frame;
    glm::mat4 toOrigin(rotationScale);
    toOrigin[3] = glm::vec4(glm::vec3(position - inst.origin), 1.0f);
    for (std::size_t i = 0; i < model.particleEmitters.size(); ++i) {
        const auto& e = model.particleEmitters[i];
        auto& em = inst.emitters[i];
        const glm::mat4 bone = e.bone < bones.size() ? bones[e.bone] : glm::mat4(1.0f);
        em.toOrigin =
            toOrigin * bone * glm::translate(glm::mat4(1.0f), glm::vec3(e.position[0], e.position[1], e.position[2]));
        em.texture = i < textures.size() ? textures[i] : 0;
        em.modelScale = glm::length(rotationScale[0]);
        const glm::dvec3 world = inst.origin + glm::dvec3(glm::vec3(em.toOrigin[3]));
        const auto distance = static_cast<float>(glm::length(world - camera.position));
        em.state.update(e, sampleEmitter(e, time, model.globalLoops), em.toOrigin, dt, distance);
    }
}

void ParticleSystem::sortEmitters(const Camera& camera) {
    // Far to near, so overlapping clouds blend roughly in order.
    m_drawOrder.clear();
    for (const auto& [key, inst] : m_instances) {
        if (inst.lastFrame != m_frame) {
            continue; // not visible this frame
        }
        for (std::size_t i = 0; i < inst.emitters.size(); ++i) {
            if (inst.emitters[i].state.particles().empty()) {
                continue;
            }
            const glm::vec3 at = glm::vec3(inst.origin - camera.position) + glm::vec3(inst.emitters[i].toOrigin[3]);
            m_drawOrder.push_back({.instance = &inst, .emitter = i, .distanceSquared = glm::dot(at, at)});
        }
    }
    std::ranges::sort(m_drawOrder, std::greater{}, &DrawItem::distanceSquared);
}

namespace {

// One quad's four vertices: the corners, the texture cell's corners on a columns x rows sheet, the colour.
template <typename Vertex>
void writeQuad(std::span<Vertex> quad, const std::array<glm::vec3, 4>& corners, std::uint16_t cell,
               std::uint16_t columns, std::uint16_t rows, std::uint32_t color) {
    static constexpr std::array<glm::vec2, 4> kUv{
        glm::vec2(0, 1),
        glm::vec2(1, 1),
        glm::vec2(1, 0),
        glm::vec2(0, 0),
    };
    const int column = cell % columns;
    const int row = cell / columns;
    const glm::vec2 at(static_cast<float>(column), static_cast<float>(row));
    for (std::size_t k = 0; k < 4; ++k) {
        quad[k] = {
            .position = corners[k],
            .uv = (at + kUv[k]) / glm::vec2(columns, rows),
            .color = color,
        };
    }
}

} // namespace

void ParticleSystem::writeEmitter(const DrawItem& item, const Camera& camera, std::span<Vertex> vertices) {
    const auto& e = item.instance->model->particleEmitters[item.emitter];
    const auto& em = item.instance->emitters[item.emitter];
    if ((e.flags & (kHead | kTail)) == 0) {
        return; // the client draws neither quad
    }
    const glm::vec3 cameraRight = camera.right();
    const auto [right, up] = detail::headAxes(e.flags, em.state.modelSpace(), em.toOrigin, em.modelScale, cameraRight,
                                              glm::cross(cameraRight, camera.forward()));
    const glm::vec3 originToCamera = glm::vec3(item.instance->origin - camera.position);
    const auto toCamera = [&](const glm::vec3& p) {
        return originToCamera + (em.state.modelSpace() ? glm::vec3(em.toOrigin * glm::vec4(p, 1.0f)) : p);
    };
    const auto velocityWorld = [&](const glm::vec3& v) {
        return em.state.modelSpace() ? glm::mat3(em.toOrigin) * v : v;
    };
    m_particleOrder.clear();
    for (const auto& p : em.state.particles()) {
        m_particleOrder.push_back(&p);
    }
    if ((e.flags & kSortParticles) != 0) {
        std::ranges::sort(m_particleOrder, std::greater{}, [&](const Particle* p) {
            const glm::vec3 c = toCamera(p->position);
            return glm::dot(c, c);
        });
    }
    const auto columns = std::max<std::uint16_t>(1, e.tileColumns);
    const auto rows = std::max<std::uint16_t>(1, e.tileRows);
    Batch batch{.firstIndex = m_quadCount * 6, .texture = em.texture, .blendMode = e.blendMode};
    for (const Particle* p : m_particleOrder) {
        const auto look = particleLook(e, *p, em.modelScale);
        if (!look.visible || look.color.a <= 0.0f) {
            continue;
        }
        const glm::vec3 centre = toCamera(p->position);
        const std::uint32_t color = detail::packColor(look.color);
        const auto emit = [&](const std::array<glm::vec3, 4>& corners, std::uint16_t cell) {
            if (m_quadCount < kMaxQuads) {
                writeQuad(vertices.subspan(std::size_t{m_quadCount} * 4, 4), corners, cell, columns, rows, color);
                ++m_quadCount;
            }
        };
        if ((e.flags & kHead) != 0) {
            const float c = std::cos(look.spin);
            const float s = std::sin(look.spin);
            const glm::vec3 ax = (right * c + up * s) * look.size.x;
            const glm::vec3 ay = (up * c - right * s) * look.size.y;
            emit({centre - ax - ay, centre + ax - ay, centre + ax + ay, centre - ax + ay}, look.headCell);
        }
        if ((e.flags & kTail) != 0) {
            // A young particle's tail: the client clamps the length to the age with runtime 0x20000
            // (0x0097BE80), so it never reaches back past where the particle was born.
            const float length = (e.flags & kTailToAge) != 0 ? std::min(e.tailLength, p->age) : e.tailLength;
            const glm::vec3 end = centre - velocityWorld(p->velocity) * length;
            glm::vec3 side = glm::cross(end - centre, centre);
            if (const float len = glm::length(side); len > 1e-6f) {
                side *= look.size.x / len;
                emit({centre - side, centre + side, end + side, end - side}, look.tailCell);
            }
        }
    }
    batch.indexCount = m_quadCount * 6 - batch.firstIndex;
    if (batch.indexCount > 0) {
        m_batches.push_back(batch);
    }
}

void ParticleSystem::prepare(const gx::FrameContext& frame, const Camera& camera) {
    std::erase_if(m_instances, [&](const auto& kv) { return kv.second.lastFrame + kForgetAfterFrames < m_frame; });
    m_batches.clear();
    m_quadCount = 0;
    sortEmitters(camera);
    const auto vertices = m_vertices[frame.frameSlot].mappedAs<Vertex>();
    for (const auto& item : m_drawOrder) {
        writeEmitter(item, camera, vertices);
    }
    ++m_frame;
}

void ParticleSystem::draw(const gx::FrameContext& frame) const {
    if (m_batches.empty()) {
        return;
    }
    const auto& cmd = frame.cmd;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    cmd.bindVertexBuffers(0, {m_vertices[frame.frameSlot].handle()}, {0});
    cmd.bindIndexBuffer(m_indices.handle(), 0, vk::IndexType::eUint32);
    const vk::Pipeline* bound = nullptr;
    for (const auto& b : m_batches) {
        // Blend modes 3 (no-alpha add) and 4 (add) are additive; mod/mod2x (5, 6, three emitters
        // in the whole client) are drawn as alpha for now.
        const vk::Pipeline* want = (b.blendMode == 3 || b.blendMode == 4) ? &*m_additive : &*m_alpha;
        if (want != bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *want);
            bound = want;
        }
        const PushConstants pc{.texture = static_cast<std::int32_t>(b.texture), .blendMode = b.blendMode};
        cmd.pushConstants<PushConstants>(*m_layout, vk::ShaderStageFlagBits::eFragment, 0, pc);
        cmd.drawIndexed(b.indexCount, 1, b.firstIndex, 0, 0);
    }
}

} // namespace ow::world
