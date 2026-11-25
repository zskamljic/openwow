#pragma once

#include "ow/ui/game_world.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::app {

struct SpellInfo;
class Spellbook;

struct TrackingStaticEntry {
    std::uint8_t type = 0;
    std::uint32_t value = 0;
    std::string_view token;
    std::string_view texture;
    std::uint32_t raceMask = 0;
};

[[nodiscard]] std::span<const TrackingStaticEntry> trackingStaticEntries();
[[nodiscard]] bool trackingEntryVisible(const TrackingStaticEntry& entry, std::uint8_t race);
[[nodiscard]] bool isTrackingSpellInfo(const SpellInfo& info);
[[nodiscard]] bool isTrackingSpell(const Spellbook& book, std::uint32_t spellId);

struct TrackingState {
    std::vector<std::uint32_t> spells;
    std::vector<int> staticIndices;               // indices into trackingStaticEntries()
    std::optional<std::uint32_t> selectedSpellId; // orig: DAT_00BEBA68
    std::optional<int> selectedStatic;            // index into trackingStaticEntries()
    bool dirty = false;

    void rebuild(const Spellbook& book, std::span<const std::uint32_t> known, std::uint8_t race);
    [[nodiscard]] int count() const;
    [[nodiscard]] std::optional<ui::GameWorld::TrackingInfoView> info(int index, const Spellbook& book) const;
    void set(int index);
    [[nodiscard]] std::string texture(const Spellbook& book) const;
    [[nodiscard]] std::optional<ui::GameWorld::TrackingSelection> selection() const;
};

} // namespace ow::app
