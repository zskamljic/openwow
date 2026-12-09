/// @file inventory.cpp
/// Moving and equipping items (T-0332; docs/protocol/items.md "Moving items").

#include "ow/client/session.hpp"

#include "ow/core/bytes.hpp"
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
    // orig: 0x006E2E90 - the error's text (GameError_Show, a UI_ERROR_MESSAGE) and both items unlocked.
    // Not done: error 0x10 with a bag family first tries 0x006D6720, 0x51's own dialog (0x006E1A70), the limit
    // category's name and count (0x54, 0x55, 0x59: the text's %s and %d stay empty), and the loot frame's
    // LOOT_SLOT_CHANGED when the item was being looted.
    log::info("session: the server refused an item move: error {:#x} ({:#x}, {:#x}, extra {})", failure->error,
              failure->item1, failure->item2, failure->extra);
    for (const std::uint64_t guid : {failure->item1, failure->item2}) {
        if (guid != 0) {
            m_itemUnlocks.push_back(guid);
        }
    }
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

void Session::onItemTextResponse(const net::WorldPacket& p, std::uint32_t) {
    auto response = net::parseItemTextResponse(p.payload);
    if (!response) {
        parseError(p, "item text response", response.error());
        return;
    }
    if (response->more) {
        // The item has no text (the server writes only the flag; the client's handler 0x00635A40 stops there).
        return;
    }
    log::debug("session: item text for {:#x}, {} bytes", response->item, response->text.size());
    m_itemTexts.push_back(std::move(*response));
}

void Session::onBankerActivate(const net::WorldPacket& p, std::uint32_t) {
    core::ByteReader r(p.payload);
    const auto guid = r.getOr<std::uint64_t>(0);
    if (!r.ok()) {
        parseError(p, "banker activation", "truncated guid");
        return;
    }
    log::debug("session: banker {:#x}", guid);
    m_bankers.push_back(guid);
}

void Session::queryItemText(std::uint64_t item) {
    log::debug("session: query item text {:#x}", item);
    send(opcode::CMSG_ITEM_TEXT_QUERY, net::buildItemTextQuery(item));
}

void Session::activateBanker(std::uint64_t banker) {
    log::debug("session: activate banker {:#x}", banker);
    core::ByteWriter w;
    w.put(banker);
    send(opcode::CMSG_BANKER_ACTIVATE, std::move(w).data());
}

void Session::openItem(std::uint8_t bag, std::uint8_t slot) {
    log::debug("session: open item {}/{}", bag, slot);
    send(opcode::CMSG_OPEN_ITEM, net::buildOpenItem(bag, slot));
}

void Session::setAmmo(std::uint32_t entry) {
    log::debug("session: ammunition {}", entry);
    send(opcode::CMSG_SET_AMMO, net::buildSetAmmo(entry));
}

void Session::unlearnSkill(std::uint32_t skill) {
    log::debug("session: unlearn skill {}", skill);
    send(opcode::CMSG_UNLEARN_SKILL, net::buildSkillId(skill));
}

void Session::buySkillStep(std::uint32_t skill) {
    log::debug("session: buy skill step {}", skill);
    send(opcode::CMSG_SKILL_BUY_STEP, net::buildSkillId(skill));
}

void Session::buySkillRanks(std::span<const std::pair<std::uint32_t, std::uint32_t>> ups) {
    log::debug("session: buy {} skill ranks", ups.size());
    send(opcode::CMSG_SKILL_BUY_RANK, net::buildSkillBuyRank(ups));
}

} // namespace ow::client
