#include "ow/world/ribbons.hpp"

#include "ow/world/m2_animation.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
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
    const float span = static_cast<float>(keys.times[next] - keys.times[prev]);
    const float f = span > 0.0f ? static_cast<float>(time - keys.times[prev]) / span : 0.0f;
    using V = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<V, formats::M2Vec3> || std::is_same_v<V, glm::vec3> ||
                  std::is_same_v<V, std::array<float, 3>>) {
        return {keys.values[prev][0] + (keys.values[next][0] - keys.values[prev][0]) * f,
                keys.values[prev][1] + (keys.values[next][1] - keys.values[prev][1]) * f,
                keys.values[prev][2] + (keys.values[next][2] - keys.values[prev][2]) * f};
    } else if constexpr (std::is_integral_v<V>) {
        return static_cast<V>(std::lround(static_cast<float>(keys.values[prev]) +
                                          (static_cast<float>(keys.values[next]) - static_cast<float>(keys.values[prev])) *
                                              f));
    } else {
        return keys.values[prev] + (keys.values[next] - keys.values[prev]) * f;
    }
}

template formats::M2Vec3 sampleRibbonTrack(const formats::M2Track<formats::M2Vec3>&, AnimTime,
                                           std::span<const std::uint32_t>, formats::M2Vec3);
template float sampleRibbonTrack(const formats::M2Track<float>&, AnimTime, std::span<const std::uint32_t>, float);
template std::uint16_t sampleRibbonTrack(const formats::M2Track<std::uint16_t>&, AnimTime,
                                         std::span<const std::uint32_t>, std::uint16_t);

} // namespace detail

RibbonParams sampleRibbon(const formats::M2Ribbon& ribbon, const AnimTime& time,
                          std::span<const std::uint32_t> globalLoops) {
    const auto rgb = detail::sampleRibbonTrack<formats::M2Vec3>(ribbon.color, time, globalLoops,
                                                                formats::M2Vec3{1.0f, 1.0f, 1.0f});
    const float alpha = detail::sampleRibbonTrack<float>(ribbon.alpha, time, globalLoops, 1.0f);
    return {
        .color = {rgb.r, rgb.g, rgb.b, alpha},
        .heightAbove = detail::sampleRibbonTrack<float>(ribbon.heightAbove, time, globalLoops, 0.0f),
        .heightBelow = detail::sampleRibbonTrack<float>(ribbon.heightBelow, time, globalLoops, 0.0f),
        .gravity = ribbon.gravity,
        .textureSlot = detail::sampleRibbonTrack<std::uint16_t>(ribbon.textureSlot, time, globalLoops, 0),
    };
}

RibbonEmitterState::RibbonEmitterState(const formats::M2Ribbon& ribbon) {
    // orig: 0x009808A0: ceil() the rate, clamp the lifetime, then round(lifetime * rate + 1).
    const float rate = std::ceil(ribbon.edgesPerSecond);
    m_lifetime = std::max(ribbon.edgeLifetime, 0.01f);
    const std::size_t capacity =
        static_cast<std::size_t>(std::lround(m_lifetime * std::max(rate, 1.0f) + 1.0f));
    m_step = std::min(std::max(rate, 1.0f) > 0.0f ? 1.0f / std::max(rate, 1.0f) : m_lifetime, m_lifetime);
    m_edges.resize(capacity);
    m_ages.assign(capacity, 0.0f);
}

void RibbonEmitterState::buildIndices() {
    m_indices.clear();
    if (m_count < 2) {
        return;
    }
    m_indices.reserve((m_count - 1) * 2);
    for (std::size_t i = 0; i + 1 < m_count; ++i) {
        m_indices.push_back(m_edges[(m_head + i) % m_edges.size()].index);
        m_indices.push_back(m_edges[(m_head + i + 1) % m_edges.size()].index);
    }
}

void RibbonEmitterState::update(const RibbonParams& params, const glm::mat4& pose, const glm::dvec3& origin,
                                bool visible) {
    if (!visible) {
        m_visibleEdges.clear();
        return;
    }
    const glm::vec3 attachment = glm::vec3(pose * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)) + glm::vec3(origin);
    const glm::vec3 up = glm::normalize(glm::vec3(pose[1]));

    // The client advances the head past edges that cannot live through another step, then writes
    // interpolated edges at the tail (0x00980090). We write only the final edge of the step: the
    // interpolation is a visual refinement, not a different ring rule.
    while (m_count != 0 && m_ages[m_head] + m_step > m_lifetime) {
        m_head = (m_head + 1) % m_edges.size();
        --m_count;
    }

    if (m_count < m_edges.size()) {
        RibbonEdge& edge = m_edges[m_tail];
        edge.top = attachment + up * params.heightAbove;
        edge.bottom = attachment - up * params.heightBelow;
        edge.color = params.color;
        edge.textureSlot = params.textureSlot;
        edge.age = 0.0f;
        edge.index = static_cast<std::uint16_t>(m_tail);
        m_ages[m_tail] = 0.0f;
        m_tail = (m_tail + 1) % m_edges.size();
        ++m_count;
    }

    for (std::size_t n = 0; n < m_count; ++n) {
        const std::size_t i = (m_head + n) % m_edges.size();
        RibbonEdge& edge = m_edges[i];
        // orig: 0x00980090: gravity * step * (age/2 + step).
        const float pull = params.gravity * m_step * (0.5f * edge.age + m_step);
        edge.top.y += pull;
        edge.bottom.y += pull;
        edge.age += m_step;
        m_ages[i] = edge.age;
    }

    m_visibleEdges.clear();
    m_visibleEdges.reserve(m_count);
    for (std::size_t n = 0; n < m_count; ++n) {
        m_visibleEdges.push_back(m_edges[(m_head + n) % m_edges.size()]);
    }
    buildIndices();
}

} // namespace ow::world
