// Session: right-click interactions and the loot window. Layouts and the client's behaviour:
// docs/protocol/loot.md; the packets themselves: ow/net/loot.hpp.

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/opcodes.hpp"

#include <algorithm>
#include <array>

namespace ow::client {

namespace opcode = net::opcode;

void Session::addLootHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    handlers.emplace(SMSG_LOOT_RESPONSE, &Session::onLootResponse);
    handlers.emplace(SMSG_LOOT_RELEASE_RESPONSE, &Session::onLootReleaseResponse);
    handlers.emplace(SMSG_LOOT_REMOVED, &Session::onLootRemoved);
    handlers.emplace(SMSG_LOOT_MONEY_NOTIFY, &Session::onLootMoneyNotify);
    handlers.emplace(SMSG_LOOT_CLEAR_MONEY, &Session::onLootClearMoney);
    handlers.emplace(SMSG_LOOT_SLOT_CHANGED, &Session::onLootSlotChanged);
    // Group loot: parsed and logged; the rolls and the master looter are T-0338's.
    for (const auto op : {
             SMSG_LOOT_ITEM_NOTIFY,
             SMSG_LOOT_START_ROLL,
             SMSG_LOOT_ROLL,
             SMSG_LOOT_ROLL_WON,
             SMSG_LOOT_ALL_PASSED,
             SMSG_LOOT_MASTER_LIST,
         }) {
        handlers.emplace(op, &Session::onLootLogOnly);
    }
}

bool Session::interact(std::uint64_t guid, Interaction what, bool autoLoot) {
    switch (what) {
    case Interaction::Loot:
        // orig: 0x006DAD90 / 0x006DAC40 - nothing at all while we move, turn or fall (MovementFlags & 0xC010FF).
        if ((moverMovementFlags() & kNoLootWhileFlags) != 0) {
            log::debug("session: no loot of {:#x} while moving", guid);
            return false;
        }
        // LootFrame_Close(1,0,0) first (any open window is released), then CMSG_LOOT, then the guid goes to
        // player +0x18E0.
        closeLoot();
        send(opcode::CMSG_LOOT, net::buildLoot(guid));
        m_lootGuid = guid;
        m_autoLoot = autoLoot;
        log::debug("session: loot {:#x}{}", guid, autoLoot ? " (auto-loot)" : "");
        return true;
    case Interaction::Gossip: send(opcode::CMSG_GOSSIP_HELLO, net::buildGossipHello(guid)); return true;
    case Interaction::QuestGiver: send(opcode::CMSG_QUESTGIVER_HELLO, net::buildQuestGiverHello(guid)); return true;
    case Interaction::UseGameObject: send(opcode::CMSG_GAMEOBJ_USE, net::buildGameObjUse(guid)); return true;
    // orig: 0x006DAF60 - with an item on the cursor the client sells it instead (CMSG_SELL_ITEM); the cursor is
    // the UI's, so a right-click with one only lists the goods here.
    case Interaction::Vendor: listInventory(guid); return true;
    case Interaction::Trainer: trainerList(guid); return true;
    case Interaction::None:
    case Interaction::Skin:
    case Interaction::OtherNpc:
    case Interaction::Attack: break; // not packets of this file (Skin, OtherNpc: later tasks; Attack: attack())
    }
    return false;
}

std::uint32_t Session::moverMovementFlags() const { return MovementSender::movementInfo(m_moverState, now()).flags; }

// orig: 0x00588EB0 - the loot object still exists and the window has money or an item left.
bool Session::lootLeft() const {
    if (!m_lootWindow || m_objects.find(m_lootWindow->guid) == nullptr) {
        return false;
    }
    return m_lootWindow->money != 0 ||
           std::ranges::any_of(m_lootWindow->slots, [](const auto& s) { return s.has_value(); });
}

bool Session::lootMoney() {
    // orig: LootSlot (0x00589140) with the money row: only while there is money left.
    if (!m_lootWindow || m_lootWindow->money == 0) {
        return false;
    }
    // The client marks the money taken at once (DAT_00BFA8D0 = -1) and closes an emptied window.
    m_lootWindow->money = 0;
    send(opcode::CMSG_LOOT_MONEY, net::buildLootMoney());
    if (!lootLeft()) {
        closeLoot();
    }
    return true;
}

