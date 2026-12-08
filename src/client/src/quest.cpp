// Session: the quest-giver dialog's packets, the quest updates and the questcache. Layouts: ow/net/quest.hpp; what
// the client does with them: ui::QuestFrame, ui::QuestLog and docs/protocol/quests.md.

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/loot.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/object/unit.hpp"

#include <type_traits>
#include <variant>

namespace ow::client {

namespace opcode = net::opcode;

void Session::addQuestHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    for (const auto op : {
             SMSG_QUESTGIVER_QUEST_LIST,
             SMSG_QUESTGIVER_QUEST_DETAILS,
             SMSG_QUESTGIVER_REQUEST_ITEMS,
             SMSG_QUESTGIVER_OFFER_REWARD,
             SMSG_QUESTGIVER_QUEST_INVALID,
             SMSG_QUESTGIVER_QUEST_COMPLETE,
             SMSG_QUESTGIVER_QUEST_FAILED,
             SMSG_QUESTLOG_FULL,
         }) {
        handlers.emplace(op, &Session::onQuestGiverPacket);
    }
    for (const auto op : {
             SMSG_QUESTUPDATE_FAILED,
             SMSG_QUESTUPDATE_FAILEDTIMER,
             SMSG_QUESTUPDATE_COMPLETE,
             SMSG_QUESTUPDATE_ADD_KILL,
             SMSG_QUESTUPDATE_ADD_PVP_KILL,
         }) {
        handlers.emplace(op, &Session::onQuestUpdate);
    }
    handlers.emplace(SMSG_QUEST_QUERY_RESPONSE, &Session::onQuestQueryResponse);
}

namespace {

std::expected<net::QuestGiverPacket, std::string> parseQuestGiverPacket(const net::WorldPacket& p) {
    using namespace opcode;
    const auto wrap = [](auto parsed) -> std::expected<net::QuestGiverPacket, std::string> {
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        return net::QuestGiverPacket{std::move(*parsed)};
    };
    switch (p.opcode) {
    case SMSG_QUESTGIVER_QUEST_LIST: return wrap(net::parseQuestList(p.payload));
    case SMSG_QUESTGIVER_QUEST_DETAILS: return wrap(net::parseQuestDetails(p.payload));
    case SMSG_QUESTGIVER_REQUEST_ITEMS: return wrap(net::parseQuestRequestItems(p.payload));
    case SMSG_QUESTGIVER_OFFER_REWARD: return wrap(net::parseQuestOfferReward(p.payload));
    case SMSG_QUESTGIVER_QUEST_INVALID: return wrap(net::parseQuestInvalid(p.payload));
    case SMSG_QUESTGIVER_QUEST_COMPLETE: return wrap(net::parseQuestComplete(p.payload));
    case SMSG_QUESTGIVER_QUEST_FAILED: return wrap(net::parseQuestFailed(p.payload));
    default: return net::QuestGiverPacket{net::QuestLogFull{}};
    }
}

} // namespace

// orig: 0x006D7F10 and the handlers it calls; the dialog's state is ui::QuestFrame's.
void Session::onQuestGiverPacket(const net::WorldPacket& p, std::uint32_t) {
    auto packet = parseQuestGiverPacket(p);
    if (!packet) {
        parseError(p, "quest giver packet", packet.error());
        return;
    }
    log::debug("session: quest giver packet {:#x}", p.opcode);
    // The giver's emotes (0x0071A260 once the handler finds the giver; QUEST_DETAILS skips a player, the sharer).
    std::visit(
        [this](const auto& q) {
            using T = std::decay_t<decltype(q)>;
            if constexpr (std::is_same_v<T, net::QuestList> || std::is_same_v<T, net::QuestRequestItems>) {
                askEmoteChain(q.npc, {q.emote});
            } else if constexpr (std::is_same_v<T, net::QuestOfferReward>) {
                askEmoteChain(q.npc, q.emotes);
            } else if constexpr (std::is_same_v<T, net::QuestDetails>) {
                const auto* o = m_objects.find(q.npc);
                if (o != nullptr && !object::isPlayer(*o)) {
                    askEmoteChain(q.npc, q.emotes);
                }
            }
        },
        *packet);
    m_questGiver.push_back(std::move(*packet));
}

// orig: 0x006D8030
void Session::onQuestUpdate(const net::WorldPacket& p, std::uint32_t) {
    auto update = net::parseQuestUpdate(p.opcode, p.payload);
    if (!update) {
        parseError(p, "quest update", update.error());
        return;
    }
    log::debug("session: quest update {:#x} quest {} entry {} {}/{}", p.opcode, update->quest, update->entry,
               update->count, update->needed);
    m_questUpdates.push_back(*update);
}

Session::QuestLookup Session::quest(std::uint32_t id) {
    // orig: 0x0067DE90 - id 0 is never looked up.
    if (id == 0) {
        return {.answered = true};
    }
    const auto [it, inserted] = m_quests.try_emplace(id);
    if (inserted) {
        send(opcode::CMSG_QUEST_QUERY, net::buildQuestQuery(id));
    }
    if (!it->second) {
        return {};
    }
    if (!*it->second) {
        // "No such quest": the client drops the entry and tells those waiting; the next lookup asks again.
        m_quests.erase(it);
        return {.answered = true};
    }
    return {.answered = true, .record = &**it->second};
}

// orig: 0x00635230 -> 0x007F70E0, then the cache's insert (0x0067E030) or remove (0x0067A660).
void Session::onQuestQueryResponse(const net::WorldPacket& p, std::uint32_t) {
    auto response = net::parseQuestQueryResponse(p.payload);
    if (!response) {
        parseError(p, "quest query response", response.error());
        return;
    }
    if (!response->record) {
        if (const auto it = m_quests.find(response->id); it != m_quests.end()) {
            it->second.emplace(std::nullopt);
        }
        return;
    }
    m_quests[response->id].emplace(std::move(response->record));
}

void Session::questGiverAcceptQuest(std::uint64_t guid, std::uint32_t quest, std::uint32_t autoAccept) {
    send(opcode::CMSG_QUESTGIVER_ACCEPT_QUEST, net::buildQuestGiverAcceptQuest(guid, quest, autoAccept));
}

void Session::questGiverRequestReward(std::uint64_t npc, std::uint32_t quest) {
    send(opcode::CMSG_QUESTGIVER_REQUEST_REWARD, net::buildQuestGiverRequestReward(npc, quest));
}

void Session::questGiverChooseReward(std::uint64_t npc, std::uint32_t quest, std::uint32_t choice) {
    send(opcode::CMSG_QUESTGIVER_CHOOSE_REWARD, net::buildQuestGiverChooseReward(npc, quest, choice));
}

void Session::questLogRemoveQuest(std::uint8_t slot) {
    send(opcode::CMSG_QUESTLOG_REMOVE_QUEST, net::buildQuestLogRemoveQuest(slot));
}

void Session::questGiverHello(std::uint64_t npc) {
    send(opcode::CMSG_QUESTGIVER_HELLO, net::buildQuestGiverHello(npc));
}

void Session::gossipHello(std::uint64_t npc) { send(opcode::CMSG_GOSSIP_HELLO, net::buildGossipHello(npc)); }

} // namespace ow::client
