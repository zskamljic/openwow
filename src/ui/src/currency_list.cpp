/// @file currency_list.cpp
/// The currency tab's list (CurrencyTypes.cpp in the client; docs/re/skills.md "The currency list").

#include "ow/ui/currency_list.hpp"

#include "ow/core/client_qsort.hpp"
#include "ow/core/cvar.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/quest_text.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>

namespace ow::ui {

namespace {

namespace schema = db::schema;
namespace uf = net::uf;

constexpr std::uint32_t kCurrencyItemClass = 10; // the item class whose moves and stacks rebuild the list
constexpr int kTokenSlotsStart = 118;            // 0x76..0x95: the currency token slots (0x005D9912)
/// 0x00C1E960 holds 0x8E8 bytes: 95 entries. The client does not bound it; the data has 26 currencies.
constexpr std::size_t kMaxEntries = 95;

std::uint32_t mask(const core::CVarRegistry* cvars, std::string_view name) {
    const core::CVar* cvar = cvars != nullptr ? cvars->find(name) : nullptr;
    return cvar != nullptr ? static_cast<std::uint32_t>(cvar->getInt()) : 0u;
}
std::array<std::uint32_t, 2> masks(const core::CVarRegistry* cvars, std::string_view first, std::string_view second) {
    return {mask(cvars, first), mask(cvars, second)};
}

bool isCurrencyItem(const GameWorld& world, const object::Object* item) {
    const net::ItemStats* stats = item != nullptr ? world.item(item->u32(uf::OBJECT_FIELD_ENTRY)) : nullptr;
    return stats != nullptr && stats->itemClass == kCurrencyItemClass;
}

} // namespace

std::optional<std::pair<std::size_t, std::uint32_t>> currencyBitMask(std::uint32_t bit) {
    if (bit < 1 || bit > 64) {
        return std::nullopt;
    }
    return std::pair{static_cast<std::size_t>((bit - 1) / 32), 1u << ((bit - 1) % 32)};
}

void CurrencyList::loadCategories(const db::Database& db) {
    using C = schema::CurrencyCategory;
    m_categoriesFor = &db;
    m_categories.clear();
    const auto rows = db.table<C>();
    if (!rows) {
        return;
    }
    for (const auto row : rows->get()) {
        m_categories.push_back(Category{
            .id = row.getUInt32(C::kId),
            .name = std::string(row.getString(C::kName)),
            .flags = row.getUInt32(C::kFlags),
        });
    }
    // 0x005AFC40: flag bit 0 last, then by name (the client's qsort).
    core::clientQsort(std::span{m_categories}, [](const Category& a, const Category& b) {
        const int flags = static_cast<int>(a.flags & 1) - static_cast<int>(b.flags & 1);
        return flags != 0 ? flags : compareText(a.name, b.name);
    });
    m_entries.clear();
}

/// The player's known currencies and the unused / backpack CVars, two 32-bit words each.
struct CurrencyList::Masks {
    std::array<std::uint32_t, 2> known{}, unused{}, backpack{};
};

/// 0x005AFE30: category `ci` gets a header when one of its currencies is known, or (the last) one is marked unused.
bool CurrencyList::hasEntries(const db::Database& db, std::size_t ci, const Masks& m) const {
    using T = schema::CurrencyTypes;
    const bool last = ci + 1 == m_categories.size();
    // The store's iterator is no std iterator (no std::any_of); the records by index.
    const db::DbcFile* file = db.table<T>()->get().file();
    for (std::uint32_t i = 0; file != nullptr && i < file->recordCount(); ++i) {
        const auto row = file->record(i);
        const auto b = currencyBitMask(row.getUInt32(T::kBitIndex));
        if (b && ((row.getUInt32(T::kCategoryId) == m_categories[ci].id && (m.known.at(b->first) & b->second) != 0) ||
                  (last && (m.unused.at(b->first) & b->second) != 0))) {
            return true;
        }
    }
    return false;
}

/// Category `ci`'s known currencies in record order (the last category's the unused ones, the others' the rest),
/// then sorted by item name (0x005AFF10: an entry without its item's record after those with one).
void CurrencyList::addEntries(const GameWorld& world, const db::Database& db, std::size_t ci, const Masks& m) {
    using T = schema::CurrencyTypes;
    const bool last = ci + 1 == m_categories.size();
    const std::size_t first = m_entries.size();
    for (const auto row : db.table<T>()->get()) {
        const auto b = currencyBitMask(row.getUInt32(T::kBitIndex));
        if (!b || (m.known.at(b->first) & b->second) == 0 || m_entries.size() >= kMaxEntries) {
            continue;
        }
        const bool isUnused = (m.unused.at(b->first) & b->second) != 0;
        if (last != isUnused || (!last && row.getUInt32(T::kCategoryId) != m_categories[ci].id)) {
            continue;
        }
        const std::uint32_t item = row.getUInt32(T::kItemId);
        const net::ItemStats* stats = world.item(item); // asks the server; 0x005B0660 rebuilds when it answers
        if (stats == nullptr) {
            m_waiting.push_back(item);
        }
        m_entries.push_back(Entry{
            .name = stats != nullptr ? std::optional{stats->name} : std::nullopt,
            .itemId = item,
            .category = row.getUInt32(T::kCategoryId),
            .watched = (m.backpack.at(b->first) & b->second) != 0,
        });
    }
    // 0x005AFF10: without a's record 1 when b has one (else 0); with a's but not b's -1; else by name.
    const auto order = [](const Entry& a, const Entry& b) {
        if (!a.name) {
            return b.name ? 1 : 0;
        }
        if (!b.name) {
            return -1;
        }
        return compareText(*a.name, *b.name);
    };
    core::clientQsort(std::span{m_entries}.subspan(first), order);
}

void CurrencyList::rebuild(const GameWorld& world, const core::CVarRegistry* cvars) {
    m_entries.clear();
    m_waiting.clear();
    const db::Database* db = world.database();
    const object::Object* player = world.objects().find(world.player());
    if (db == nullptr || player == nullptr) {
        return;
    }
    if (m_categoriesFor != db) {
        loadCategories(*db);
    }
    if (!db->table<schema::CurrencyTypes>() || m_categories.empty()) {
        return;
    }
    const Masks m{
        .known = {player->u32(uf::PLAYER_FIELD_KNOWN_CURRENCIES), player->u32(uf::PLAYER_FIELD_KNOWN_CURRENCIES + 1)},
        .unused = masks(cvars, "currencyTokensUnused1", "currencyTokensUnused2"),
        .backpack = masks(cvars, "currencyTokensBackpack1", "currencyTokensBackpack2"),
    };
    for (std::size_t ci = 0; ci < m_categories.size() && m_entries.size() < kMaxEntries; ++ci) {
        const Category& category = m_categories[ci];
        if (!hasEntries(*db, ci, m)) {
            continue;
        }
        m_entries.push_back(Entry{
            .name = category.name,
            .category = category.id,
            .header = true,
            .expanded = category.expanded,
        });
        if (category.expanded) {
            addEntries(world, *db, ci, m);
        }
    }
}

bool CurrencyList::sync(const GameWorld& world, const core::CVarRegistry* cvars) {
    const object::Object* player = world.objects().find(world.player());
    if (player == nullptr) {
        m_player = 0;
        m_slots.clear();
        m_stacks.clear();
        return false;
    }
    bool changed = player->guid() != m_player; // GameUI_EnterWorld (0x00528299)
    m_player = player->guid();

    // Player_OnInvSlotFieldChanged (0x005D9790, the test at 0x005D98F0): a slot whose old or new item is class
    // 10, or a token slot.
    m_slots.resize(invslot::kCount);
    for (int slot = 0; slot < invslot::kCount; ++slot) {
        const auto guid = player->u64(static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * slot)));
        auto& [lastGuid, lastIsCurrency] = m_slots[static_cast<std::size_t>(slot)];
        const bool isCurrency = isCurrencyItem(world, world.objects().find(guid));
        if (guid != lastGuid && (lastIsCurrency || isCurrency || slot >= kTokenSlotsStart)) {
            changed = true;
        }
        lastGuid = guid;
        lastIsCurrency = isCurrency;
    }

    // Item_OnStackCountChanged (0x00707832): our item of class 10 whose stack changed.
    m_stacksNow.clear();
    world.objects().forEach([&](const object::Object& o) {
        if ((o.type() == net::ObjectTypeId::Item || o.type() == net::ObjectTypeId::Container) &&
            o.u64(uf::ITEM_FIELD_OWNER) == m_player && isCurrencyItem(world, &o)) {
            m_stacksNow.emplace_back(o.guid(), o.u32(uf::ITEM_FIELD_STACK_COUNT));
        }
    });
    std::ranges::sort(m_stacksNow);
    for (const auto& [guid, count] : m_stacksNow) {
        const auto it = std::ranges::lower_bound(m_stacks, guid, {}, &std::pair<std::uint64_t, std::uint32_t>::first);
        if (it != m_stacks.end() && it->first == guid && it->second != count) {
            changed = true;
        }
    }
    std::swap(m_stacks, m_stacksNow);

    // The callback the rebuild gave DBCache_ItemStats_GetRecord (0x005B0660): one of its records arrived.
    changed =
        changed || std::ranges::any_of(m_waiting, [&](std::uint32_t item) { return world.item(item) != nullptr; });
    if (changed) {
        rebuild(world, cvars);
    }
    return changed;
}

