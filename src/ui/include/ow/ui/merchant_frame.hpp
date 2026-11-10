#pragma once
/// @file merchant_frame.hpp
/// The client's vendor window state (MerchantFrame.cpp; T-0336, docs/re/merchant.md): the vendor (0x00BFA3E8), its
/// goods (0x00BF9128, 150 rows), the buyback slots sorted by when they were sold (0x00BF90F8) and the item lookups
/// still out (0x00BFA3F8), as FrameXML's MerchantFrame reads them through GetMerchantItemInfo and friends. Its
/// events are MERCHANT_SHOW, MERCHANT_UPDATE and MERCHANT_CLOSED.
///
/// The session hands the packets over (GameWorld::takeMerchant); sync() runs them through the client's handlers
/// once a frame, keeps the buyback list in step with the player's fields and closes the window the way the
/// client's per-frame check does.

#include "ow/net/merchant.hpp"
#include "ow/net/query.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ow::ui {

class GossipFrame;

class MerchantFrame {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    /// The buyback slots are inventory slots 74..85 (PLAYER_FIELD_VENDORBUYBACK_SLOT_1 onwards).
    static constexpr int kFirstBuybackSlot = 74;
    static constexpr int kBuybackSlots = 12;
    static constexpr std::size_t kBuybackFields = 24; ///< the prices and the times

    /// Once a frame: the packets the session got, the item lookups answered, the buyback list, and the window's
    /// checks (0x0051FDE0). Returns the events, in order.
    std::vector<Event> sync(GameWorld& world, GossipFrame& gossip);

    /// The vendor whose window is open (0x00BFA3E8); 0 for none.
    [[nodiscard]] std::uint64_t vendor() const { return m_vendor; }
    /// GetMerchantNumItems (orig: 0x005841D0): the rows the list had (0 once closed).
    [[nodiscard]] int itemCount() const { return static_cast<int>(m_items.size()); }
    /// The row at `index` (0-based; 0x00584080 and the getters' checks): null outside the list, with no vendor or
    /// for a row with no item.
    [[nodiscard]] const net::MerchantItem* item(int index) const;
    /// The itemcache record for `entry` (0x00584680): a record not cached yet counts as a lookup out, and when the
    /// last lookup out is answered MERCHANT_UPDATE fires.
    const net::ItemStats* lookup(const GameWorld& world, std::uint32_t entry);
    /// The buyback slots holding an item, oldest sale first (0x00584BB0): inventory slots 74..85.
    [[nodiscard]] const std::vector<int>& buyback() const { return m_buyback; }

    /// CloseMerchant (orig: 0x00584600): the "npc" unit released, MERCHANT_CLOSED.
    std::vector<Event> close(GameWorld& world);

private:
    void onList(GameWorld& world, GossipFrame& gossip, const net::ListInventory& list, std::vector<Event>& events);
    void onBuyFailed(GameWorld& world, const net::BuyFailed& failed, std::vector<Event>& events);
    static void onSold(GameWorld& world, const net::SellItem& sold);
    void show(GameWorld& world, GossipFrame& gossip, const net::ListInventory& list, std::vector<Event>& events);
    /// 0x005840E0: a row's stock changed; MERCHANT_UPDATE for the open vendor.
    void setStock(std::uint64_t vendor, std::uint32_t slot, std::uint32_t stock, std::vector<Event>& events);
    void closed(std::vector<Event>& events);
    /// 0x00584BB0 when the buyback prices or times changed (or the player first appears).
    void syncBuyback(const GameWorld& world, std::vector<Event>& events);

    std::uint64_t m_vendor = 0;
    std::vector<net::MerchantItem> m_items;
    std::uint64_t m_listVendor = 0;            ///< 0x00C9EA90: the last list's vendor, for SMSG_BUY_ITEM/_FAILED
    std::vector<net::MerchantItem> m_listRows; ///< 0x00C9D7D0: the last list's rows as the packet gave them
    std::vector<std::uint32_t> m_pending;      ///< the lookups out (0x00BFA3F8 counts them)
    std::vector<int> m_buyback;
    std::optional<std::array<std::uint32_t, kBuybackFields>> m_buybackFields; ///< prices, then times
    std::uint64_t m_held = 0;                                                 ///< the "npc" unit the window set
};

/// UNIT_NPC_FLAGS 0x1000: the vendor repairs (CanMerchantRepair, 0x005845B0).
inline constexpr std::uint32_t kNpcFlagRepair = 0x1000;
/// Whether `vendor` is a unit that repairs (orig: 0x005845B0).
[[nodiscard]] bool canRepair(const GameWorld& world, std::uint64_t vendor);
/// Whether `item` is one the vendor's repair looks at (GetRepairAllCost's test): not ITEM_FIELD_FLAGS 0x8 and with a
/// maximum durability.
[[nodiscard]] bool repairable(const object::Object& item);
/// What repairing `item` costs at `vendor` (orig: 0x00584B20 over 0x00708540): the durability lost times the
/// DurabilityCosts column of its item level and class (weapon or armor subclass) times DurabilityQuality's
/// multiplier, at least 1 when anything is lost; then the vendor's reputation discount (0x007279A0: the vendor's
/// reaction to us when its faction has reputation - friendly 5%, honored 10%, revered 15%, exalted 20%). 0 when it
/// needs no repair, is not a weapon or armor, or its record is not cached.
[[nodiscard]] std::uint32_t repairCost(const GameWorld& world, std::uint64_t vendor, const object::Object& item);

} // namespace ow::ui
