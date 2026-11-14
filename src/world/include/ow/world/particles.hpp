#pragma once

// M2 particle emitters, simulated on the CPU the way the original's CParticleEmitter2 does it
// (docs/re/particles.md), and drawn as camera-facing quads.
//   ParticleEmitterState  one emitter's particles: emission, spawning, ageing, physics.
//   ParticleSystem        the emitters of every visible model instance; builds and draws the quads.

#include "ow/formats/m2.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/m2_animation.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ow::world {

class FrameUniforms;
class TextureCache;

// An emitter's animated values at one moment (its tracks sampled at the model's animation time).
struct EmitterParams {
    float speed = 0, speedVariation = 0, verticalRange = 0, horizontalRange = 0, gravity = 0, lifespan = 1;
    float rate = 0, areaLength = 0, areaWidth = 0, zSource = 0;
    bool enabled = true;
};
EmitterParams sampleEmitter(const formats::M2ParticleEmitter& emitter, const AnimTime& t,
                            std::span<const std::uint32_t> globalLoops);

// Pure helpers of the particle renderer, which the tests call without a GPU (T-0175).
namespace detail {

// A particle colour as a u32: each channel rounded and clamped to a byte, r lowest. The shader
// reads the per-instance attribute as the same R32G32B32A32Uint value.
std::uint32_t packColor(const glm::vec4& c);

// The two axes a head quad spans, half-size and spin not applied. Normally the camera's right and up (a
// billboard); with file flag 0x1000 (runtime 0x4000) the X and Y axes of the particle space instead, so
// the quad lies in that plane: for a model-space emitter `toOrigin`'s with the instance scale divided out,
// else the world's (orig: 0x0097A390 copies rows 0..1 of particle space -> view to 0x00B2D590,
// CParticleEmitter2_BuildQuads @ 0x0097BE80 uses them; docs/re/particles.md "Drawing").
struct QuadAxes {
    glm::vec3 right, up;
};
QuadAxes headAxes(std::uint32_t fileFlags, bool modelSpace, const glm::mat4& toOrigin, float modelScale,
                  const glm::vec3& cameraRight, const glm::vec3& cameraUp);

} // namespace detail

struct Particle {
    glm::vec3 position{0.0f}, velocity{0.0f}; // in the emitter's particle space (see ParticleEmitterState)
    float age = 0, life = 1;                  // seconds
    std::uint16_t seed = 0;                   // drives the per-particle variations (size, spin, cells)
};

// One emitter's particles. They live in "particle space": the world relative to an origin chosen by
// the caller, or, for emitters with file flag 0x10, the emitter's own space (they move with it).
class ParticleEmitterState {
public:
    static constexpr std::size_t kMaxParticles = 1024;
    static constexpr float kMaxStep = 0.1f; // orig: 0x009E3004, sub-step length in seconds

    explicit ParticleEmitterState(std::uint32_t seed = 1) : m_random((seed != 0) ? seed : 1) {}

    // Advances by `dt` seconds. `emitterToSpace` takes the emitter's local frame (bone x offset) to
    // particle space; it is ignored for model-space emitters. `cameraDistance` thins out distant
    // emitters as the original does (50 to 87.5 yards: full rate down to a quarter).
    void update(const formats::M2ParticleEmitter& emitter, const EmitterParams& params, const glm::mat4& emitterToSpace,
                float dt, float cameraDistance);

    [[nodiscard]] std::span<const Particle> particles() const { return m_particles; }
    [[nodiscard]] bool modelSpace() const { return m_modelSpace; }

    // Random helpers shared with the vertex builder (same generator as the client: a 23-bit
    // mantissa in [1, 2)): rand01 in [0, 1), randSigned in (-1, 1).
    struct Random {
        std::uint32_t state;
        std::uint32_t next();
        float rand01();
        float randSigned();
    };

private:
    void step(const formats::M2ParticleEmitter& emitter, const EmitterParams& params, const glm::mat4& emitterToSpace,
              float dt, float rate);
    Particle spawn(const formats::M2ParticleEmitter& emitter, const EmitterParams& params,
                   const glm::mat4& emitterToSpace, float dt);