const CurrencyList::Entry* CurrencyList::entry(int index) const {
    return index >= 0 && index < size() ? &m_entries[static_cast<std::size_t>(index)] : nullptr;
}

bool CurrencyList::unused(int index, const GameWorld& world, const core::CVarRegistry* cvars) const {
    const Entry* e = entry(index);
    if (e == nullptr) {
        return false;
    }
    if (e->header) {
        return !m_categories.empty() && e->category == m_categories.back().id;
    }
    const auto bit = currencyBit(index, world);
    const auto b = bit ? currencyBitMask(*bit) : std::nullopt;
    return b && (masks(cvars, "currencyTokensUnused1", "currencyTokensUnused2").at(b->first) & b->second) != 0;
}

void CurrencyList::setExpanded(int index, bool expanded) {
    const Entry* e = entry(index);
    if (e == nullptr || !e->header) {
        return;
    }
    if (const auto it = std::ranges::find(m_categories, e->category, &Category::id); it != m_categories.end()) {
        it->expanded = expanded;
    }
}

std::optional<std::uint32_t> CurrencyList::currencyBit(int index, const GameWorld& world) const {
    using T = schema::CurrencyTypes;
    const Entry* e = entry(index);
    const db::Database* db = world.database();
    if (e == nullptr || e->header || db == nullptr) {
        return std::nullopt;
    }
    const auto types = db->table<T>();
    if (!types) {
        return std::nullopt;
    }
    for (const auto row : types->get()) {
        if (row.getUInt32(T::kItemId) == e->itemId) {
            const std::uint32_t bit = row.getUInt32(T::kBitIndex);
            return currencyBitMask(bit) ? std::optional{bit} : std::nullopt;
        }
    }
    return std::nullopt;
}

} // namespace ow::ui
