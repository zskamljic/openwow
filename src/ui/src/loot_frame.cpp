/// @file loot_frame.cpp
/// The client's loot window (loot_frame.hpp; docs/re/ui.md "Loot").

#include "ow/ui/loot_frame.hpp"

#include "ow/core/log.hpp"
#include "ow/ui/game_world.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ow::ui {

namespace {

/// The slot types the session refuses (0x00589140: roll 1, master looter 2, locked 3) and ours (4).
constexpr std::uint8_t kSlotOwner = 4;

/// A bind-on-pickup item worth asking about (orig: the test in 0x00589140 and 0x00588F90): bonding 1, quality
/// above common, item flag 0x800 clear, and not an item that is ours anyway (slot type 4).
bool asksToBind(const net::ItemStats& item, std::uint8_t type) {
    return item.bonding == 1 && item.quality > 1 && (item.flags & 0x800) == 0 && type != kSlotOwner;
}

bool sameItem(const LootFrame::Row& row, const net::LootItem& item) {
    return row.itemId == item.itemId && row.displayId == item.displayId && row.count == item.count &&
           row.randomSuffix == item.randomSuffix && row.randomPropertyId == item.randomPropertyId;
}

void fill(LootFrame::Row& row, const net::LootItem& item) {
    row.itemId = item.itemId;
    row.displayId = item.displayId;
    row.count = item.count;
    row.randomSuffix = item.randomSuffix;
    row.randomPropertyId = item.randomPropertyId;
    row.slot = item.slot;
    row.type = item.slotType;
}

} // namespace

const LootFrame::Row* LootFrame::row(int index, bool* isMoney) const {
    if (isMoney != nullptr) {
        *isMoney = false;
    }
    if (m_guid == 0 || index < 0) {
        return nullptr;
    }
    if (m_money != 0) {
        if (index == 0) {
            if (isMoney != nullptr) {
                *isMoney = true;
            }
            return nullptr;
        }
        --index;
    }
    return std::cmp_less(index, kRows) ? &m_rows[static_cast<std::size_t>(index)] : nullptr;
}

int LootFrame::count() const {
    if (m_guid == 0) {
        return 0;
    }
    int last = 0;
    for (std::size_t i = 0; i < kRows; ++i) {
        if (m_rows[i].itemId != 0) {
            last = static_cast<int>(i) + 1;
        }
    }
    return last + (m_money != 0 ? 1 : 0);
}

void LootFrame::reset(std::vector<Event>& events) {
    if (m_guid == 0) {
        return;
    }
    m_guid = 0;
    m_money = 0;
    m_type = 0;
    m_rows = {};
    m_pending = 0;
    m_confirming = -1;
    m_openedFired = false;
    events.push_back({.name = "LOOT_CLOSED", .args = {}});
}

bool LootFrame::anythingLeft(const GameWorld& world) const {
    // orig: LootFrame_HasLootLeft 0x00588EB0 - the loot object is there and money or an item is left.
    if (m_guid == 0 || world.objects().find(m_guid) == nullptr) {
        return false;
    }
    return m_money > 0 || std::ranges::any_of(m_rows, [](const Row& r) { return r.itemId != 0; });
}

void LootFrame::openFrom(GameWorld& world, const GameWorld::Loot& loot) {
    // orig: LootFrame_Open 0x005896B0 - the rows packed to the front; the ones the item cache lacks wait for it.
    m_guid = loot.guid;
    m_money = loot.money;
    m_type = loot.type;
    m_rows = {};
    m_pending = 0;
    m_confirming = -1;
    m_openedFired = false;
    std::size_t next = 0;
    for (const auto& item : loot.slots) {
        if (item && item->itemId != 0 && next < kRows) {
            fill(m_rows[next++], *item);
        }
    }
    for (std::size_t i = 0; i < next; ++i) {
        m_rows[i].pending = world.item(m_rows[i].itemId) == nullptr;
        m_pending += m_rows[i].pending ? 1 : 0;
    }
}

void LootFrame::refill(GameWorld& world, std::size_t index, const net::LootItem& item, std::vector<Event>& events) {
    Row& r = m_rows[index];
    fill(r, item);
    r.pending = r.changed = world.item(r.itemId) == nullptr;
    m_pending += r.pending ? 1 : 0;
    if (!r.pending) {
        events.push_back({.name = "LOOT_SLOT_CHANGED", .args = {static_cast<double>(eventRow(index))}});
    }
}

void LootFrame::follow(GameWorld& world, const GameWorld::Loot& loot, std::vector<Event>& events) {
    // The server took the money (SMSG_LOOT_CLEAR_MONEY, orig 0x00589100): the row stays, as -1.
    if (m_money > 0 && loot.money == 0) {
        m_money = -1;
        events.push_back({.name = "LOOT_SLOT_CLEARED", .args = {1.0}});
    }
    for (std::size_t i = 0; i < kRows; ++i) {
        Row& r = m_rows[i];
        if (r.itemId == 0) {
            continue;
        }
        const auto& now = loot.slots[r.slot];
        if (!now || now->itemId == 0) {
            // SMSG_LOOT_REMOVED (orig: 0x00589920): the row empties where it is.
            events.push_back({.name = "LOOT_SLOT_CLEARED", .args = {static_cast<double>(eventRow(i))}});
            m_pending -= r.pending ? 1 : 0;
            r = Row{};
        } else if (!sameItem(r, *now)) {
            refill(world, i, *now, events); // SMSG_LOOT_SLOT_CHANGED (orig: 0x00589A30): the same row
        }
    }
    // A slot the window did not have (a change into an empty slot) goes into the first free row.
    for (const auto& item : loot.slots) {
        const auto has = [&](const Row& r) { return r.itemId != 0 && item && r.slot == item->slot; };
        if (!item || item->itemId == 0 || std::ranges::any_of(m_rows, has)) {
            continue;
        }
        const auto* free = std::ranges::find_if(m_rows, [](const Row& r) { return r.itemId == 0; });
        if (free != m_rows.end()) {
            refill(world, static_cast<std::size_t>(free - m_rows.begin()), *item, events);
        }
    }
}

