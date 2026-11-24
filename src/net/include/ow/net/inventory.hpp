#pragma once

// Moving and equipping items (T-0332; docs/protocol/items.md "Moving items"). A bag in these packets is the
// inventory slot of the bag item (19..22, 67..73 for the bank's), or 255 for the player's own slots
// (Player_BagIndexOf); a slot counts inside it.

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::net {

// The player's own slots, as a bag in the packets.
inline constexpr std::uint8_t kPlayerBag = 255;

// CMSG_SWAP_INV_ITEM (0x10D; 0x006DF890 when both slots are the player's): u8 destination, u8 source.
[[nodiscard]] std::vector<std::uint8_t> buildSwapInvItem(std::uint8_t dstSlot, std::uint8_t srcSlot);
// CMSG_SWAP_ITEM (0x10C; 0x006DF890 otherwise): u8 destination bag, u8 destination slot, u8 source bag, u8 source slot.
[[nodiscard]] std::vector<std::uint8_t> buildSwapItem(std::uint8_t dstBag, std::uint8_t dstSlot, std::uint8_t srcBag,
                                                      std::uint8_t srcSlot);
// CMSG_AUTOSTORE_BAG_ITEM (0x10B; 0x006DBAE0): u8 source bag, u8 source slot, u8 destination bag - the first free slot
// in it.
[[nodiscard]] std::vector<std::uint8_t> buildAutoStoreBagItem(std::uint8_t srcBag, std::uint8_t srcSlot,
                                                              std::uint8_t dstBag);
// CMSG_AUTOEQUIP_ITEM (0x10A): u8 bag, u8 slot of the item to put on.
[[nodiscard]] std::vector<std::uint8_t> buildAutoEquipItem(std::uint8_t bag, std::uint8_t slot);

// CMSG_OPEN_ITEM (0xAC, 0x006DCD70): u8 bag, u8 slot of the item to open (ITEM_FLAG_HAS_LOOT).
[[nodiscard]] std::vector<std::uint8_t> buildOpenItem(std::uint8_t bag, std::uint8_t slot);
// CMSG_SET_AMMO (0x268, in 0x006DFC40): u32 the ammunition's item entry.
[[nodiscard]] std::vector<std::uint8_t> buildSetAmmo(std::uint32_t entry);

// SMSG_INVENTORY_CHANGE_FAILURE (0x112, in 0x006E2E90): u8 error (0: nothing follows, the client stops there), the
// two items' u64 guids and a u8 (the bag's family); then error 1 and 0x57 a u32 required level, 0x51 a u64, u32, u64,
// 0x54/0x55/0x59 a u32 item limit category. The client shows the error's text and unlocks both items.
struct InventoryChangeFailure {
    std::uint8_t error = 0;
    std::uint64_t item1 = 0, item2 = 0;
    std::uint8_t bagSubclass = 0;
    std::uint32_t extra = 0; // the required level or the limit category, when the error carries one
};
[[nodiscard]] std::expected<InventoryChangeFailure, std::string>
parseInventoryChangeFailure(std::span<const std::uint8_t> payload);
// The game error the client shows for a failure's error (orig: 0x00753BB0 -> the error table 0x00AC8AF0): its
// GlobalStrings name, every one a UI_ERROR_MESSAGE (display kind 2); empty for the errors that show nothing (0,
// 0x51, 0x53). An error the client's switch does not name is ERR_BAG_FULL (its default), as is anything past 0x5B.
// ERR_CANT_EQUIP_LEVEL_I (1) and ERR_PURCHASE_LEVEL_TOO_LOW (0x57) take the failure's level (%d); the limit
// category errors (0x54, 0x55, 0x59) take ItemLimitCategory.dbc's name and count.
[[nodiscard]] std::string_view inventoryErrorKey(std::uint8_t error);

// CMSG_ITEM_TEXT_QUERY (orig: 0x006D5C90 sends opcode 0xAD with the item's u64 guid).
[[nodiscard]] std::vector<std::uint8_t> buildItemTextQuery(std::uint64_t item);
// SMSG_ITEM_TEXT_QUERY_RESPONSE (0x244, handler 0x00635A40): u8 flag (0: the guid and a NUL-terminated text
// follow, 1: the item has no text, the handler stops at the flag - AzerothCore's HandleItemTextQuery), u64 guid,
// char[8000]. Page breaks and the next-page flag come from PageText.dbc, not from this packet.
struct ItemTextResponse {
    bool more = false;
    std::uint64_t item = 0;
    std::string text;
};
[[nodiscard]] std::expected<ItemTextResponse, std::string> parseItemTextResponse(std::span<const std::uint8_t> payload);

} // namespace ow::net