bool Session::lootItem(std::uint8_t slot) {
    if (!m_lootWindow || slot >= net::kMaxLootSlots) {
        return false;
    }
    const auto& row = m_lootWindow->slots[slot];
    if (!row) {
        return false;
    }
    // orig: 0x00589140 - roll (1) and locked (3) items show an error, master loot (2) opens the
    // candidate list; the rest is asked for, and the row goes only when SMSG_LOOT_REMOVED says so.
    constexpr std::uint8_t kRoll = 1;
    constexpr std::uint8_t kMasterLoot = 2;
    constexpr std::uint8_t kLocked = 3;
    const std::uint8_t type = row->slotType;
    if (type == kRoll || type == kMasterLoot || type == kLocked) {
        log::debug("session: loot slot {} is not ours to take (slot type {})", slot, type);
        return false;
    }
    send(opcode::CMSG_AUTOSTORE_LOOT_ITEM, net::buildAutostoreLootItem(slot));
    return true;
}

void Session::closeLoot() {
    // orig: LootFrame_Close 0x00523640 with "send" set: the release goes out for the window's guid, the
    // window empties; player +0x18E0 stays until SMSG_LOOT_RELEASE_RESPONSE.
    if (!m_lootWindow) {
        return;
    }
    send(opcode::CMSG_LOOT_RELEASE, net::buildLootRelease(m_lootWindow->guid));
    m_lootWindow.reset();
}

void Session::onLootResponse(const net::WorldPacket& p, std::uint32_t) {
    auto response = net::parseLootResponse(p.payload);
    if (!response) {
        parseError(p, "loot response", response.error());
        return;
    }
    // orig: 0x006D53B0. The answer is ours when it is for the guid we asked for, or - with nothing asked
    // - for a loot a spell opens (pickpocketing, fishing, disenchanting, skinning, prospecting, milling).
    const bool expected =
        m_lootGuid != 0 ? m_lootGuid == response->guid : net::lootKind::opensWithoutRequest(response->type);
    if (!expected) {
        // Not ours: a real loot is released; +0x18E0 is cleared either way.
        if (response->type != net::lootKind::kNone) {
            send(opcode::CMSG_LOOT_RELEASE, net::buildLootRelease(response->guid));
        }
        m_lootGuid = 0;
        return;
    }
    if (response->type == net::lootKind::kNone) {
        // Our loot refused. The client shows a game error for the byte; for 0xA, 0xC..0xE and 0x10 it returns
        // straight after the message and leaves +0x18E0 set, for the rest it clears it.
        const std::uint8_t error = response->error.value_or(0);
        log::debug("session: loot of {:#x} refused (error {})", response->guid, error);
        constexpr std::array kKeepsRequest{
            std::uint8_t{0xA}, std::uint8_t{0xC}, std::uint8_t{0xD}, std::uint8_t{0xE}, std::uint8_t{0x10},
        };
        if (!std::ranges::contains(kKeepsRequest, error)) {
            m_lootGuid = 0;
        }
        return;
    }
    if (m_objects.find(response->guid) == nullptr) {
        // The client shows error 0x8C and releases it, leaving +0x18E0 as it is.
        send(opcode::CMSG_LOOT_RELEASE, net::buildLootRelease(response->guid));
        return;
    }
    m_lootGuid = response->guid;
    LootWindow window{.guid = response->guid, .type = response->type, .money = response->money};
    for (const auto& item : response->items) {
        // The client writes row `slot` of its 18-row table without a bounds check; a larger slot would
        // overwrite whatever follows it, so we drop that item.
        if (item.slot >= net::kMaxLootSlots) {
            log::warn("session: loot response for {:#x} has slot {}, past the 18 rows", response->guid, item.slot);
            continue;
        }
        window.slots[item.slot] = item;
    }
    // Not done: the client auto-loots here when the player's auto-loot flag (+0x18E8) is set.
    m_lootWindow = window;
    log::debug("session: loot window {:#x}: {} copper, {} items", window.guid, window.money, response->items.size());
    // The client closes the window at once when we are moving by then (MovementFlags & 0xC000FF; falling is fine).
    if ((moverMovementFlags() & kLootClosesWhileFlags) != 0) {
        closeLoot();
    }
}

