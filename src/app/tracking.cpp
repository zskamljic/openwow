#include "ow/app/tracking.hpp"

#include "ow/app/spellbook.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace ow::app {

namespace {

// orig: 0x00A11C50, 15 records, stride 0x14: {type, value, token, textureName, raceMask}.
constexpr std::array<TrackingStaticEntry, 15> kStaticEntries{{
    // NOLINTBEGIN(readability-trailing-comma)
    {.type = 1, .value = 4096u, .token = "MINIMAP_TRACKING_REPAIR", .texture = "Repair", .raceMask = 0u},
    {.type = 1, .value = 512u, .token = "MINIMAP_TRACKING_VENDOR_FOOD", .texture = "Food", .raceMask = 0u},
    {.type = 1, .value = 1024u, .token = "MINIMAP_TRACKING_VENDOR_POISON", .texture = "Poisons", .raceMask = 16u},
    {.type = 1, .value = 256u, .token = "MINIMAP_TRACKING_VENDOR_AMMO", .texture = "Ammunition", .raceMask = 26u},
    {.type = 1, .value = 2048u, .token = "MINIMAP_TRACKING_VENDOR_REAGENT", .texture = "Reagents", .raceMask = 0u},
    {.type = 1, .value = 65536u, .token = "MINIMAP_TRACKING_INNKEEPER", .texture = "Innkeeper", .raceMask = 0u},
    {.type = 1, .value = 8192u, .token = "MINIMAP_TRACKING_FLIGHTMASTER", .texture = "FlightMaster", .raceMask = 0u},
    {.type = 1, .value = 4194304u, .token = "MINIMAP_TRACKING_STABLEMASTER", .texture = "StableMaster", .raceMask = 8u},
    {.type = 1, .value = 1048576u, .token = "MINIMAP_TRACKING_BATTLEMASTER", .texture = "BattleMaster", .raceMask = 0u},
    {.type = 1, .value = 32u, .token = "MINIMAP_TRACKING_TRAINER_CLASS", .texture = "Class", .raceMask = 0u},
    {.type = 1, .value = 64u, .token = "MINIMAP_TRACKING_TRAINER_PROFESSION", .texture = "Profession", .raceMask = 0u},
    {.type = 1, .value = 2097152u, .token = "MINIMAP_TRACKING_AUCTIONEER", .texture = "Auctioneer", .raceMask = 0u},
    {.type = 1, .value = 131072u, .token = "MINIMAP_TRACKING_BANKER", .texture = "Banker", .raceMask = 0u},
    {.type = 2, .value = 19u, .token = "MINIMAP_TRACKING_MAILBOX", .texture = "Mailbox", .raceMask = 0u},
    {.type = 3, .value = 0u, .token = "MINIMAP_TRACKING_TRIVIAL_QUESTS", .texture = "TrivialQuests", .raceMask = 0u},
}}; // NOLINTEND(readability-trailing-comma)

} // namespace

std::span<const TrackingStaticEntry> trackingStaticEntries() { return kStaticEntries; }

bool trackingEntryVisible(const TrackingStaticEntry& entry, std::uint8_t race) {
    if (entry.raceMask == 0 || race == 0) {
        return true;
    }
    const std::uint32_t bit = 1u << race;
    return (entry.raceMask & bit) != 0;
}

bool isTrackingSpellInfo(const SpellInfo& info) {
    for (std::size_t i = 0; i < 3; ++i) {
        if (info.effect[i] != 6) { // SPELL_EFFECT_APPLY_AURA
            continue;
        }
        const std::uint32_t aura = info.auraName[i];
        // orig: SpellBook_AddSpell (0x00542030) appends spells whose first three effects include 0x2C, 0x2D or 0x97.
        if (aura == 44u || aura == 45u || aura == 151u) { // TRACK_CREATURES, TRACK_RESOURCES, TRACK_STEALTHED
            return true;
        }
    }
    return false;
}

bool isTrackingSpell(const Spellbook& book, std::uint32_t spellId) {
    const SpellInfo* info = book.find(spellId);
    return info != nullptr && isTrackingSpellInfo(*info);
}

