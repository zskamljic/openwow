#include "ow/net/quest.hpp"

#include "lenient_reader.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"

#include <algorithm>
#include <format>

namespace ow::net {

namespace {

// A guid and a status byte: what both packets repeat per NPC.
bool readEntry(core::ByteReader& r, QuestGiverStatus& out) {
    out.guid = r.getOr<std::uint64_t>(0);
    out.status = r.getOr<std::uint8_t>(0);
    return r.ok();
}

} // namespace

// orig: 0x006D5000 (reached through 0x006D5080)
std::vector<std::uint8_t> buildQuestGiverStatusQuery(std::uint64_t npc) {
    core::ByteWriter w;
    w.put(npc);
    return std::move(w).data();
}

// orig: NetClient_SendTaxiNodeStatusQuery 0x006D5130
std::vector<std::uint8_t> buildTaxiNodeStatusQuery(std::uint64_t npc) {
    core::ByteWriter w;
    w.put(npc);
    return std::move(w).data();
}

// orig: 0x006D5FC0, called from ClientServices_HandleChatNotice 0x006E2E90 for opcode 0x1AB
TaxiNodeStatusRead parseTaxiNodeStatus(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    TaxiNodeStatusRead out;
    out.status.guid = r.read<std::uint64_t>();
    out.status.known = r.read<std::uint8_t>();
    out.truncated = r.past();
    return out;
}

// orig: FUN_006D11C0, called from the dispatcher FUN_006D7F10 for opcode 0x183
std::expected<QuestGiverStatus, std::string> parseQuestGiverStatus(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    QuestGiverStatus out;
    if (!readEntry(r, out)) {
        return std::unexpected("truncated quest giver status");
    }
    return out;
}

// orig: FUN_006D1230, called from the dispatcher FUN_006D7F10 for opcode 0x418
std::expected<std::vector<QuestGiverStatus>, std::string>
parseQuestGiverStatusMultiple(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated quest giver status list");
    }
    // Never trust the count: each entry is 9 bytes, so the payload bounds it.
    constexpr std::size_t kEntrySize = sizeof(std::uint64_t) + sizeof(std::uint8_t);
    if (count > (payload.size() - sizeof(std::uint32_t)) / kEntrySize) {
        return std::unexpected(
            std::format("quest giver status list claims {} entries in {} bytes", count, payload.size()));
    }
    std::vector<QuestGiverStatus> out;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        QuestGiverStatus entry;
        if (!readEntry(r, entry)) {
            return std::unexpected("truncated quest giver status list");
        }
        out.push_back(entry);
    }
    if (!r.ok()) {
        return std::unexpected("truncated quest giver status list");
    }
    return out;
}

} // namespace ow::net

// --- The quest dialog ---------------------------------------------------------------------------------------------

