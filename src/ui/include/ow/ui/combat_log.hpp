#pragma once
/// @file combat_log.hpp
/// The client's in-memory combat log (T-0363): the entries FrameXML's Blizzard_CombatLog walks with
/// CombatLogGetCurrentEntry/AdvanceEntry, and the filters CombatLogAddFilter installs. The events are built by
/// the app from a packet and posted here before FrameScript fires COMBAT_LOG_EVENT(_UNFILTERED).
///
/// Entry layout and argument order are from the client's 0x00750400 / 0x0074E290; the event-name table is
/// 0x00ADB758. docs/re/combat-log.md.

#include "ow/ui/game_world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

/// The 50 event names at 0x00ADB758, indexed by the entry's type (0x1F = ENCHANT_APPLIED).
inline constexpr std::array<std::string_view, 50> kCombatLogEventNames{
    "ENVIRONMENTAL_DAMAGE",
    "SWING_DAMAGE",
    "SWING_MISSED",
    "RANGE_DAMAGE",
    "RANGE_MISSED",
    "SPELL_CAST_START",
    "SPELL_CAST_SUCCESS",
    "SPELL_CAST_FAILED",
    "SPELL_MISSED",
    "SPELL_DAMAGE",
    "SPELL_HEAL",
    "SPELL_ENERGIZE",
    "SPELL_DRAIN",
    "SPELL_LEECH",
    "SPELL_INSTAKILL",
    "SPELL_SUMMON",
    "SPELL_CREATE",
    "SPELL_INTERRUPT",
    "SPELL_EXTRA_ATTACKS",
    "SPELL_DURABILITY_DAMAGE",
    "SPELL_DURABILITY_DAMAGE_ALL",
    "SPELL_AURA_APPLIED",
    "SPELL_AURA_APPLIED_DOSE",
    "SPELL_AURA_REMOVED_DOSE",
    "SPELL_AURA_REMOVED",
    "SPELL_AURA_REFRESH",
    "SPELL_DISPEL",
    "SPELL_STOLEN",
    "SPELL_AURA_BROKEN",
    "SPELL_AURA_BROKEN_SPELL",
    "DAMAGE_AURA_BROKEN",
    "ENCHANT_APPLIED",
    "ENCHANT_REMOVED",
    "SPELL_PERIODIC_MISSED",
    "SPELL_PERIODIC_DAMAGE",
    "SPELL_PERIODIC_HEAL",
    "SPELL_PERIODIC_ENERGIZE",
    "SPELL_PERIODIC_DRAIN",
    "SPELL_PERIODIC_LEECH",
    "SPELL_DISPEL_FAILED",
    "DAMAGE_SHIELD",
    "DAMAGE_SHIELD_MISSED",
    "DAMAGE_SPLIT",
    "PARTY_KILL",
    "UNIT_DIED",
    "UNIT_DESTROYED",
    "SPELL_RESURRECT",
    "SPELL_BUILDING_DAMAGE",
    "SPELL_BUILDING_HEAL",
    "UNIT_DISSIPATES",
};

inline constexpr std::uint8_t kSpellCastStart = 5;
inline constexpr std::uint8_t kSpellCastSuccess = 6;
inline constexpr std::uint8_t kSpellCastFailed = 7;
inline constexpr std::uint8_t kEnchantApplied = 0x1F;
inline constexpr std::uint8_t kEnchantRemoved = 0x20;

[[nodiscard]] std::string_view combatLogEventName(std::uint8_t type);

/// "0x" and 16 upper-case hex digits, as 0x0074D0D0 builds it (a digit over 9 is digit + 0x37: 'A'..'F').
[[nodiscard]] std::string combatLogGuid(std::uint64_t guid);
/// The reverse, for a GUID argument of CombatLogAddFilter; nullopt when the text is not 16 hex digits.
[[nodiscard]] std::optional<std::uint64_t> parseCombatLogGuid(std::string_view text);

/// One stored entry. `args` is the Lua payload: timestamp, event name, source and destination, then the
/// event-specific arguments (0x0074E290). `spellId`/`zone` are the filter fields at entry +0x44/+0x50.
struct CombatLogEntry {
    std::string event;
    std::uint8_t type = 0;
    std::vector<EventArg> args;
    std::uint64_t sourceGuid = 0, destGuid = 0;
    std::uint32_t sourceFlags = 0, destFlags = 0;
    std::uint32_t spellId = 0, zone = 0;
};

/// CombatLogAddFilter(events, sourceFlags/GUID, destFlags/GUID, zone, zoneName) (0x0074FF70). A nil event
/// list means every event; an empty one means none. A zero mask (or absent argument) is no constraint.
struct CombatLogFilter {
    bool allEvents = false;
    std::vector<std::string> events;
    std::uint64_t sourceGuid = 0, destGuid = 0;
    std::uint32_t sourceFlags = 0, destFlags = 0;
    std::uint32_t zone = 0;
    std::string zoneName;
};

class CombatLog {
public:
    static constexpr std::size_t kNoEntry = std::numeric_limits<std::size_t>::max();

    /// Keeps the entries newest-first, as the client's linked list is traversed for index 0 and a negative
    /// AdvanceEntry (0x0074FAE0 / 0x0074FC20; docs/re/combat-log.md).
    void append(const CombatLogEntry& entry) { m_entries.insert(m_entries.begin(), entry); }
    [[nodiscard]] std::size_t entryCount() const noexcept { return m_entries.size(); }
    /// CombatLogGetNumEntries: the number that pass the filters.
    [[nodiscard]] std::size_t numEntries() const;
    [[nodiscard]] const CombatLogEntry* currentEntry() const {
        return m_current < m_entries.size() ? &m_entries[m_current] : nullptr;
    }
    [[nodiscard]] bool passesFilter(const CombatLogEntry& entry) const;

    /// CombatLogSetCurrentEntry(index [,ignoreFilter]): 0 selects the newest entry, a positive index counts
    /// from the oldest (1 is the oldest), a negative one from the newest (-1 is the second newest).
    bool setCurrentEntry(int index, bool ignoreFilter = false);
    /// CombatLogAdvanceEntry(count [,ignoreFilter]): a negative count moves towards older entries (FrameXML's
    /// refilter uses -1 after selecting index 0), a positive one towards newer.
    bool advanceEntry(int count, bool ignoreFilter = false);

    void clear() {
        m_entries.clear();
        m_current = kNoEntry;
    }
    void resetFilter() { m_filters.clear(); }
    void addFilter(CombatLogFilter filter) { m_filters.push_back(std::move(filter)); }

private:
    std::vector<CombatLogEntry> m_entries;
    std::vector<CombatLogFilter> m_filters;
    std::size_t m_current = kNoEntry;
};

} // namespace ow::ui
