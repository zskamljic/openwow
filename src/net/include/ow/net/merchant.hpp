#pragma once

// Vendors and trainers: the goods a vendor lists, buying, selling, buying back and repairing, and the services a
// trainer teaches. The layouts are the client's readers (the dispatchers 0x006DEFA0 and 0x006D8410); what the
// client does with them is ui::MerchantFrame's and ui::TrainerFrame's. See docs/protocol/merchant.md.

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace ow::net {

// The client's packet table 0x00C9D7D0 and the window's copy 0x00BF9128 hold 150 rows of 0x20 bytes; a count
// of 151 or more is a fatal error in the client (0x008889B0).
inline constexpr std::size_t kMaxMerchantItems = 150;
// The trainer greeting's buffer (0x0047B480 with 0x800).
inline constexpr std::size_t kTrainerGreetingCap = 0x800;
// SMSG_LIST_INVENTORY's stock for an item the vendor never runs out of.
inline constexpr std::uint32_t kUnlimitedStock = 0xFFFFFFFF;

// A row of the vendor's goods, as the client keeps it (0x20 bytes, offsets in the window's copy).
struct MerchantItem {
    std::uint32_t slot = 0;         // the vendor's slot, 1-based; CMSG_BUY_ITEM and SMSG_BUY_ITEM name it (+0)
    std::uint32_t item = 0;         // (+4)
    std::uint32_t displayId = 0;    // the icon (+8)
    std::uint32_t stock = 0;        // how many are left; kUnlimitedStock for no limit (+0xC)
    std::uint32_t price = 0;        // copper (+0x10)
    std::uint32_t durability = 0;   // (+0x14)
    std::uint32_t buyCount = 0;     // how many one purchase gives (+0x18)
    std::uint32_t extendedCost = 0; // ItemExtendedCost.dbc (+0x1C)
};

// SMSG_LIST_INVENTORY (orig: 0x006D9960). With no rows the packet carries an error byte: 0 "Vendor has no
// inventory" (the window still opens, empty), 1 "I don't think he likes you very much", 2 "You are too far
// away", 3 "Vendor is dead", 4 "You can't shop while dead." (console lines).
struct ListInventory {
    std::uint64_t vendor = 0;
    std::vector<MerchantItem> items;
    std::uint8_t error = 0xFF; // only read when there are no rows; 0xFF when there was none to read
};

// SMSG_BUY_ITEM (orig: 0x006CDD10): the slot's new stock.
struct BuyItem {
    std::uint64_t vendor = 0;
    std::uint32_t slot = 0;
    std::uint32_t stock = 0;
    std::uint32_t count = 0;
};

// SMSG_BUY_FAILED (orig: 0x006CDBA0).
struct BuyFailed {
    std::uint64_t vendor = 0;
    std::uint32_t item = 0;
    std::uint8_t error = 0;
};

// SMSG_SELL_ITEM (orig: 0x006D1540): error 0 is no error.
struct SellItem {
    std::uint64_t vendor = 0;
    std::uint64_t item = 0;
    std::uint8_t error = 0;
};

using MerchantPacket = std::variant<ListInventory, BuyItem, BuyFailed, SellItem>;

// A trainer's service as the packet gives it (the per-field arrays 0x006D12C0 reads; the client's row offsets).
struct TrainerService {
    std::uint32_t spell = 0;                     // (+0)
    std::uint8_t state = 0;                      // 0 available, 1 unavailable, 2 used (+0x30)
    std::uint32_t cost = 0;                      // copper (+8)
    std::uint32_t profDialog = 0;                // GetTrainerServiceCost's second value (+0xC)
    std::uint32_t profButton = 0;                // its third (+0x10)
    std::uint8_t level = 0;                      // (+0x14)
    std::uint32_t skill = 0;                     // the skill it needs (+0x18)
    std::uint32_t skillValue = 0;                // at least this (+0x1C)
    std::array<std::uint32_t, 3> abilities = {}; // spells it needs (+0x24..+0x2C)
};

// SMSG_TRAINER_LIST (orig: 0x006D12C0).
struct TrainerList {
    std::uint64_t trainer = 0;
    std::uint32_t type = 0; // 2: a profession trainer (IsTradeskillTrainer)
    std::vector<TrainerService> services;
    std::string greeting;
};

// SMSG_TRAINER_BUY_FAILED (orig: 0x006D8410): reason 0 unavailable, 1 not enough money, 2 not enough skill
// points; the client writes a console line and nothing else.
struct TrainerBuyFailed {
    std::uint64_t trainer = 0;
    std::uint32_t spell = 0;
    std::uint32_t reason = 0;
};

using TrainerPacket = std::variant<TrainerList, TrainerBuyFailed>;

[[nodiscard]] std::expected<ListInventory, std::string> parseListInventory(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<BuyItem, std::string> parseBuyItem(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<BuyFailed, std::string> parseBuyFailed(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<SellItem, std::string> parseSellItem(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<TrainerList, std::string> parseTrainerList(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<TrainerBuyFailed, std::string> parseTrainerBuyFailed(std::span<const std::uint8_t> payload);

// CMSG_LIST_INVENTORY / CMSG_TRAINER_LIST: u64 npc.
[[nodiscard]] std::vector<std::uint8_t> buildNpcGuid(std::uint64_t npc);
// CMSG_BUY_ITEM (orig: 0x006D2DE0): vendor, the row's item and slot, how many purchases, then u8 1.
[[nodiscard]] std::vector<std::uint8_t> buildBuyItem(std::uint64_t vendor, std::uint32_t item, std::uint32_t slot,
                                                     std::uint32_t count);
// CMSG_SELL_ITEM (orig: 0x006D2D40): count 0 sells the whole stack.
[[nodiscard]] std::vector<std::uint8_t> buildSellItem(std::uint64_t vendor, std::uint64_t item, std::uint32_t count);
// CMSG_BUYBACK_ITEM (orig: 0x005855C0): the buyback slot as an inventory slot, 74..85.
[[nodiscard]] std::vector<std::uint8_t> buildBuybackItem(std::uint64_t vendor, std::uint32_t slot);
// CMSG_REPAIR_ITEM (orig: 0x005D8650, 0x00585C90): item 0 repairs everything; guildBank pays from the guild bank.
[[nodiscard]] std::vector<std::uint8_t> buildRepairItem(std::uint64_t vendor, std::uint64_t item, bool guildBank);
// CMSG_TRAINER_BUY_SPELL (orig: 0x00594DA0).
[[nodiscard]] std::vector<std::uint8_t> buildTrainerBuySpell(std::uint64_t trainer, std::uint32_t spell);

} // namespace ow::net