namespace ow::net {

namespace {

std::vector<QuestItem> readItems(LenientReader& r, std::uint32_t count, std::size_t kept) {
    std::vector<QuestItem> out;
    out.reserve(std::min<std::size_t>(count, kept));
    // Every counted row is read (the client writes them all, past its arrays); we keep the first `kept`.
    for (std::uint32_t i = 0; i < count && !r.past(); ++i) {
        QuestItem item;
        item.item = r.read<std::uint32_t>();
        item.count = r.read<std::uint32_t>();
        item.displayId = r.read<std::uint32_t>();
        if (out.size() < kept) {
            out.push_back(item);
        }
    }
    return out;
}

// The emote rows: the client takes count x 8 bytes off its stack (alloca); a count past the payload reads zeros.
std::vector<QuestEmote> readEmotes(LenientReader& r, bool delayFirst) {
    const auto count = r.read<std::uint32_t>();
    std::vector<QuestEmote> out;
    for (std::uint32_t i = 0; i < count && r.remaining() >= 2 * sizeof(std::uint32_t); ++i) {
        QuestEmote e;
        if (delayFirst) {
            e.delay = r.read<std::uint32_t>();
            e.emote = r.read<std::uint32_t>();
        } else {
            e.emote = r.read<std::uint32_t>();
            e.delay = r.read<std::uint32_t>();
        }
        out.push_back(e);
    }
    return out;
}

void readReputations(LenientReader& r, QuestRewards& out) {
    out.reputationMask = r.read<std::uint32_t>();
    for (auto& v : out.reputationFactions) {
        v = r.read<std::uint32_t>();
    }
    for (auto& v : out.reputationValues) {
        v = r.read<std::int32_t>();
    }
    for (auto& v : out.reputationOverrides) {
        v = r.read<std::int32_t>();
    }
}

} // namespace

// orig: 0x006D0240
std::expected<QuestList, std::string> parseQuestList(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestList out;
    out.npc = r.read<std::uint64_t>();
    out.greeting = r.string(kQuestGreetingCap);
    out.emote.delay = r.read<std::uint32_t>();
    out.emote.emote = r.read<std::uint32_t>();
    const auto count = r.read<std::uint8_t>();
    if (r.past()) {
        return std::unexpected("truncated quest list");
    }
    for (std::uint32_t i = 0; i < count && !r.past(); ++i) {
        QuestListEntry q;
        q.id = r.read<std::uint32_t>();
        q.icon = r.read<std::uint32_t>();
        q.level = r.read<std::int32_t>();
        q.flags = r.read<std::uint32_t>();
        q.repeatable = r.read<std::uint8_t>() != 0;
        q.title = r.string(kQuestTitleCap);
        if (out.quests.size() < kMaxQuestListEntries) {
            out.quests.push_back(std::move(q));
        }
    }
    return out;
}

// orig: 0x006D0460
std::expected<QuestDetails, std::string> parseQuestDetails(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestDetails out;
    out.npc = r.read<std::uint64_t>();
    out.informer = r.read<std::uint64_t>();
    out.quest = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated quest details");
    }
    out.title = r.string(kQuestTitleCap);
    out.details = r.string(kQuestTextCap);
    out.objectives = r.string(kQuestTextCap);
    out.activateAccept = r.read<std::uint8_t>() != 0;
    out.flags = r.read<std::uint32_t>();
    out.suggestedPlayers = r.read<std::uint32_t>();
    out.autoAccept = r.read<std::uint8_t>();
    auto& rw = out.rewards;
    rw.choices = readItems(r, r.read<std::uint32_t>(), kMaxQuestChoices);
    rw.rewards = readItems(r, r.read<std::uint32_t>(), kMaxQuestRewards);
    rw.money = r.read<std::int32_t>();
    rw.xp = r.read<std::uint32_t>();
    rw.honor = r.read<std::uint32_t>();
    rw.honorMultiplier = r.read<float>();
    rw.spell = r.read<std::uint32_t>();
    rw.spellCast = r.read<std::int32_t>();
    rw.title = r.read<std::uint32_t>();
    rw.talents = r.read<std::uint32_t>();
    rw.arenaPoints = r.read<std::uint32_t>();
    readReputations(r, rw);
    out.emotes = readEmotes(r, false);
    return out;
}

// orig: 0x006D08F0
std::expected<QuestRequestItems, std::string> parseQuestRequestItems(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestRequestItems out;
    out.npc = r.read<std::uint64_t>();
    out.quest = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated quest request items");
    }
    out.title = r.string(kQuestTitleCap);
    out.text = r.string(kQuestTextCap);
    out.emote.delay = r.read<std::uint32_t>();
    out.emote.emote = r.read<std::uint32_t>();
    out.closeOnCancel = r.read<std::uint32_t>() != 0;
    out.flags = r.read<std::uint32_t>();
    out.suggestedPlayers = r.read<std::uint32_t>();
    out.money = r.read<std::int32_t>();
    out.items = readItems(r, r.read<std::uint32_t>(), kMaxQuestRequiredItems);
    bool all = true;
    for (int i = 0; i < 4; ++i) {
        all = r.read<std::uint32_t>() != 0 && all;
    }
    out.completable = all;
    return out;
}

// orig: 0x006D0AB0
std::expected<QuestOfferReward, std::string> parseQuestOfferReward(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestOfferReward out;
    out.npc = r.read<std::uint64_t>();
    out.quest = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated quest offer reward");
    }
    out.title = r.string(kQuestTitleCap);
    out.text = r.string(kQuestTextCap);
    out.enableNext = r.read<std::uint8_t>() != 0;
    out.flags = r.read<std::uint32_t>();
    out.suggestedPlayers = r.read<std::uint32_t>();
    out.emotes = readEmotes(r, true);
    auto& rw = out.rewards;
    rw.choices = readItems(r, r.read<std::uint32_t>(), kMaxQuestChoices);
    rw.rewards = readItems(r, r.read<std::uint32_t>(), kMaxQuestRewards);
    rw.money = r.read<std::int32_t>();
    rw.xp = r.read<std::uint32_t>();
    rw.honor = r.read<std::uint32_t>();
    rw.honorMultiplier = r.read<float>();
    (void)r.read<std::uint32_t>(); // read and not kept by the client
    rw.spell = r.read<std::uint32_t>();
    rw.spellCast = r.read<std::int32_t>();
    rw.title = r.read<std::uint32_t>();
    rw.talents = r.read<std::uint32_t>();
    rw.arenaPoints = r.read<std::uint32_t>();
    readReputations(r, rw);
    return out;
}

