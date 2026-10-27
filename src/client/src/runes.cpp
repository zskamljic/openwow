/// @file runes.cpp
#include "ow/client/runes.hpp"

#include <algorithm>
#include <cmath>

namespace ow::client {

namespace {

constexpr float kRegenMs = 10000.0f;  // a whole rune's regeneration on the clock the client keeps (0x009EA4C8)
constexpr float kMinRegen = 0.01f;    // slower than this, no ready time (0x009F1968)
constexpr float kByteScale = 1.0f / 255.0f;

float fraction(std::uint8_t regenerated) { return std::min(static_cast<float>(regenerated) * kByteScale, 1.0f); }

// ROUND: the x87's default, to nearest even.
std::uint32_t roundMs(float ms) { return static_cast<std::uint32_t>(std::nearbyint(ms)); }

} // namespace

void RuneState::reset() {
    constexpr std::array<std::uint8_t, net::kRunes> kStart{kBlood, kBlood, kUnholy, kUnholy, kFrost, kFrost};
    m_types = kStart;
    m_baseTypes = kStart;
    m_readyMask = 0xFFFFFFFF;
    m_start.fill(0);
    m_readyAt.fill(0);
}

void RuneState::setReadyTime(std::size_t rune, float regenerated, std::uint32_t now, const Regen& regen) {
    const float rate = regen.at(std::min<std::size_t>(m_types.at(rune), regen.size() - 1));
    if (rate < kMinRegen) {
        m_readyAt.at(rune) = 0;
        return;
    }
    m_readyAt.at(rune) = now + roundMs((1.0f - regenerated) * (1.0f / rate) * 1000.0f);
}

void RuneState::restart(std::size_t rune, float regenerated, std::uint32_t now, const Regen& regen) {
    m_start.at(rune) = now - roundMs(kRegenMs * regenerated);
    setReadyTime(rune, regenerated, now, regen);
}

void RuneState::resync(const net::RuneResync& resync, std::uint32_t now, const Regen& regen) {
    for (std::size_t i = 0; i < resync.runes.size() && i < net::kRunes; ++i) {
        m_types.at(i) = resync.runes[i].type;
        m_baseTypes.at(i) = resync.runes[i].type;
        restart(i, fraction(resync.runes[i].regenerated), now, regen);
    }
}

void RuneState::convert(const net::RuneConversion& conversion) {
    if (conversion.index < net::kRunes) {
        m_types.at(conversion.index) = conversion.type;
    }
}

void RuneState::addPower(const net::RunePower& power, std::uint32_t now, const Regen& regen) {
    for (std::size_t i = 0; i < net::kRunes; ++i) {
        const std::uint32_t bit = 1u << i;
        if ((power.mask & bit) != 0 && (m_readyMask & bit) == 0) {
            restart(i, 1.0f, now, regen);
        }
    }
}

void RuneState::spent(const net::RuneList& runes, std::uint32_t now, const Regen& regen) {
    m_readyMask = runes.after;
    for (std::size_t i = 0; i < net::kRunes; ++i) {
        const std::uint32_t bit = 1u << i;
        const bool wasReady = (runes.before & bit) != 0;
        const bool isReady = (runes.after & bit) != 0;
        if (wasReady && !isReady) {
            if (m_start.at(i) == 0) { // already regenerating: keeps its time
                restart(i, fraction(runes.regenerated.at(i)), now, regen);
            }
        } else if (isReady && (!wasReady || m_start.at(i) != 0)) {
            m_start.at(i) = 0;
            m_readyAt.at(i) = 0;
        }
    }
}

void RuneState::update(std::uint32_t now) {
    for (std::size_t i = 0; i < net::kRunes; ++i) {
        const std::uint32_t bit = 1u << i;
        // The client compares the time with a signed difference, so a rune with no ready time is ready at once.
        if ((m_readyMask & bit) == 0 && static_cast<std::int32_t>(now - m_readyAt.at(i)) >= 0) {
            m_readyMask |= bit;
            m_start.at(i) = 0;
            m_readyAt.at(i) = 0;
        }
    }
}

int RuneState::ready(std::uint8_t type) const {
    int count = 0;
    for (std::size_t i = 0; i < net::kRunes; ++i) {
        if (m_types.at(i) == type && (m_readyMask & (1u << i)) != 0) {
            ++count;
        }
    }
    return count;
}

std::uint32_t RuneState::readyAt(std::size_t rune) const {
    return (m_readyMask & (1u << rune)) != 0 ? 0 : m_readyAt.at(rune);
}

} // namespace ow::client
