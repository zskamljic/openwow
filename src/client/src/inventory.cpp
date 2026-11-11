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

void Session::onInventoryChangeFailure(const net::WorldPacket& p, std::uint32_t now) {
    const auto failure = net::parseInventoryChangeFailure(p.payload);
    if (!failure) {
        parseError(p, "inventory change failure", failure.error());
        return;
    }
    // orig: 0x006E2E90 - the error's text (GameError_Show, a UI_ERROR_MESSAGE) and both items unlocked (the item
    // lock is not kept yet, T-0368). Not done: error 0x10 with a bag family first tries 0x006D6720, 0x51's own
    // dialog (0x006E1A70), the limit category's name and count (0x54, 0x55, 0x59: the text's %s and %d stay
    // empty), and the loot frame's LOOT_SLOT_CHANGED when the item was being looted.
    log::info("session: the server refused an item move: error {:#x} ({:#x}, {:#x}, extra {})", failure->error,
              failure->item1, failure->item2, failure->extra);
    const std::string_view key = net::inventoryErrorKey(failure->error);
    if (key.empty()) {
        return;
    }
    ChatLine line;
    line.type = net::ChatType::Notification;
    line.text = key;
    line.at = now;
    line.notification = true;
    line.origin = ChatLine::Origin::ChatError;
    line.notice = key;
    if (failure->error == 0x01 || failure->error == 0x57) {
        line.noticeArg = std::to_string(failure->extra);
    }
    line.errorInChat = false;
    m_chatLines.push_back(std::move(line));
}

void Session::openItem(std::uint8_t bag, std::uint8_t slot) {
    log::debug("session: open item {}/{}", bag, slot);
    send(opcode::CMSG_OPEN_ITEM, net::buildOpenItem(bag, slot));
}

void Session::setAmmo(std::uint32_t entry) {
    log::debug("session: ammunition {}", entry);
    send(opcode::CMSG_SET_AMMO, net::buildSetAmmo(entry));
}

} // namespace ow::client