// orig: 0x006D1110
std::expected<QuestComplete, std::string> parseQuestComplete(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestComplete out;
    out.quest = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated quest complete");
    }
    out.xp = r.read<std::uint32_t>();
    out.money = r.read<std::uint32_t>();
    out.honor = r.read<std::uint32_t>();
    out.talents = r.read<std::uint32_t>();
    out.arenaPoints = r.read<std::uint32_t>();
    return out;
}

// orig: 0x006CD7C0
std::expected<QuestInvalid, std::string> parseQuestInvalid(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestInvalid out;
    out.reason = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated quest invalid");
    }
    return out;
}

// orig: 0x006CDA70
std::expected<QuestFailed, std::string> parseQuestFailed(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestFailed out;
    out.quest = r.read<std::uint32_t>();
    out.reason = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated quest failed");
    }
    return out;
}

// orig: 0x006CD7C0's switch
std::uint32_t questInvalidError(std::uint32_t reason) {
    switch (reason) {
    case 0x01: return 0x97; // ERR_QUEST_FAILED_LOW_LEVEL
    case 0x06: return 0x99; // ERR_QUEST_FAILED_WRONG_RACE
    case 0x07: return 0x9F; // ERR_QUEST_ALREADY_DONE
    case 0x0C: return 0x9C; // ERR_QUEST_ONLY_ONE_TIMED
    case 0x0D:
    case 0x12: return 0x9E;  // ERR_QUEST_ALREADY_ON
    case 0x10: return 0x9B;  // ERR_QUEST_FAILED_EXPANSION
    case 0x15: return 0x98;  // ERR_QUEST_FAILED_MISSING_ITEMS
    case 0x17: return 0x9A;  // ERR_QUEST_FAILED_NOT_ENOUGH_MONEY
    case 0x1A: return 0x22E; // ERR_QUEST_FAILED_TOO_MANY_DAILY_QUESTS_I (with 25)
    case 0x1B: return 0x234; // ERR_QUEST_FAILED_CAIS
    case 0x1D: return 0xA0;  // ERR_QUEST_ALREADY_DONE_DAILY
    default: return 0x9D;    // ERR_QUEST_NEED_PREREQS
    }
}

// orig: 0x006D8030
std::expected<QuestUpdate, std::string> parseQuestUpdate(std::uint32_t opcode, std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestUpdate out;
    out.opcode = opcode;
    out.quest = r.read<std::uint32_t>();
    if (opcode == opcode::SMSG_QUESTUPDATE_ADD_KILL) {
        out.entry = r.read<std::int32_t>();
        out.count = r.read<std::uint32_t>();
        out.needed = r.read<std::uint32_t>();
        out.guid = r.read<std::uint64_t>();
    } else if (opcode == opcode::SMSG_QUESTUPDATE_ADD_PVP_KILL) {
        out.count = r.read<std::uint32_t>();
    }
    if (r.past()) {
        return std::unexpected("truncated quest update");
    }
    return out;
}

