/// @file combat_log.cpp
/// The client's combat-log history and filters (T-0363; docs/re/combat-log.md).

#include "ow/ui/combat_log.hpp"

#include "ow/core/strings.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <ranges>

namespace ow::ui {

namespace {

bool filterMatches(const CombatLogEntry& entry, const CombatLogFilter& filter) {
    if (!filter.allEvents && std::ranges::none_of(filter.events, [&](const std::string& name) {
            return core::iequals(name, entry.event);
        })) {
        return false;
    }
    if (filter.sourceGuid != 0 && filter.sourceGuid != entry.sourceGuid) {
        return false;
    }
    if (filter.sourceFlags != 0 && (filter.sourceFlags & entry.sourceFlags) == 0) {
        return false;
    }
    if (filter.destGuid != 0 && filter.destGuid != entry.destGuid) {
        return false;
    }
    if (filter.destFlags != 0 && (filter.destFlags & entry.destFlags) == 0) {
        return false;
    }
    return filter.zone == 0 || filter.zone == entry.zone;
}

} // namespace

std::vector<CombatLogEntry> GameWorld::takeCastLogEntries() { return {}; }

std::string_view combatLogEventName(std::uint8_t type) {
    return type < kCombatLogEventNames.size() ? kCombatLogEventNames[type] : std::string_view{};
}

std::string combatLogGuid(std::uint64_t guid) {
    std::string out = "0x";
    constexpr std::array<char, 16> kDigits{
        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E', 'F',
    };
    for (int shift = 60; shift >= 0; shift -= 4) {
        out.push_back(kDigits[(guid >> shift) & 0xFULL]);
    }
    return out;
}

std::optional<std::uint64_t> parseCombatLogGuid(std::string_view text) {
    if (text.starts_with("0x") || text.starts_with("0X")) {
        text.remove_prefix(2);
    }
    if (text.size() != 16) {
        return std::nullopt;
    }
    std::uint64_t guid = 0;
    const auto result = std::from_chars(text.begin(), text.end(), guid, 16);
    if (result.ec != std::errc{} || result.ptr != text.end()) {
        return std::nullopt;
    }
    return guid;
}

std::size_t CombatLog::numEntries() const {
    const auto count =
        std::ranges::count_if(m_entries, [this](const CombatLogEntry& entry) { return passesFilter(entry); });
    return static_cast<decltype(m_entries.size())>(count);
}

bool CombatLog::passesFilter(const CombatLogEntry& entry) const {
    return m_filters.empty() ||
           std::ranges::any_of(m_filters, [&](const CombatLogFilter& filter) { return filterMatches(entry, filter); });
}

bool CombatLog::setCurrentEntry(int index, bool ignoreFilter) {
    std::vector<std::size_t> visible;
    visible.reserve(m_entries.size());
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (ignoreFilter || passesFilter(m_entries[i])) {
            visible.push_back(i);
        }
    }
    const auto size = static_cast<long long>(visible.size());
    long long pos = 0;
    if (index == 0) {
        pos = 0; // newest
    } else if (index > 0) {
        pos = size - index; // positive indices count from the oldest
    } else {
        pos = -static_cast<long long>(index); // -1 is the second newest
    }
    m_current = pos >= 0 && pos < size ? visible[static_cast<std::size_t>(pos)] : kNoEntry;
    return m_current != kNoEntry;
}

bool CombatLog::advanceEntry(int count, bool ignoreFilter) {
    if (m_current >= m_entries.size()) {
        return false;
    }
    std::vector<std::size_t> visible;
    visible.reserve(m_entries.size());
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        if (ignoreFilter || passesFilter(m_entries[i])) {
            visible.push_back(i);
        }
    }
    const auto size = static_cast<long long>(visible.size());
    const auto it = std::ranges::find(visible, m_current);
    if (it == visible.end()) {
        m_current = kNoEntry;
        return false;
    }
    // FrameXML's refilter selects index 0 (the newest) then advances -1, towards older entries.
    const long long step = -static_cast<long long>(count);
    const long long at = static_cast<long long>(it - visible.begin()) + step;
    m_current = at >= 0 && at < size ? visible[static_cast<std::size_t>(at)] : kNoEntry;
    return m_current != kNoEntry;
}

} // namespace ow::ui
