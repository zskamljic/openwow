// Group loot rolls (loot_roll.hpp; docs/protocol/loot.md "Group loot").

#include "ow/client/loot_roll.hpp"

#include <algorithm>
#include <utility>

namespace ow::client {

namespace {

constexpr std::int32_t kRollDisenchant = 3;
constexpr std::uint32_t kBindOnPickup = 1;
constexpr std::uint32_t kQualityUncommon = 2;

} // namespace

std::int32_t LootRolls::start(const net::LootStartRoll& roll, std::uint32_t now) {
    // orig: 0x006FB2C0 - linked at the end of the list before the item cache is asked.
    PendingLootRoll& r = m_rolls.emplace_back();
    r.id = m_nextId++;
    r.item = roll.item;
    r.count = roll.count;
    r.countdownMs = roll.countdownMs;
    r.expiresAt = now + roll.countdownMs;
    r.voteMask = roll.voteMask;
    return r.id;
}

void LootRolls::announce(PendingLootRoll& roll) {
    // orig: 0x006FB2C0 / 0x006FB1F0 - a window while fewer than four are shown, else queued.
    roll.cached = true;
    if (m_shown < kMaxShown) {
        ++m_shown;
        m_events.push_back({.kind = LootRollEvent::Kind::Start, .id = roll.id, .countdownMs = roll.countdownMs});
        return;
    }
    roll.queued = true;
}

void LootRolls::itemCached(std::int32_t id, bool found) {
    PendingLootRoll* roll = find(id);
    if (roll == nullptr || roll->cached) {
        return;
    }
    if (found) {
        announce(*roll);
        return;
    }
    // orig: 0x006FB1F0 with no record - the roll is unlinked and deleted, nothing fired.
    std::erase_if(m_rolls, [id](const PendingLootRoll& r) { return r.id == id; });
}

LootRolls::Answer LootRolls::roll(std::int32_t id, std::int32_t type, bool confirmed, std::optional<ItemFacts> item) {
    // orig: 0x006FBC70 (RollOnLoot: confirmed 0; ConfirmLootRoll: 1).
    PendingLootRoll* roll = find(id);
    if (roll == nullptr || roll->done) {
        return Answer::None;
    }
    if (type != 0 && !confirmed && item) {
        if (type == kRollDisenchant) {
            if (item->quality > kQualityUncommon) {
                return Answer::ConfirmDisenchant;
            }
        } else if (item->bonding == kBindOnPickup) {
            return Answer::ConfirmBind;
        }
    }
    // `1 << (type & 31)` taken as a byte: types 8 and up (and negative ones) test no bit of the mask.
    const auto bit = static_cast<std::uint8_t>(1U << (static_cast<std::uint32_t>(type) & 31U));
    if ((roll->voteMask & bit) == 0) {
        return Answer::None;
    }
    roll->rolled = true;
    m_events.push_back({.kind = LootRollEvent::Kind::Cancel, .id = id});
    --m_shown; // even for a record that was still queued, as the client's count
    roll->done = true;
    showQueued();
    return Answer::Sent;
}

std::optional<std::int32_t> LootRolls::find(std::uint64_t lootGuid, std::uint32_t slot) const {
    const auto it = std::ranges::find_if(
        m_rolls, [&](const PendingLootRoll& r) { return r.item.lootGuid == lootGuid && r.item.slot == slot; });
    return it != m_rolls.end() ? std::optional(it->id) : std::nullopt;
}

void LootRolls::finish(std::optional<std::int32_t> id) {
    if (id) {
        if (const PendingLootRoll* roll = find(*id); roll != nullptr) {
            if (!roll->done) {
                m_events.push_back({.kind = LootRollEvent::Kind::Cancel, .id = *id});
                --m_shown;
            }
            std::erase_if(m_rolls, [&](const PendingLootRoll& r) { return r.id == *id; });
        }
    }
    showQueued();
}

std::vector<net::RollItem> LootRolls::passAll() {
    std::vector<net::RollItem> passed;
    for (const auto& roll : m_rolls) {
        if (roll.done) {
            continue;
        }
        passed.push_back(roll.item);
        if (!roll.queued) {
            m_events.push_back({.kind = LootRollEvent::Kind::Cancel, .id = roll.id});
        }
    }
    clear();
    return passed;
}

void LootRolls::clear() {
    m_rolls.clear();
    m_shown = 0;
}

const PendingLootRoll* LootRolls::byId(std::int32_t id) const {
    const auto it = std::ranges::find(m_rolls, id, &PendingLootRoll::id);
    return it != m_rolls.end() ? &*it : nullptr;
}

PendingLootRoll* LootRolls::find(std::int32_t id) {
    const auto it = std::ranges::find(m_rolls, id, &PendingLootRoll::id);
    return it != m_rolls.end() ? &*it : nullptr;
}

void LootRolls::showQueued() {
    // orig: 0x006FB180 - in list order, until four are shown.
    if (m_shown >= kMaxShown) {
        return;
    }
    for (auto& roll : m_rolls) {
        if (!roll.queued) {
            continue;
        }
        ++m_shown;
        roll.queued = false;
        m_events.push_back({.kind = LootRollEvent::Kind::Start, .id = roll.id, .countdownMs = roll.countdownMs});
        if (m_shown >= kMaxShown) {
            return;
        }
    }
}

std::vector<LootRollEvent> LootRolls::takeEvents() { return std::exchange(m_events, {}); }

} // namespace ow::client