// orig: 0x00635230 -> 0x007F70E0
std::expected<QuestQueryResponse, std::string> parseQuestQueryResponse(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    QuestRecord q;
    q.id = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated quest query response");
    }
    q.method = r.read<std::uint32_t>();
    q.level = r.read<std::int32_t>();
    q.minLevel = r.read<std::uint32_t>();
    q.zoneOrSort = r.read<std::int32_t>();
    q.type = r.read<std::uint32_t>();
    q.suggestedPlayers = r.read<std::uint32_t>();
    q.repObjectiveFaction = r.read<std::uint32_t>();
    q.repObjectiveValue = r.read<std::int32_t>();
    q.repObjectiveFaction2 = r.read<std::uint32_t>();
    q.repObjectiveValue2 = r.read<std::int32_t>();
    q.nextQuestInChain = r.read<std::uint32_t>();
    q.xpId = r.read<std::uint32_t>();
    q.money = r.read<std::int32_t>();
    q.moneyMaxLevel = r.read<std::uint32_t>();
    q.rewardSpell = r.read<std::uint32_t>();
    q.rewardSpellCast = r.read<std::int32_t>();
    q.rewardHonor = r.read<std::uint32_t>();
    q.rewardHonorMultiplier = r.read<float>();
    q.sourceItem = r.read<std::uint32_t>();
    q.flags = r.read<std::uint32_t>();
    q.charTitle = r.read<std::uint32_t>();
    q.playersSlain = r.read<std::uint32_t>();
    q.bonusTalents = r.read<std::uint32_t>();
    q.arenaPoints = r.read<std::uint32_t>();
    q.reputationMask = r.read<std::uint32_t>();
    for (std::size_t i = 0; i < q.rewardItems.size(); ++i) {
        q.rewardItems[i] = r.read<std::uint32_t>();
        q.rewardItemCounts[i] = r.read<std::uint32_t>();
    }
    for (std::size_t i = 0; i < q.choiceItems.size(); ++i) {
        q.choiceItems[i] = r.read<std::uint32_t>();
        q.choiceItemCounts[i] = r.read<std::uint32_t>();
    }
    for (auto& v : q.reputationFactions) {
        v = r.read<std::uint32_t>();
    }
    for (auto& v : q.reputationValues) {
        v = r.read<std::int32_t>();
    }
    for (auto& v : q.reputationOverrides) {
        v = r.read<std::int32_t>();
    }
    q.poiMap = r.read<std::uint32_t>();
    q.poiX = r.read<float>();
    q.poiY = r.read<float>();
    q.poiOpt = r.read<std::uint32_t>();
    q.title = r.string(kQuestTitleCap);
    q.objectives = r.string(kQuestTextCap);
    q.details = r.string(kQuestTextCap);
    q.endText = r.string(kQuestTitleCap);
    q.completedText = r.unbounded(0x800);
    for (std::size_t i = 0; i < q.requiredNpcOrGo.size(); ++i) {
        q.requiredNpcOrGo[i] = r.read<std::int32_t>();
        q.requiredNpcOrGoCount[i] = r.read<std::uint32_t>();
        q.requiredSourceItems[i] = r.read<std::uint32_t>();
        q.requiredSourceCounts[i] = r.read<std::uint32_t>();
    }
    for (std::size_t i = 0; i < q.requiredItems.size(); ++i) {
        q.requiredItems[i] = r.read<std::uint32_t>();
        q.requiredItemCounts[i] = r.read<std::uint32_t>();
    }
    for (auto& text : q.objectiveTexts) {
        text = r.unbounded(0x100);
    }
    QuestQueryResponse out{.id = q.id, .record = std::nullopt};
    // 0x00635257: an empty title is no such quest.
    if (!q.title.empty()) {
        out.record = std::move(q);
    }
    return out;
}

std::vector<std::uint8_t> buildQuestQuery(std::uint32_t quest) {
    core::ByteWriter w;
    w.put(quest);
    return std::move(w).data();
}

// orig: 0x006D4CA0
std::vector<std::uint8_t> buildQuestGiverAcceptQuest(std::uint64_t guid, std::uint32_t quest,
                                                     std::uint32_t autoAccept) {
    core::ByteWriter w;
    w.put(guid).put(quest).put(autoAccept);
    return std::move(w).data();
}

// orig: 0x006D4DD0
std::vector<std::uint8_t> buildQuestGiverRequestReward(std::uint64_t guid, std::uint32_t quest) {
    core::ByteWriter w;
    w.put(guid).put(quest);
    return std::move(w).data();
}

// orig: 0x006D4E60
std::vector<std::uint8_t> buildQuestGiverChooseReward(std::uint64_t guid, std::uint32_t quest, std::uint32_t choice) {
    core::ByteWriter w;
    w.put(guid).put(quest).put(choice);
    return std::move(w).data();
}

// orig: 0x006D4F80
std::vector<std::uint8_t> buildQuestLogRemoveQuest(std::uint8_t slot) {
    core::ByteWriter w;
    w.put(slot);
    return std::move(w).data();
}

} // namespace ow::net
