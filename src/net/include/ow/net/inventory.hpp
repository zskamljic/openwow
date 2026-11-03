#pragma once

// Moving and equipping items (T-0332; docs/protocol/items.md "Moving items"). A bag in these packets is the
// inventory slot of the bag item (19..22, 67..73 for the bank's), or 255 for the player's own slots
// (Player_BagIndexOf); a slot counts inside it.

#include <cstdint>
#include <expected>
#include <span>
#include <string>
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

} // namespace ow::net
