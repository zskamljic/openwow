// Session: the gossip packets and the npccache. Layouts: ow/net/gossip.hpp; what the client does with a menu:
// ui::GossipFrame and docs/protocol/gossip.md.

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/opcodes.hpp"

namespace ow::client {

namespace opcode = net::opcode;

// The gossip packets, the quest givers' status (their markers; docs/protocol/quests.md), and the vendors' and
// trainers'.
void Session::addNpcHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    handlers.emplace(SMSG_QUESTGIVER_STATUS, &Session::onQuestGiverStatus);
    handlers.emplace(SMSG_QUESTGIVER_STATUS_MULTIPLE, &Session::onQuestGiverStatusMultiple);
    handlers.emplace(SMSG_TAXINODE_STATUS, &Session::onTaxiNodeStatus);
    handlers.emplace(SMSG_GOSSIP_MESSAGE, &Session::onGossipMessage);
    handlers.emplace(SMSG_GOSSIP_COMPLETE, &Session::onGossipComplete);
    handlers.emplace(SMSG_GOSSIP_POI, &Session::onGossipPoi);
    handlers.emplace(SMSG_NPC_TEXT_UPDATE, &Session::onNpcTextUpdate);
    addMerchantHandlers(handlers); // the other NPC windows: vendors and trainers (merchant.cpp)
}

void Session::selectGossipOption(std::uint64_t npc, std::uint32_t menuId, std::uint32_t optionId,
                                 const std::optional<std::string>& code) {
    send(opcode::CMSG_GOSSIP_SELECT_OPTION, net::buildGossipSelectOption(npc, menuId, optionId, code));
}

void Session::questGiverQueryQuest(std::uint64_t npc, std::uint32_t quest) {
    send(opcode::CMSG_QUESTGIVER_QUERY_QUEST, net::buildQuestGiverQueryQuest(npc, quest));
}

void Session::questGiverCompleteQuest(std::uint64_t npc, std::uint32_t quest) {
    send(opcode::CMSG_QUESTGIVER_COMPLETE_QUEST, net::buildQuestGiverCompleteQuest(npc, quest));
}

Session::NpcTextLookup Session::npcText(std::uint32_t id, std::uint64_t npc) {
    // orig: 0x0067D0D0 - id 0 is never looked up (the client shows nothing for it).
    if (id == 0) {
        return {.answered = true};
    }
    const auto [it, inserted] = m_npcTexts.try_emplace(id);
    if (inserted) {
        send(opcode::CMSG_NPC_TEXT_QUERY, net::buildNpcTextQuery(id, npc));
    }
    if (!it->second) {
        return {};
    }
    if (!*it->second) {
        // "No such text": the client drops the entry and tells those waiting; we tell this caller and drop it,
        // so the next lookup asks again as the client's would.
        m_npcTexts.erase(it);
        return {.answered = true};
    }
    return {.answered = true, .text = &**it->second};
}

// orig: 0x0058B1B0 - the menu is read at once; the rest (waiting for its text, GOSSIP_SHOW) is the frame's.
void Session::onGossipMessage(const net::WorldPacket& p, std::uint32_t) {
    auto menu = net::parseGossipMessage(p.payload);
    if (!menu) {
        parseError(p, "gossip message", menu.error());
        return;
    }
    log::debug("session: gossip {:#x} menu {} text {}: {} options, {} quests", menu->guid, menu->menuId, menu->textId,
               menu->options.size(), menu->quests.size());
    m_gossip.emplace_back(std::move(*menu));
}

// orig: 0x0058A840 - the gossip closes (SetGossipNpc(0)).
void Session::onGossipComplete(const net::WorldPacket&, std::uint32_t) { m_gossip.emplace_back(std::nullopt); }

// orig: 0x0058A870 -> 0x007F4870 puts a point on the world map; there is no world map yet, so it is logged.
void Session::onGossipPoi(const net::WorldPacket& p, std::uint32_t) {
    const auto poi = net::parseGossipPoi(p.payload);
    if (!poi) {
        parseError(p, "gossip poi", poi.error());
        return;
    }
    log::info("session: gossip poi \"{}\" at ({:.1f}, {:.1f}), icon {}, flags {:#x}, data {}", poi->name, poi->x,
              poi->y, poi->icon, poi->flags, poi->data);
}

// orig: 0x00635210 -> DBCache<NPCText> 0x0067D270 (record 0x0098E2C0).
void Session::onNpcTextUpdate(const net::WorldPacket& p, std::uint32_t) {
    auto update = net::parseNpcTextUpdate(p.payload);
    if (!update) {
        parseError(p, "npc text update", update.error());
        return;
    }
    if (!update->text) {
        // "No such text": only an entry the cache has (asked for or answered) is touched; it is marked missing
        // until npcText hands that out once (the client's "not found" callbacks).
        if (const auto it = m_npcTexts.find(update->id); it != m_npcTexts.end()) {
            it->second.emplace(std::nullopt);
        }
        return;
    }
    m_npcTexts[update->id].emplace(std::move(update->text));
}

} // namespace ow::client
