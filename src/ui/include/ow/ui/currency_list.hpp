#pragma once
/// @file currency_list.hpp
/// The currency tab's list (orig: CurrencyTypes.cpp, docs/re/skills.md "The currency list"): the player's known
/// currencies under CurrencyCategory.dbc headers, the last header ("Unused") holding the ones the player marked
/// unused. The client keeps it in globals (categories 0x00C1F248, count 0x00C1F448; entries 0x00C1E960, count
/// 0x00C1F44C) and rebuilds it when a Lua setter changes it, on entering the world, when a currency item moves or
/// its stack changes, and when an item record it asked for arrives; this class is the same state.

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ow::core {
class CVarRegistry;
}
namespace ow::db {
class Database;
}

namespace ow::ui {

class GameWorld;

class CurrencyList {
public:
    /// One entry (orig: 0x18 bytes at 0x00C1E960).
    struct Entry {
        std::optional<std::string> name; ///< +0: the category's or the item's name; none before the item is cached
        std::uint32_t itemId = 0;        ///< +4: 0 for a header
        std::uint32_t category = 0;      ///< +8: CurrencyCategory.dbc id
        bool header = false;             ///< +0xC
        bool expanded = false;           ///< +0x10: a header's category is expanded
        bool watched = false;            ///< +0x14: shown on the backpack (currencyTokensBackpack1/2)
    };

    /// Rebuild when the client would (see the file comment); true: fire CURRENCY_DISPLAY_UPDATE (0x005B0660).
    /// Several reasons in one frame give one rebuild and one event.
    bool sync(const GameWorld& world, const core::CVarRegistry* cvars);
    /// 0x005B0030: rebuild from the player's known currencies and the unused/backpack CVars.
    void rebuild(const GameWorld& world, const core::CVarRegistry* cvars);

    [[nodiscard]] int size() const { return static_cast<int>(m_entries.size()); }
    /// The zero-based entry `index`; null past the list.
    [[nodiscard]] const Entry* entry(int index) const;
    /// GetCurrencyListInfo's isUnused (orig: 0x005B04F0): a header is the last category's; an item has its bit in
    /// currencyTokensUnused1/2.
    [[nodiscard]] bool unused(int index, const GameWorld& world, const core::CVarRegistry* cvars) const;

    /// ExpandCurrencyList (orig: 0x005AFCB0): a header's category expanded or collapsed; the caller rebuilds.
    void setExpanded(int index, bool expanded);
    /// The CurrencyTypes.dbc bit (1..64) of item entry `index` (orig: 0x005AFFD0, the row by item id); nullopt for a
    /// header, a row without a bit, or past the list. SetCurrencyUnused / SetCurrencyBackpack flip it in a CVar.
    [[nodiscard]] std::optional<std::uint32_t> currencyBit(int index, const GameWorld& world) const;

private:
    struct Category {
        std::uint32_t id = 0;
        bool expanded = true; ///< +4
        std::string name;     ///< +8
        std::uint32_t flags = 0;
    };
    void loadCategories(const db::Database& db); // 0x005AFD90
    struct Masks;
    [[nodiscard]] bool hasEntries(const db::Database& db, std::size_t ci, const Masks& m) const;
    void addEntries(const GameWorld& world, const db::Database& db, std::size_t ci, const Masks& m);

    std::vector<Category> m_categories;
    const db::Database* m_categoriesFor = nullptr;
    std::vector<Entry> m_entries;

    // sync's view: the player, its slots' items (guid, a class-10 item), its class-10 items' stacks, and the item
    // records the last rebuild asked for.
    std::uint64_t m_player = 0;
    std::vector<std::pair<std::uint64_t, bool>> m_slots;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> m_stacks, m_stacksNow;
    std::vector<std::uint32_t> m_waiting;
};

/// The 2 x 32 bits of a CurrencyTypes bit 1..64: the word and the mask; nullopt outside 1..64.
[[nodiscard]] std::optional<std::pair<std::size_t, std::uint32_t>> currencyBitMask(std::uint32_t bit);

} // namespace ow::ui