    Random m_random;
    std::vector<Particle> m_particles;
    float m_accumulator = 0.0f;
    bool m_modelSpace = false;
};

// Size, colour, cell and rotation of a particle at its current age (docs/re/particles.md "Drawing").
struct ParticleLook {
    glm::vec4 color{1.0f}; // rgb 0..1, alpha 0..1
    glm::vec2 size{0.0f};  // half extents
    std::uint16_t headCell = 0, tailCell = 0;
    float spin = 0.0f; // radians
    bool visible = true;
};
// `modelScale` multiplies the size of emitters with file flag 0x20 (the instance's scale).
ParticleLook particleLook(const formats::M2ParticleEmitter& emitter, const Particle& p, float modelScale = 1.0f);

// The emitters of every model instance that has some; one draw per emitter after the transparent pass.
class ParticleSystem {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<ParticleSystem>, std::string>
    create(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms, vk::Format colorFormat,
           vk::Format depthFormat);
    ~ParticleSystem();
    ParticleSystem(const ParticleSystem&) = delete;
    ParticleSystem& operator=(const ParticleSystem&) = delete;
    ParticleSystem(ParticleSystem&&) = delete;
    ParticleSystem& operator=(ParticleSystem&&) = delete;

    // Once per frame for each visible instance whose model has emitters. `key` identifies the
    // instance; `textures` holds the texture slot of each emitter (parallel to model.particleEmitters);
    // `bones` is the model-space pose (empty = bind pose); the instance's world transform is
    // `rotationScale * p + position`. `dt` in seconds.
    void update(std::uint64_t key, const formats::M2Model& model, std::span<const std::uint32_t> textures,
                const AnimTime& time, std::span<const glm::mat4> bones, const glm::mat3& rotationScale,
                const glm::dvec3& position, const Camera& camera, float dt);
    // After the updates: forgets instances that went out of view and writes this frame's quads.
    void prepare(const gx::FrameContext& frame, const Camera& camera);
    void draw(const gx::FrameContext& frame) const;

    std::size_t particleCount() const { return m_quadCount; }

private:
    struct Emitter {
        ParticleEmitterState state;
        glm::mat4 toOrigin{1.0f}; // the emitter's frame relative to the instance origin (this frame)
        std::uint32_t texture = 0;
        float modelScale = 1.0f;
    };
    struct Instance {
        const formats::M2Model* model = nullptr;
        glm::dvec3 origin{0.0};
        std::vector<Emitter> emitters;
        std::uint64_t lastFrame = 0;
    };
    struct Batch {
        std::uint32_t firstIndex = 0, indexCount = 0;
        std::uint32_t texture = 0;
        std::uint8_t blendMode = 0;
    };
    struct DrawItem { // an emitter with live particles, in draw order
        const Instance* instance;
        std::size_t emitter;
        float distanceSquared;
    };
    struct Vertex;

    ParticleSystem(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms);
    std::expected<void, std::string> init(vk::Format colorFormat, vk::Format depthFormat);
    // The visible emitters with particles, far to near, into m_drawOrder.
    void sortEmitters(const Camera& camera);
    // Appends one emitter's head/tail quads to `vertices` and records its batch.
    void writeEmitter(const DrawItem& item, const Camera& camera, std::span<Vertex> vertices);

    const gx::Device& m_device;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_alpha{nullptr}, m_additive{nullptr};
    std::vector<gx::Buffer> m_vertices; // per frame in flight, host-visible
    gx::Buffer m_indices;               // static quad indices, host-visible
    std::unordered_map<std::uint64_t, Instance> m_instances;
    std::vector<Batch> m_batches;
    std::vector<DrawItem> m_drawOrder;            // per frame; kept to avoid reallocating
    std::vector<const Particle*> m_particleOrder; // per emitter; likewise
    std::uint32_t m_quadCount = 0;
    std::uint64_t m_frame = 0;
};

} // namespace ow::world
