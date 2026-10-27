#pragma once
// A death knight's six runes as the client keeps them: each rune's type, which are ready, and when the others will
// be (orig: the globals 0x00C24304..0x00C24388; docs/re/spell-rules.md "Runes"). The server says what was spent and
// resets them now and then; the regeneration between is the client's own.

#include "ow/net/spell.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace ow::client {

class RuneState {
public:
    // Rune types; the regeneration rates are by type too.
    static constexpr std::uint8_t kBlood = 0, kUnholy = 1, kFrost = 2, kDeath = 3;
    // PLAYER_RUNE_REGEN_1..4: runes a second, by type (0.1: ten seconds a rune).
    using Regen = std::array<float, 4>;

    RuneState() { reset(); }

    // Two of each of blood, unholy and frost, all ready (orig: 0x005EDEF0).
    void reset();
    // SMSG_RESYNC_RUNES (orig: 0x005EE440): the types and how far each has regenerated; the ready mask stays.
    void resync(const net::RuneResync& resync, std::uint32_t now, const Regen& regen);
    // SMSG_CONVERT_RUNE (orig: 0x005EE020).
    void convert(const net::RuneConversion& conversion);
    // SMSG_ADD_RUNE_POWER (orig: 0x005EE520): the runes in the mask that are not ready finish regenerating now.
    void addPower(const net::RunePower& power, std::uint32_t now, const Regen& regen);
    // Our cast's rune list (orig: 0x005EE240): the ready mask becomes `after`; a rune spent starts regenerating
    // from how far it already was, one that came back forgets its time.
    void spent(const net::RuneList& runes, std::uint32_t now, const Regen& regen);
    // A rune that is not ready becomes ready once its time has come (orig: 0x00728A20).
    void update(std::uint32_t now);

    // The ready runes of a type (orig: 0x005EE3D0).
    [[nodiscard]] int ready(std::uint8_t type) const;
    [[nodiscard]] std::uint8_t type(std::size_t rune) const { return m_types.at(rune); }
    [[nodiscard]] std::uint32_t readyMask() const { return m_readyMask; }
    // When a rune that is not ready will be (the client clock, ms); 0 when it is ready or does not regenerate.
    [[nodiscard]] std::uint32_t readyAt(std::size_t rune) const;

private:
    // orig: 0x005EE140. `regenerated` 0..1.
    void setReadyTime(std::size_t rune, float regenerated, std::uint32_t now, const Regen& regen);
    void restart(std::size_t rune, float regenerated, std::uint32_t now, const Regen& regen);

    std::array<std::uint8_t, net::kRunes> m_types{};
    std::array<std::uint8_t, net::kRunes> m_baseTypes{};
    std::uint32_t m_readyMask = 0;
    std::array<std::uint32_t, net::kRunes> m_start{};   // when it began regenerating; 0: not regenerating
    std::array<std::uint32_t, net::kRunes> m_readyAt{}; // when it will be ready
};

} // namespace ow::client
