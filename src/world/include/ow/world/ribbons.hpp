#pragma once

// M2 ribbon emitters: the edge ring of CRibbonEmitter (docs/re/ribbons.md). This is the CPU
// simulation only; the native renderer does not draw ribbons yet.
//
// The client keeps a fixed-size ring of `ceil(lifetime * ceil(edgesPerSecond))` edges, advances a
// head past expired ones, and writes a new interpolated edge at the tail. Every live edge is aged
// by `1/ceil(edgesPerSecond)` seconds per update and pulled down by gravity. The strip's two
// endpoints are the attachment projected by the posed ribbon's `heightAbove` / `heightBelow`.

#include "ow/formats/m2.hpp"
#include "ow/world/m2_animation.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ow::world {

namespace detail {

// Samples a ribbon's M2Track with the same sequence/global-sequence fallback as the other M2
// tracks (m2_animation.cpp). The client's ribbon proxies use step interpolation for visibility
// and linear interpolation for the rest (0x0097F5F0 / 0x0097FB60 / 0x0097FBA0).
template <typename T> T sampleRibbonTrack(const formats::M2Track<T>& track, AnimTime t,
                                          std::span<const std::uint32_t> globalLoops, T fallback);

} // namespace detail

struct RibbonParams {
    glm::vec4 color{1.0f}; // already sampled from color and alpha tracks
    float heightAbove = 0.0f, heightBelow = 0.0f;
    float gravity = 0.0f;
    std::uint16_t textureSlot = 0;
};

// Sampled animated ribbon values at one time. The edge rate and lifetime are the record's static
// floats in the client setup (0x009808A0); the other values are M2Tracks.
RibbonParams sampleRibbon(const formats::M2Ribbon& ribbon, const AnimTime& time,
                          std::span<const std::uint32_t> globalLoops);

struct RibbonEdge {
    glm::vec3 top{0.0f}, bottom{0.0f};
    glm::vec4 color{1.0f};
    float age = 0.0f;
    std::uint16_t textureSlot = 0;
    std::uint16_t index = 0; // slot in the ring; used to build the index list
};

class RibbonEmitterState {
public:
    // orig: CRibbonEmitter constructor @ 0x009808A0. The capacity is
    // round(edgeLifetime * ceil(edgesPerSecond) + 1) in the client.
    explicit RibbonEmitterState(const formats::M2Ribbon& ribbon);

    // `pose` takes the ribbon's local bone space to world, `origin` is the instance's world
    // position. `visible` corresponds to the client's animated visible flag. The client ignores
    // the frame's dt in its normal mode and uses a fixed `1/ceil(edgesPerSecond)` step.
    void update(const RibbonParams& params, const glm::mat4& pose, const glm::dvec3& origin, bool visible);

    // Live edges in ring order (oldest first), and the triangle-strip indices of the ring.
    [[nodiscard]] std::span<const RibbonEdge> edges() const { return m_visibleEdges; }
    [[nodiscard]] const std::vector<std::uint16_t>& indices() const { return m_indices; }
    [[nodiscard]] std::size_t capacity() const { return m_edges.size(); }

private:
    void buildIndices();

    std::vector<RibbonEdge> m_edges;
    std::vector<RibbonEdge> m_visibleEdges; // scratch, rebuilt each update
    std::vector<std::uint16_t> m_indices;
    std::vector<float> m_ages;
    std::size_t m_head = 0, m_tail = 0, m_count = 0;
    float m_step = 0.0f, m_lifetime = 0.0f;
    bool m_empty = true;
};

} // namespace ow::world
