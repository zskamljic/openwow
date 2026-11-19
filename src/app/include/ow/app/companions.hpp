#pragma once
/// @file companions.hpp
/// The companion lists: the player's critters and mounts, which the client keeps apart from the spellbook (T-0435;
/// docs/re/companions.md).

#include "ow/app/spellbook.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ow::client {
class Session;
}

namespace ow::app {

/// Which list a companion spell goes in (orig: 0x0053B410).
[[nodiscard]] ui::CompanionType companionType(const SpellInfo& spell);

/// The entry a creature's guid carries (orig: `lo >> 24 | (hi & 0xFFFFF) << 8`, as 0x00802CB0 reads the critter's).
[[nodiscard]] constexpr std::uint32_t guidEntry(std::uint64_t guid) {
    return static_cast<std::uint32_t>((guid >> 24) & 0x0FFFFFFFu);
}

/// Whether `spell` is on for the player through its companion (orig: the companion parts of Spell_C_IsSpellOn
/// 0x00802CB0): for each SUMMON effect, the player's critter (UNIT_FIELD_CRITTER) is out and is that effect's creature
/// - made by the player, or, when the first effect's SummonProperties slot is the companions' (5), the critter guid's
/// own entry decides; or the spell applies MOUNTED first and an aura on the player is of a spell that does too, with
/// the same first EffectMiscValue (the mount's creature). The toggled-aura part is spellOn (spell_rules.hpp).
[[nodiscard]] bool companionOn(const SpellInfo& spell, const Spellbook& book, const client::Session& session);

/// The client's two lists (0x00BE8DF8 per type: count, spells; 0x10 apart), kept as the client keeps them: a spell is
/// appended when it is learned (0x00542030), dropped when it is removed (0x0053FAD0), and the lists are sorted by
/// their creatures' names (0x0053CEC0 with 0x0053C7C0) whenever no creature query of theirs is outstanding
/// (0x00BE5D80 counts those). update() follows the session's known spells, once a frame.
class Companions {
public:
    /// Brings the lists up to the player's known spells, and the critter and mount state, queuing the events.
    void update(const Spellbook& book, client::Session& session);
    [[nodiscard]] std::span<const std::uint32_t> list(ui::CompanionType type) const;
    /// The events queued since the last call.
    [[nodiscard]] std::vector<ui::CompanionEvent> takeEvents();

private:
    struct Pending {
        std::uint32_t spell = 0;
        std::uint32_t creature = 0;
        bool announce = false;
    };

    void add(const Spellbook& book, client::Session& session, std::uint32_t spell, bool announce);
    void remove(const Spellbook& book, client::Session& session, std::uint32_t spell);
    void learned(const Spellbook& book, client::Session& session, std::uint32_t creature);
    void sort(const Spellbook& book, client::Session& session);
    void answers(const Spellbook& book, client::Session& session);
    void playerState(const Spellbook& book, const client::Session& session);

    std::array<std::vector<std::uint32_t>, 2> m_lists;
    std::vector<std::uint32_t> m_known; // the session's known spells as the lists were last brought up to
    std::uint64_t m_knownGeneration = 0;
    std::uint32_t m_initialSpells = 0; // SpellState::initialSpellsCount the lists were built for
    std::vector<Pending> m_pending;    // creature queries the lists wait on
    std::uint64_t m_playerGuid = 0;
    std::uint64_t m_critter = 0;
    std::uint64_t m_auraGeneration = 0;
    std::vector<std::uint32_t> m_mountAuras;   // the player's auras whose spell applies MOUNTED, sorted
    std::vector<std::uint32_t> m_mountScratch; // reused to build the next mount list without per-frame allocation
    bool m_playerSeen = false;
    std::vector<ui::CompanionEvent> m_events;
};

} // namespace ow::app