void TrackingState::rebuild(const Spellbook& book, std::span<const std::uint32_t> known, std::uint8_t race) {
    spells.clear();
    for (const std::uint32_t id : known) {
        if (isTrackingSpell(book, id) && std::ranges::find(spells, id) == spells.end()) {
            spells.push_back(id);
        }
    }

    staticIndices.clear();
    for (int i = 0; i < std::ssize(kStaticEntries); ++i) {
        if (trackingEntryVisible(kStaticEntries[static_cast<std::size_t>(i)], race)) {
            staticIndices.push_back(i);
        }
    }

    if (selectedSpellId && std::ranges::find(spells, *selectedSpellId) == spells.end()) {
        selectedSpellId.reset();
    }
    if (selectedStatic && std::ranges::find(staticIndices, *selectedStatic) == staticIndices.end()) {
        selectedStatic.reset();
    }
}

int TrackingState::count() const { return static_cast<int>(spells.size()) + static_cast<int>(staticIndices.size()); }

std::optional<ui::GameWorld::TrackingInfoView> TrackingState::info(int index, const Spellbook& book) const {
    if (index < 1) {
        return std::nullopt;
    }
    const int i = index - 1;
    const int spellCount = static_cast<int>(spells.size());
    if (i < spellCount) {
        const std::uint32_t spellId = spells[static_cast<std::size_t>(i)];
        const SpellInfo* spell = book.find(spellId);
        ui::GameWorld::TrackingInfoView out;
        out.name = spell != nullptr ? spell->name : std::to_string(spellId);
        out.texture = spell != nullptr ? spell->icon : std::string{};
        if (out.texture.empty()) {
            out.texture = R"(Interface\Minimap\Tracking\None)";
        }
        out.active = selectedSpellId.has_value() && *selectedSpellId == spellId;
        out.category = "spell";
        return out;
    }
    const int staticSlot = i - spellCount;
    if (staticSlot < 0 || staticSlot >= std::ssize(staticIndices)) {
        return std::nullopt;
    }
    const auto& entry = kStaticEntries[static_cast<std::size_t>(staticIndices[static_cast<std::size_t>(staticSlot)])];
    ui::GameWorld::TrackingInfoView out;
    out.name = book.text(entry.token);
    out.texture = std::format(R"(Interface\Minimap\Tracking\{})", entry.texture);
    out.active = selectedStatic.has_value() && *selectedStatic == staticIndices[static_cast<std::size_t>(staticSlot)];
    out.category = "other";
    return out;
}

void TrackingState::set(int index) {
    selectedSpellId.reset();
    selectedStatic.reset();
    if (index < 1) {
        dirty = true;
        return;
    }
    const int i = index - 1;
    const int spellCount = static_cast<int>(spells.size());
    if (i < spellCount) {
        selectedSpellId = spells[static_cast<std::size_t>(i)];
        dirty = true;
        return;
    }
    const int staticSlot = i - spellCount;
    if (staticSlot >= 0 && staticSlot < std::ssize(staticIndices)) {
        selectedStatic = staticIndices[static_cast<std::size_t>(staticSlot)];
    }
    dirty = true;
}

std::string TrackingState::texture(const Spellbook& book) const {
    if (selectedSpellId) {
        const SpellInfo* spell = book.find(*selectedSpellId);
        if (spell != nullptr && !spell->icon.empty()) {
            return spell->icon;
        }
    }
    if (selectedStatic && *selectedStatic >= 0 && *selectedStatic < std::ssize(kStaticEntries)) {
        return std::format(R"(Interface\Minimap\Tracking\{})",
                           kStaticEntries[static_cast<std::size_t>(*selectedStatic)].texture);
    }
    return R"(Interface\Minimap\Tracking\None)";
}

std::optional<ui::GameWorld::TrackingSelection> TrackingState::selection() const {
    if (!selectedStatic || *selectedStatic < 0 || *selectedStatic >= std::ssize(kStaticEntries)) {
        return std::nullopt;
    }
    const auto& entry = kStaticEntries[static_cast<std::size_t>(*selectedStatic)];
    return ui::GameWorld::TrackingSelection{.type = entry.type, .value = entry.value};
}

} // namespace ow::app
