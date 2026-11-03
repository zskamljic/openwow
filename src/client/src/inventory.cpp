/// @file inventory.cpp
/// Moving and equipping items (T-0332; docs/protocol/items.md "Moving items").

#include "ow/client/session.hpp"

#include "ow/core/log.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/opcodes.hpp"

namespace ow::client {

namespace opcode = net::opcode;

void Session::swapInvItem(std::uint8_t dstSlot, std::uint8_t srcSlot) {
    log::debug("session: swap inventory slots {} -> {}", srcSlot, dstSlot);
    send(opcode::CMSG_SWAP_INV_ITEM, net::buildSwapInvItem(dstSlot, srcSlot));
}

void Session::swapItem(std::uint8_t dstBag, std::uint8_t dstSlot, std::uint8_t srcBag, std::uint8_t srcSlot) {
    log::debug("session: swap item {}/{} -> {}/{}", srcBag, srcSlot, dstBag, dstSlot);
    send(opcode::CMSG_SWAP_ITEM, net::buildSwapItem(dstBag, dstSlot, srcBag, srcSlot));
}

void Session::autoEquipItem(std::uint8_t bag, std::uint8_t slot) {
    log::debug("session: equip {}/{}", bag, slot);
    send(opcode::CMSG_AUTOEQUIP_ITEM, net::buildAutoEquipItem(bag, slot));
}

void Session::autoStoreBagItem(std::uint8_t srcBag, std::uint8_t srcSlot, std::uint8_t dstBag) {
    log::debug("session: store {}/{} in bag {}", srcBag, srcSlot, dstBag);
    send(opcode::CMSG_AUTOSTORE_BAG_ITEM, net::buildAutoStoreBagItem(srcBag, srcSlot, dstBag));
}

void Session::onInventoryChangeFailure(const net::WorldPacket& p, std::uint32_t /*now*/) {
    const auto failure = net::parseInventoryChangeFailure(p.payload);
    if (!failure) {
        parseError(p, "inventory change failure", failure.error());
        return;
    }
    // orig: 0x006E2E90 - the error's text (GameError_Show) and both items unlocked; the item lock is the UI's.
    log::info("session: the server refused an item move: error {:#x} ({:#x}, {:#x}, extra {})", failure->error,
              failure->item1, failure->item2, failure->extra);
}

} // namespace ow::client