void Session::onLootReleaseResponse(const net::WorldPacket& p, std::uint32_t) {
    auto release = net::parseLootReleaseResponse(p.payload);
    if (!release) {
        parseError(p, "loot release response", release.error());
        return;
    }
    log::debug("session: loot release response for {:#x} (closed {})", release->guid, release->closed);
    // orig: 0x006D59E0 - only a non-zero flag for the guid we loot closes it (without another release).
    if (release->closed == 0 || release->guid != m_lootGuid) {
        return;
    }
    m_lootGuid = 0;
    m_lootWindow.reset();
}

void Session::onLootRemoved(const net::WorldPacket& p, std::uint32_t) {
    auto slot = net::parseLootRemoved(p.payload);
    if (!slot) {
        parseError(p, "loot removed", slot.error());
        return;
    }
    // orig: 0x006D5860 - cleared only while the loot object exists; the slot is not bounds-checked there.
    if (!m_lootWindow || m_objects.find(m_lootGuid) == nullptr) {
        return;
    }
    if (*slot >= net::kMaxLootSlots) {
        log::warn("session: loot removed for slot {}, past the 18 rows", *slot);
        return;
    }
    m_lootWindow->slots[*slot].reset();
}

void Session::onLootMoneyNotify(const net::WorldPacket& p, std::uint32_t) {
    auto notify = net::parseLootMoneyNotify(p.payload);
    if (!notify) {
        parseError(p, "loot money notify", notify.error());
        return;
    }
    if (notify->amount == 0) {
        return; // 0x006CECA0 prints nothing for no money
    }
    m_lootMoneyNotices.push_back(*notify);
}

void Session::onLootClearMoney(const net::WorldPacket&, std::uint32_t) {
    // orig: 0x00589100 - the money row goes, and a window with nothing left closes (sending the release).
    if (!m_lootWindow || m_lootWindow->money == 0) {
        return;
    }
    m_lootWindow->money = 0;
    if (!lootLeft()) {
        closeLoot();
    }
}

void Session::onLootSlotChanged(const net::WorldPacket& p, std::uint32_t) {
    auto changed = net::parseLootSlotChanged(p.payload);
    if (!changed) {
        parseError(p, "loot slot changed", changed.error());
        return;
    }
    // orig: 0x006D58D0 - only for the loot we have open (and whose object exists); the slot type stays.
    if (!m_lootWindow || changed->guid != m_lootGuid || m_objects.find(m_lootGuid) == nullptr) {
        return;
    }
    if (!changed->item) {
        parseError(p, "loot slot changed", "truncated item");
        return;
    }
    if (changed->slot >= net::kMaxLootSlots) {
        log::warn("session: loot slot changed for slot {}, past the 18 rows", changed->slot);
        return;
    }
    auto& row = m_lootWindow->slots[changed->slot];
    const std::uint8_t slotType = row ? row->slotType : 0;
    row = *changed->item;
    row->slotType = slotType;
}

void Session::onLootLogOnly(const net::WorldPacket& p, std::uint32_t) {
    using namespace opcode;
    const auto report = [&](std::string_view what, const auto& parsed) {
        if (!parsed) {
            return parseError(p, what, parsed.error());
        }
        log::debug("session: {}", what);
    };
    switch (p.opcode) {
    case SMSG_LOOT_ITEM_NOTIFY: report("loot item notify", net::parseLootItemNotify(p.payload)); break;
    case SMSG_LOOT_START_ROLL: report("loot start roll", net::parseLootStartRoll(p.payload)); break;
    case SMSG_LOOT_ROLL: report("loot roll", net::parseLootRoll(p.payload)); break;
    case SMSG_LOOT_ROLL_WON: report("loot roll won", net::parseLootRollWon(p.payload)); break;
    case SMSG_LOOT_ALL_PASSED: report("loot all passed", net::parseLootAllPassed(p.payload)); break;
    case SMSG_LOOT_MASTER_LIST: report("loot master list", net::parseLootMasterList(p.payload)); break;
    default: break;
    }
}

} // namespace ow::client
