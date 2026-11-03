#pragma once
/// @file loot_frame.hpp
/// The client's loot window as FrameXML's LootFrame reads it (T-0331; docs/re/ui.md "Loot"): the 18 rows at
/// 0x00BFA690, filled by LootFrame_Open (0x005896B0) from the server's loot table, packed to the front (each row
/// keeps the table slot it came from), with the money as row 1 while there is any (and after it was taken, as
/// -1). The Lua functions (GetNumLootItems, GetLootSlotInfo, LootSlot, ...) answer from it, and its events
/// (LOOT_OPENED, LOOT_SLOT_CLEARED, LOOT_SLOT_CHANGED, LOOT_CLOSED, LOOT_BIND_CONFIRM) carry its row numbers.
///
/// The session keeps the server's side by table slot (client::Session::lootWindow, through GameWorld::loot);
/// sync() follows it once a frame and turns what changed into the client's events.

#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ow::ui {

class LootFrame {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args; ///< the slot numbers are Lua numbers, as the client's "%d"
    };
    struct Row {
        bool pending = false; ///< the item cache has not answered yet (+0; LOOT_SLOT_CHANGED waits for it too)
        bool changed = false; ///< pending after a slot change (the client's 0xFB)
        std::uint32_t itemId = 0, displayId = 0, count = 0, randomSuffix = 0, randomPropertyId = 0;
        std::uint8_t slot = 0; ///< the server's table slot (+0x18)
        std::uint8_t type = 0; ///< 0 free, 1 roll, 2 master looter, 3 locked, 4 ours (+0x1C)
    };
    static constexpr std::size_t kRows = 18;

    /// Follows the server's window once a frame (null `world`: nothing). Returns the events, in order.
    std::vector<Event> sync(GameWorld& world);

    [[nodiscard]] bool open() const { return m_guid != 0; }
    [[nodiscard]] std::uint64_t guid() const { return m_guid; }
    /// Copper; -1 once taken (the row stays), 0 for a window without money.
    [[nodiscard]] std::int64_t money() const { return m_money; }
    [[nodiscard]] std::uint8_t type() const { return m_type; }
    /// The row `index` of the Lua functions (0-based: Lua's slot - 1) names: nullptr for the money row, a row
    /// past the 18 or none open. `isMoney` says which.
    [[nodiscard]] const Row* row(int index, bool* isMoney = nullptr) const;
    /// GetNumLootItems (orig: 0x00588190): the last row with an item, plus the money row.
    [[nodiscard]] int count() const;

    /// LootSlot(index) (orig: LootFrame_LootSlot 0x00589140). Money: taken, LOOT_SLOT_CLEARED 1, closed when
    /// nothing is left. An item: roll, locked and master-looted ones are refused by the session; a bind-on-pickup
    /// item (quality > 1, flag 0x800 clear, not ours) asks first (LOOT_BIND_CONFIRM); the rest is asked for.
    std::vector<Event> take(GameWorld& world, int index);
    /// ConfirmLootSlot(index) (orig: 0x00589300): the item LOOT_BIND_CONFIRM asked about.
    void confirm(GameWorld& world, int index);
    /// CloseLoot (orig: LootFrame_Close 0x00523640 -> 0x005896B0(0)): released, LOOT_CLOSED.
    std::vector<Event> close(GameWorld& world);

private:
    void openFrom(GameWorld& world, const GameWorld::Loot& loot);
    /// The server's window changed under an open one: money, removed and changed rows.
    void follow(GameWorld& world, const GameWorld::Loot& loot, std::vector<Event>& events);
    /// Row `index` takes `item` (a slot change); LOOT_SLOT_CHANGED now or once the cache has it.
    void refill(GameWorld& world, std::size_t index, const net::LootItem& item, std::vector<Event>& events);
    /// Pending rows the item cache answered; LOOT_OPENED (or auto-loot) once none is left.
    void cacheAnswered(GameWorld& world, std::vector<Event>& events);
    void reset(std::vector<Event>& events);
    /// Takes everything (orig: 0x00588F90(0), auto-loot); LOOT_OPENED 1 for what is left.
    void takeAll(GameWorld& world, std::vector<Event>& events);
    [[nodiscard]] bool anythingLeft(const GameWorld& world) const;
    [[nodiscard]] int eventRow(std::size_t row) const { return static_cast<int>(row) + (m_money != 0 ? 2 : 1); }

    std::uint64_t m_guid = 0;
    std::int64_t m_money = 0;
    std::uint8_t m_type = 0;
    std::array<Row, kRows> m_rows{};
    int m_pending = 0;          ///< rows waiting for the item cache (0x00BFA688)
    int m_confirming = -1;      ///< the row LOOT_BIND_CONFIRM asked about (0x00ACEE24)
    bool m_openedFired = false; ///< LOOT_OPENED went out for this window
};

} // namespace ow::ui
