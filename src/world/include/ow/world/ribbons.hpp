#pragma once

// M2 ribbon emitters (docs/re/ribbons.md): CRibbonEmitter's edge ring and its draw.
//
// The client keeps a fixed ring of edges; each edge is two 0x18-byte GX vertices (position, colour, uv),
// the one below the attachment and the one above it, and the ring itself is the vertex buffer. Each
// update expires old edges at the head, writes the edges interpolated since the last update at the tail
// (a quadratic blend between the previous and the current attachment), rewrites the unadvanced tail
// edge at the current attachment, then ages every live edge, pulls it down by gravity and moves its u
// along the texture. The draw is one triangle strip from the head edge through the tail edge.

#include "ow/formats/m2.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/m2_animation.hpp"

#include <glm/glm.hpp>

#include <cstddef>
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

namespace detail {

// Samples a ribbon's M2Track with the same sequence/global-sequence fallback as the other M2
// tracks (m2_animation.cpp); used for the u16 texture-slot track, which has no shared sampler.
template <typename T>
T sampleRibbonTrack(const formats::M2Track<T>& track, AnimTime t, std::span<const std::uint32_t> globalLoops,
                    T fallback);

// orig: FUN_0048BD20 / FUN_0097FBA0: trunc(x * 255 + 0.5) per channel, with the FPU set to truncate.
// The client does not clamp; we clamp to 0..255 so an out-of-range track cannot overflow the conversion.
std::uint8_t colorByte(float x);

} // namespace detail

// The animated ribbon values of one update (orig: the ribbon loop of CM2Model_RegisterLights 0x00828A00).
// The defaults are CRibbonEmitter_Setup's (0x009808A0): white, heights 10, slot 0, visible.
struct RibbonParams {
    glm::vec3 color{1.0f};
    float alpha = 1.0f; // already multiplied by the model's alpha
    float heightAbove = 10.0f, heightBelow = 10.0f;
    std::uint16_t textureSlot = 0;
    bool visible = true;
};

RibbonParams sampleRibbon(const formats::M2Ribbon& ribbon, const AnimTime& time,
                          std::span<const std::uint32_t> globalLoops, float modelAlpha = 1.0f);

// One GX vertex of the ring, the client's 0x18-byte layout. `color` is RGBA8 (byte 0 = red).
struct RibbonVertex {
    glm::vec3 position{0.0f};
    std::uint32_t color = 0xFFFFFFFFu;
    glm::vec2 uv{0.0f};
};

class RibbonEmitterState {
public:
    // orig: CRibbonEmitter_Setup @ 0x009808A0.
    explicit RibbonEmitterState(const formats::M2Ribbon& ribbon);

    // One CM2Model_RegisterLights step for this ribbon: apply `params`, pose the attachment (`frame`: the
    // ribbon's bone frame translated to its position, in the space the edges live in; its Y column is the
    // height direction and its Z column the tangent, neither normalised) and update the ring by `dt` seconds.
    void update(const RibbonParams& params, const glm::mat4& frame, float dt);

    // The ring: two vertices per edge, `capacity()` edges. Drawn: `drawnEdges()` edges from `head()`,
    // wrapping, which is none when the head is the tail.
    [[nodiscard]] std::span<const RibbonVertex> vertices() const { return m_vertices; }
    [[nodiscard]] std::size_t capacity() const { return m_ages.size(); }
    [[nodiscard]] std::size_t head() const { return m_head; }
    [[nodiscard]] std::size_t tail() const { return m_tail; }
    [[nodiscard]] std::size_t drawnEdges() const;
    [[nodiscard]] float age(std::size_t edge) const { return m_ages[edge]; }

private:
    // Runtime flags at CRibbonEmitter +0x160.
    static constexpr std::uint32_t kPosed = 0x1, kVisible = 0x4, kEnabled = 0x8, kStepped = 0x10, kDirty = 0x20;

    void setVisible(bool visible);                         // orig: 0x0097F570
    void setTextureSlot(std::uint16_t slot);               // orig: 0x0097F5F0 / CRibbonEmitter_SetTile 0x0097F510
    void pose(const glm::mat4& frame);                     // orig: 0x0097F940
    void step(float dt, bool writeEdges);                  // orig: CRibbonEmitter_Update 0x00980090
    void buildEdgeEndpoints();                             // orig: CRibbonEmitter_BuildEdgeVertices 0x0097F700
    void writeEdge(float age, float weight, bool advance); // orig: CRibbonEmitter_WriteEdge 0x0097FEF0