void LootFrame::cacheAnswered(GameWorld& world, std::vector<Event>& events) {
    // The item cache answering (orig: 0x00589460): a changed row reports, and the window opens once all are in.
    for (std::size_t i = 0; i < kRows; ++i) {
        Row& r = m_rows[i];
        if (r.pending && world.item(r.itemId) != nullptr) {
            r.pending = false;
            --m_pending;
            if (std::exchange(r.changed, false)) {
                events.push_back({.name = "LOOT_SLOT_CHANGED", .args = {static_cast<double>(eventRow(i))}});
            }
        }
    }
    if (m_pending <= 0 && !m_openedFired) {
        m_openedFired = true;
        if (world.autoLoot()) {
            takeAll(world, events);
        } else {
            events.push_back({.name = "LOOT_OPENED", .args = {0.0}});
        }
    }
}

std::vector<LootFrame::Event> LootFrame::sync(GameWorld& world) {
    std::vector<Event> events;
    const auto loot = world.loot();
    // A window that went (released, or the server's answer for another guid) closes ours; a new one opens.
    if (m_guid != 0 && (!loot.has_value() || loot->guid != m_guid)) {
        reset(events);
    }
    if (!loot.has_value()) {
        return events;
    }
    if (m_guid == 0) {
        openFrom(world, *loot);
    } else {
        follow(world, *loot, events);
        // Emptied: closed and released (orig: 0x00589920 -> LootFrame_Close(1, 0, 0)).
        if (!anythingLeft(world)) {
            log::debug("ui: loot {:#x} has nothing left (or is gone): closed", m_guid);
            world.closeLoot();
            reset(events);
            return events;
        }
    }
    cacheAnswered(world, events);
    return events;
}

void LootFrame::takeAll(GameWorld& world, std::vector<Event>& events) {
    // orig: 0x00588F90(0) - the money, every item free to take (type 0 or 4), the first bind-on-pickup one asked
    // about instead; then closed when nothing is left, else shown (LOOT_OPENED 1).
    if (m_money > 0) {
        world.lootMoney();
    }
    bool asked = false;
    for (std::size_t i = 0; i < kRows; ++i) {
        const Row& r = m_rows[i];
        if (r.itemId == 0 || (r.type != 0 && r.type != kSlotOwner)) {
            continue;
        }
        const auto* item = world.item(r.itemId);
        if (item != nullptr && asksToBind(*item, r.type)) {
            if (!asked) {
                asked = true;
                m_confirming = static_cast<int>(i);
                events.push_back({.name = "LOOT_BIND_CONFIRM", .args = {static_cast<double>(eventRow(i))}});
            }
            continue;
        }
        world.lootItem(r.slot);
    }
    // The money and items go when the server says so; until then the window counts them as left.
    if (!anythingLeft(world)) {
        world.closeLoot();
        reset(events);
        return;
    }
    events.push_back({.name = "LOOT_OPENED", .args = {1.0}});
}

std::vector<LootFrame::Event> LootFrame::take(GameWorld& world, int index) {
    std::vector<Event> events;
    if (world.objects().find(world.player()) == nullptr) {
        return events;
    }
    bool isMoney = false;
    const Row* r = row(index, &isMoney);
    if (isMoney) {
        if (m_money < 1) {
            return events;
        }
        world.lootMoney();
        m_money = -1;
        events.push_back({.name = "LOOT_SLOT_CLEARED", .args = {1.0}});
        if (!anythingLeft(world)) {
            world.closeLoot();
            reset(events);
        }
        return events;
    }
    if (r == nullptr || r->itemId == 0) {
        return events;
    }
    // Roll (1) and locked (3) rows show an error (0x1BB, 0x252, fired by the Lua LootSlot wrapper); a master
    // looter's (2) opens the candidate list; an item the cache lacks does nothing.
    if (r->type == 1 || r->type == 3) {
        return events;
    }
    if (r->type == 2) {
        events.push_back({.name = "OPEN_MASTER_LOOT_LIST", .args = {}});
        return events;
    }
    const auto* item = world.item(r->itemId);
    if (item == nullptr) {
        return events;
    }
    if (asksToBind(*item, r->type)) {
        const auto i = static_cast<std::size_t>(r - m_rows.data());
        m_confirming = static_cast<int>(i);
        events.push_back({.name = "LOOT_BIND_CONFIRM", .args = {static_cast<double>(eventRow(i))}});
        return events;
    }
    world.lootItem(r->slot);
    return events;
}

void LootFrame::confirm(GameWorld& world, int index) {
    bool isMoney = false;
    const Row* r = row(index, &isMoney);
    if (r == nullptr || isMoney || world.objects().find(world.player()) == nullptr) {
        return;
    }
    if (static_cast<int>(r - m_rows.data()) == m_confirming && r->itemId != 0) {
        world.lootItem(r->slot);
        m_confirming = -1;
    }
}

std::vector<LootFrame::Event> LootFrame::close(GameWorld& world) {
    std::vector<Event> events;
    if (m_guid != 0) {
        world.closeLoot();
        reset(events);
    }
    return events;
}

} // namespace ow::ui