    std::vector<RibbonVertex> m_vertices; // 2 per edge
    std::vector<float> m_ages;            // per edge
    std::size_t m_head = 0, m_tail = 0;
    std::uint32_t m_flags = kVisible | kEnabled | 0x2;
    float m_rate = 0.0f;     // ceil(edgesPerSecond)            [0x10C]
    float m_lifetime = 0.0f; // edge lifetime, at least 0.25 s  [0x110]
    float m_gravity = 0.0f;  //                                 [0x17C]
    float m_fraction = 0.0f; // edges owed from the last update [0x1C]
    std::uint16_t m_columns = 1;
    glm::vec2 m_tile{1.0f};                             // u width, v height of one sheet cell [0x5C], [0x60]
    float m_u0 = 0.0f;                                  // [0x70]
    float m_v0 = 0.0f;                                  // [0x6C], the vertex below
    float m_v1 = 1.0f;                                  // [0x74], the vertex above
    std::uint16_t m_slot = 0;                           // [0x170]
    std::uint32_t m_color = 0xFFFFFFFFu;                // [0x144]
    float m_heightAbove = 10.0f, m_heightBelow = 10.0f; // [0x174], [0x178]
    // The attachment at the previous and the current pose: point, height direction, tangent.
    glm::vec3 m_prevPoint{0.0f}, m_prevUp{0.0f}, m_prevAxis{0.0f};
    glm::vec3 m_curPoint{0.0f}, m_curUp{0.0f}, m_curAxis{0.0f};
    // The strip endpoints and tangents built from them (0x0097F700).
    glm::vec3 m_prevBelow{0.0f}, m_curBelow{0.0f}, m_prevAbove{0.0f}, m_curAbove{0.0f};
    glm::vec3 m_prevTangent{0.0f}, m_curTangent{0.0f};
};

// Draws the ribbons of the visible M2 instances, on the particle shaders.
class RibbonSystem {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<RibbonSystem>, std::string>
    create(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms, vk::Format colorFormat,
           vk::Format depthFormat);
    ~RibbonSystem();
    RibbonSystem(const RibbonSystem&) = delete;
    RibbonSystem& operator=(const RibbonSystem&) = delete;
    RibbonSystem(RibbonSystem&&) = delete;
    RibbonSystem& operator=(RibbonSystem&&) = delete;

    // Once per frame for each visible instance whose model has ribbons. `key` identifies the instance;
    // `textures` holds the texture slot of each ribbon's first texture (parallel to model.ribbons);
    // `bones` is the model-space pose (empty = bind pose); the instance's world transform is
    // `rotationScale * p + position`. `modelAlpha` scales the ribbons' alpha. `dt` in seconds.
    void update(std::uint64_t key, const formats::M2Model& model, std::span<const std::uint32_t> textures,
                const AnimTime& time, std::span<const glm::mat4> bones, const glm::mat3& rotationScale,
                const glm::dvec3& position, float modelAlpha, float dt);
    // After the updates: forgets instances that went out of view and writes this frame's strips.
    void prepare(const gx::FrameContext& frame, const Camera& camera);
    void draw(const gx::FrameContext& frame) const;
    [[nodiscard]] std::size_t edgeCount() const { return m_vertexCount / 2; }

private:
    struct Emitter {
        RibbonEmitterState state;
        std::uint32_t texture = 0;
        std::uint16_t materialFlags = 0;
        std::uint8_t blendMode = 0;
    };
    struct Instance {
        const formats::M2Model* model = nullptr;
        glm::dvec3 origin{0.0}; // the ring's positions are relative to this
        std::vector<Emitter> emitters;
        std::uint64_t lastFrame = 0;
    };
    struct Batch {
        std::uint32_t firstIndex = 0, indexCount = 0;
        std::uint32_t texture = 0;
        std::uint16_t materialFlags = 0;
        std::uint8_t blendMode = 0;
    };
    struct DrawItem {
        const Instance* instance;
        std::size_t emitter;
        float distanceSquared;
    };
    struct Vertex;

    RibbonSystem(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms);
    std::expected<void, std::string> init(vk::Format colorFormat, vk::Format depthFormat);
    void writeEmitter(const DrawItem& item, const glm::vec3& originToCamera, std::span<Vertex> vertices,
                      std::span<std::uint32_t> indices);

    const gx::Device& m_device;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_alpha{nullptr}, m_additive{nullptr};
    std::vector<gx::Buffer> m_vertices, m_indices; // per frame in flight, host-visible
    std::unordered_map<std::uint64_t, Instance> m_instances;
    std::vector<Batch> m_batches;
    std::vector<DrawItem> m_drawOrder; // per frame; kept to avoid reallocating
    std::uint32_t m_vertexCount = 0, m_indexCount = 0;
    std::uint64_t m_frame = 0;
};

} // namespace ow::world
