/// @file quest_frame.cpp
/// The client's QuestFrame.cpp (T-0335; docs/re/quests.md "The dialog").

#include "ow/ui/quest_frame.hpp"

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/gossip_frame.hpp"
#include "ow/ui/quest_log.hpp"

#include <utility>

namespace ow::ui {

namespace {

namespace uf = net::uf;

constexpr std::size_t kGreetingBuffer = 0x800;
constexpr std::size_t kTextBuffer = 3000;
constexpr std::size_t kTitleBuffer = 0x200;
constexpr std::uint32_t kNpcFlagGossip = 0x1;

QuestFrame::Event event(std::string name, std::vector<EventArg> args = {}) {
    return {.name = std::move(name), .args = std::move(args)};
}

std::string bounded(std::string text, std::size_t cap) {
    if (text.size() >= cap) {
        text.resize(cap - 1);
    }
    return text;
}

/// A game error (GameError_Show 0x005216F0) as the chat events show it: kind 0 a SYSTEM line, kind 2 an error.
void gameError(GameWorld& world, std::string key, std::vector<std::string> args, bool chat = true) {
    ChatLineView line;
    line.origin = ChatLineView::Origin::ChatError;
    line.notice = std::move(key);
    line.noticeArgs = std::move(args);
    if (line.noticeArgs.empty()) {
        line.noticeArgs.emplace_back(); // fillFormat, not the single %s path
    }
    line.errorInChat = chat;
    world.postChatLine(line);
}

bool isObjectType(const object::Object& o, net::ObjectTypeId t) { return o.type() == t; }

/// The money as 0x007E7D80 writes it with ", " between the parts.
std::string moneyText(const QuestFrame::GlobalText& text, std::int64_t copper) {
    const std::array parts{
        std::pair<const char*, std::int64_t>{"GOLD_AMOUNT", copper / 10000},
        std::pair<const char*, std::int64_t>{"SILVER_AMOUNT", copper / 100 % 100},
        std::pair<const char*, std::int64_t>{"COPPER_AMOUNT", copper % 100},
    };
    std::string out;
    for (const auto& [global, amount] : parts) {
        if (amount == 0) {
            continue;
        }
        const std::array arg{std::to_string(amount)};
        if (!out.empty()) {
            out += ", ";
        }
        out += fillFormat(text ? text(global) : std::string("%d"), arg);
    }
    return out;
}

} // namespace

const QuestFrame::Item* QuestFrame::row(std::string_view type, std::size_t index) const {
    if (index >= m_rows.size()) {
        return nullptr; // the client reads a seventh row (index 6) past its table; we answer nothing
    }
    const auto& r = m_rows[index];
    if (core::iequals(type, "reward")) {
        return &r.reward;
    }
    if (core::iequals(type, "choice")) {
        return &r.choice;
    }
    if (core::iequals(type, "required")) {
        return &r.required;
    }
    return nullptr;
}

int QuestFrame::rewardCount() const {
    int n = 0;
    while (n < 6 && m_rows[n].reward.item != 0) {
        ++n;
    }
    return n;
}

int QuestFrame::choiceCount() const {
    int n = 0;
    while (n < 6 && m_rows[n].choice.item != 0) {
        ++n;
    }
    return n;
}

int QuestFrame::requiredCount() const {
    int n = 0;
    while (n < 6 && m_rows[n].required.displayId != 0) {
        ++n;
    }
    return n;
}

bool QuestFrame::completable(const GameWorld& world) const {
    if (!m_completable || world.objects().find(world.player()) == nullptr) {
        return false;
    }
    for (const auto& r : m_rows) {
        if (r.required.item == 0) {
            return true;
        }
        if (std::cmp_less(world.itemCount(r.required.item), static_cast<std::int32_t>(r.required.count))) {
            return false;
        }
    }
    return true;
}

std::vector<QuestFrame::Event> QuestFrame::sync(GameWorld& world, GossipFrame& gossip, QuestLog& log, Subject who,
                                                const GlobalText& text) {
    std::vector<Event> events;
    for (auto& packet : world.takeQuestGiver()) {
        onPacket(world, gossip, who, std::move(packet), events);
    }
    std::erase_if(m_failures, [&](const net::QuestFailed& f) { return failed(world, log, f); });
    std::erase_if(m_completes, [&](const net::QuestComplete& c) { return completed(world, gossip, c, text, events); });
    if (m_npc != 0) {
        if (world.npcUnit() != m_npc) {
            // A gossip took the "npc" unit (0x0051FCE0 -> 0x00512E60 -> CloseQuest(0, 0, 1)).
            m_npc = 0;
            m_informer = 0;
            events.push_back(event("QUEST_FINISHED"));
        } else if (!world.npcInteractionHolds(m_npc)) {
            // 0x0051FDE0: out of reach - the release closes the dialog through 0x00512E60.
            log::debug("quest: {:#x} out of reach", m_npc);
            world.setNpcUnit(0);
            m_npc = 0;
            m_informer = 0;
            events.push_back(event("QUEST_FINISHED"));
        }
    }
    world.setQuestNpcUnit(m_npc);
    return events;
}

namespace {

/// The game error for QUEST_INVALID's reason (0x006CD7C0's switch, the table's keys).
const char* invalidKey(std::uint32_t error) {
    static constexpr auto kKeys = std::to_array<std::pair<std::uint32_t, const char*>>({
        {0x97, "ERR_QUEST_FAILED_LOW_LEVEL"},
        {0x98, "ERR_QUEST_FAILED_MISSING_ITEMS"},
        {0x99, "ERR_QUEST_FAILED_WRONG_RACE"},
        {0x9A, "ERR_QUEST_FAILED_NOT_ENOUGH_MONEY"},
        {0x9B, "ERR_QUEST_FAILED_EXPANSION"},
        {0x9C, "ERR_QUEST_ONLY_ONE_TIMED"},
        {0x9D, "ERR_QUEST_NEED_PREREQS"},
        {0x9E, "ERR_QUEST_ALREADY_ON"},
        {0x9F, "ERR_QUEST_ALREADY_DONE"},
        {0xA0, "ERR_QUEST_ALREADY_DONE_DAILY"},
        {0x22E, "ERR_QUEST_FAILED_TOO_MANY_DAILY_QUESTS_I"},
        {0x234, "ERR_QUEST_FAILED_CAIS"},
    });
    for (const auto& [id, key] : kKeys) {
        if (id == error) {
            return key;
        }
    }
    return "ERR_QUEST_NEED_PREREQS";
}

} // namespace

void QuestFrame::onPacket(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestGiverPacket packet,
                          std::vector<Event>& events) {
    std::visit([&](auto& p) { handle(world, gossip, who, p, events); }, packet);
}

// orig: 0x006D0AB0
void QuestFrame::handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestOfferReward& p,
                        std::vector<Event>& events) {
    open(world, gossip, who, {.npc = p.npc, .informer = 0}, Dialog::Reward, p.text, p.quest, 0, events);
    setRewards(world, p.title, p.rewards, p.enableNext, p.suggestedPlayers, p.flags, events);
}

// orig: 0x006D1110, its record callback 0x006D0E10 runs in sync().
void QuestFrame::handle(GameWorld& /*world*/, GossipFrame& /*gossip*/, Subject /*who*/, net::QuestComplete& p,
                        std::vector<Event>& /*events*/) {
    m_completes.push_back(p);
}

// orig: 0x006CD7C0
void QuestFrame::handle(GameWorld& world, GossipFrame& gossip, Subject /*who*/, net::QuestInvalid& p,
                        std::vector<Event>& events) {
    const std::uint32_t error = net::questInvalidError(p.reason);
    gameError(world, invalidKey(error), error == 0x22E ? std::vector<std::string>{"25"} : std::vector<std::string>{});
    finish(world, gossip, false, events);
}

// orig: 0x006CDA70: the message once the record is known, the dialog closes now.
void QuestFrame::handle(GameWorld& world, GossipFrame& gossip, Subject /*who*/, net::QuestFailed& p,
                        std::vector<Event>& events) {
    m_failures.push_back(p);
    finish(world, gossip, false, events);
}

// SMSG_QUESTLOG_FULL: game error 0xA6.
void QuestFrame::handle(GameWorld& world, GossipFrame& /*gossip*/, Subject /*who*/, net::QuestLogFull& /*p*/,
                        std::vector<Event>& /*events*/) {
    gameError(world, "ERR_QUEST_LOG_FULL", {}, false);
}

// orig: 0x006D0240
void QuestFrame::handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestList& p,
                        std::vector<Event>& events) {
    open(world, gossip, who, {.npc = p.npc, .informer = 0}, Dialog::Greeting, p.greeting, 0, 0, events);
    for (auto& q : p.quests) {
        const bool active = q.icon == 3 || q.icon == 4;
        ListQuest row{
            .id = q.id,
            .level = q.level,
            .flags = q.flags,
            .handIn = !active && q.icon == 0, // 0x0058BA00 writes 0 there for an active one
            .repeatable = q.repeatable,
            .title = bounded(std::move(q.title), kTitleBuffer),
        };
        (active ? m_active : m_available).push_back(std::move(row));
    }
    // The giver's emote (0x0071A260) is not played.
    events.push_back(event("QUEST_GREETING"));
}

// orig: 0x006D0460. A player sharing a quest while a dialog is open is answered "busy" (MSG_QUEST_PUSH_RESULT 4);
// there is no quest sharing yet, so it is only logged.
void QuestFrame::handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestDetails& p,
                        std::vector<Event>& events) {
    if (const auto* giver = world.objects().find(p.npc);
        giver != nullptr && isObjectType(*giver, net::ObjectTypeId::Player) && m_npc != 0) {
        log::info("quest: {:#x} shares quest {} while a dialog is open (push result 4 not sent)", p.npc, p.quest);
        return;
    }
    open(world, gossip, who, {.npc = p.npc, .informer = p.informer}, Dialog::Detail, p.details, p.quest, p.autoAccept,
         events);
    m_objectives = bounded(expandQuestText(p.objectives, who()), kTextBuffer); // 0x0058C720
    setRewards(world, p.title, p.rewards, p.activateAccept, p.suggestedPlayers, p.flags, events);
}

// orig: 0x006D08F0 -> 0x0058BA80
void QuestFrame::handle(GameWorld& world, GossipFrame& gossip, Subject who, net::QuestRequestItems& p,
                        std::vector<Event>& events) {
    open(world, gossip, who, {.npc = p.npc, .informer = 0}, Dialog::Progress, p.text, p.quest, 0, events);
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
        m_rows[i].required = Item{};
        if (i < p.items.size()) {
            m_rows[i].required = Item{
                .item = p.items[i].item,
                .displayId = p.items[i].displayId,
                .count = p.items[i].count,
            };
        }
    }
    m_title = bounded(p.title.empty() ? std::string(" ") : p.title, kTitleBuffer);
    m_moneyToGet = static_cast<std::uint32_t>(p.money);
    m_completable = p.completable;
    m_flag664 = p.closeOnCancel;
    m_suggested = p.suggestedPlayers;
    m_flags = p.flags;
    events.push_back(event("QUEST_PROGRESS"));
}

// orig: 0x0058C5A0
bool QuestFrame::open(GameWorld& world, GossipFrame& gossip, Subject who, Givers givers, Dialog dialog,
                      const std::string& text, std::uint32_t quest, std::uint8_t autoAccept,
                      std::vector<Event>& events) {
    const std::uint64_t npc = givers.npc;
    const std::uint64_t informer = givers.informer;
    const auto* giver = world.objects().find(npc);
    if (giver == nullptr || !(object::isUnit(*giver) || isObjectType(*giver, net::ObjectTypeId::Item) ||
                              isObjectType(*giver, net::ObjectTypeId::GameObject))) {
        return false;
    }
    if (dialog == Dialog::Greeting) {
        // 0x0058B720: the lists and every text.
        m_available.clear();
        m_active.clear();
        m_greeting.clear();
        m_title.clear();
        m_questText.clear();
        m_objectives.clear();
        m_progressText.clear();
        m_rewardText.clear();
        m_suggested = 0;
        m_flag664 = false;
        m_flags = 0;
    }
    std::string parsed = expandQuestText(text, who());
    if (parsed.empty()) {
        parsed = " ";
    }
    switch (dialog) {
    case Dialog::Greeting: m_greeting = bounded(std::move(parsed), kGreetingBuffer); break;
    case Dialog::Detail: m_questText = bounded(std::move(parsed), kTextBuffer); break;
    case Dialog::Progress: m_progressText = bounded(std::move(parsed), kTextBuffer); break;
    case Dialog::Reward: m_rewardText = bounded(std::move(parsed), kTextBuffer); break;
    }
    m_dialog = dialog;
    m_quest = quest;
    m_autoAccept = autoAccept;
    // The giver becomes the "npc" unit (0x0051FCE0), which first releases the old one: an open gossip closes.
    if (world.npcUnit() != npc || !isObjectType(*giver, net::ObjectTypeId::GameObject)) {
        if (world.npcUnit() != 0 && gossip.npc() == world.npcUnit()) {
            for (auto& e : gossip.released()) {
                events.push_back({.name = std::move(e.name), .args = std::move(e.args)});
            }
        }
        world.setNpcUnit(npc);
    }
    m_requestOut = false;
    m_chosenItem = 0;
    m_informer = informer;
    m_npc = npc;
    return true;
}

// orig: 0x0058DD50
void QuestFrame::setRewards(GameWorld& world, const std::string& title, const net::QuestRewards& rewards, bool flag664,
                            std::uint32_t suggested, std::uint32_t flags, std::vector<Event>& events) {
    m_rows = {};
    for (auto& r : m_rows) {
        r.reward.count = 0; // 0x0058B7D0 zeroes the rows; the fill below gives the empty ones a count of 1
        r.required.count = 0;
    }
    for (std::size_t i = 0; i < m_rows.size(); ++i) {
        const auto& c = i < rewards.choices.size() ? rewards.choices[i] : net::QuestItem{.count = 1};
        m_rows[i].choice = {.item = c.item, .displayId = c.displayId, .count = c.count};
        const auto& r = i < rewards.rewards.size() ? rewards.rewards[i] : net::QuestItem{.count = 1};
        m_rows[i].reward = {.item = r.item, .displayId = r.displayId, .count = r.count};
    }
    m_title = bounded(title.empty() ? std::string(" ") : title, kTitleBuffer);
    m_flag664 = flag664;
    m_rewards = rewards;
    if (rewards.money < 0) {
        m_moneyToGet = static_cast<std::uint32_t>(-static_cast<std::int64_t>(rewards.money));
        m_rewardMoney = 0;
    } else {
        m_rewardMoney = static_cast<std::uint32_t>(rewards.money);
        m_moneyToGet = 0;
    }
    // The experience shows only below the player's level cap (PLAYER_FIELD_MAX_LEVEL).
    const auto* self = world.objects().find(world.player());
    m_rewardXp =
        self != nullptr && self->u32(uf::UNIT_FIELD_LEVEL) < self->u32(uf::PLAYER_FIELD_MAX_LEVEL) ? rewards.xp : 0;
    m_suggested = suggested;
    m_flags = flags;
    std::array<QuestRewardReputation, net::kQuestReputations> reputations{};
    for (std::size_t i = 0; i < reputations.size(); ++i) {
        reputations[i] = {
            .faction = rewards.reputationFactions[i],
            .valueId = rewards.reputationValues[i],
            .override = rewards.reputationOverrides[i],
        };
    }
    setReputationRows(world, reputations, rewards.reputationMask);
    events.push_back(event(m_dialog == Dialog::Detail ? "QUEST_DETAIL" : "QUEST_COMPLETE"));
}

// orig: QuestFrame_SetReputationRows @ 0x0058D050 (docs/re/quests.md "Reward reputations")
void QuestFrame::setReputationRows(const GameWorld& world, std::span<const QuestRewardReputation> rewards,
                                   std::uint32_t mask) {
    m_reputationRows = world.reputationRewardRows(rewards, mask);
}

// orig: 0x0058CA70 (the decline sent to a player who shared the quest is not: no sharing yet)
void QuestFrame::finish(GameWorld& world, const GossipFrame& gossip, bool keep, std::vector<Event>& events) {
    if (m_npc == 0 || keep) {
        return;
    }
    const std::uint64_t old = m_npc;
    m_npc = 0;
    m_informer = 0;
    if (gossip.npc() == 0 && world.npcUnit() == old) {
        world.setNpcUnit(0);
    }
    events.push_back(event("QUEST_FINISHED"));
}

// orig: 0x006D0E10
bool QuestFrame::completed(GameWorld& world, const GossipFrame& gossip, const net::QuestComplete& done,
                           const GlobalText& text, std::vector<Event>& events) {
    const auto lookup = world.quest(done.quest);
    if (!lookup.answered) {
        return false;
    }
    const auto* q = lookup.record;
    if (q == nullptr) {
        log::warn("quest: completed quest {} has no record", done.quest);
        return true;
    }
    gameError(world, "ERR_QUEST_COMPLETE_S", {q->title}); // and the sound igQuestListComplete
    if (done.xp != 0) {
        gameError(world, "ERR_QUEST_REWARD_EXP_I", {std::to_string(done.xp)});
    }
    if (static_cast<std::int32_t>(done.money) > 0) {
        gameError(world, "ERR_QUEST_REWARD_MONEY_S", {moneyText(text, done.money)});
    }
    // Not done: the honor (COMBATLOG_HONORAWARD), talent point (LEVEL_UP_CHAR_POINTS) and arena point lines the
    // client adds to the chat, and their counters.
    const auto received = [&](std::uint32_t item, std::uint32_t count) {
        const auto* stats = world.item(item);
        if (stats == nullptr) {
            return; // the client waits for the item cache (0x006CD8C0); we skip it
        }
        const std::string link = itemLink(*stats, item, 0, 0, 0, 0);
        if (count > 1) {
            gameError(world, "ERR_QUEST_REWARD_ITEM_MULT_IS", {std::to_string(count), link});
        } else {
            gameError(world, "ERR_QUEST_REWARD_ITEM_S", {link});
        }
    };
    for (std::size_t i = 0; i < q->rewardItems.size(); ++i) {
        if (static_cast<std::int32_t>(q->rewardItems[i]) > 0) {
            received(q->rewardItems[i], q->rewardItemCounts[i]);
        }
    }
    if (m_chosenItem != 0) {
        received(m_chosenItem, 1);
        m_chosenItem = 0;
    }
    finish(world, gossip, q->nextQuestInChain != 0, events);
    return true;
}

// orig: 0x006CDA70 / its callback 0x006CD940
bool QuestFrame::failed(GameWorld& world, const QuestLog& log, const net::QuestFailed& f) {
    const auto lookup = world.quest(f.quest);
    if (!lookup.answered) {
        return false;
    }
    if (const auto* q = lookup.record) {
        switch (f.reason) {
        case 4:
        case 0x10:
        case 0x32:
            gameError(world, "ERR_QUEST_FAILED_BAG_FULL_S", {q->title});
            gameError(world, "ERR_INV_FULL", {}, false);
            break;
        case 0x11: gameError(world, "ERR_QUEST_FAILED_MAX_COUNT_S", {q->title}); break;
        case 0x4A: gameError(world, "ERR_QUEST_FAILED_TOO_MANY_DAILY_QUESTS_I", {"25"}); break;
        default:
            if (!log.isQuestFailed(f.quest)) {
                gameError(world, "ERR_QUEST_FAILED_S", {q->title});
            }
        }
    }
    return true;
}

// orig: 0x0058CC20 / 0x0058CCB0 - an index equal to the count still goes (the empty row: quest 0).
void QuestFrame::selectQuest(GameWorld& world, int index, bool active) {
    const auto& list = active ? m_active : m_available;
    if (index < 0 || std::cmp_greater(index, list.size()) || index >= 32 || m_requestOut ||
        world.objects().find(world.player()) == nullptr) {
        return;
    }
    const ListQuest empty{};
    const ListQuest& q = std::cmp_less(index, list.size()) ? list[static_cast<std::size_t>(index)] : empty;
    if (active || q.handIn) {
        world.questGiverCompleteQuest(m_npc, q.id);
    } else {
        world.questGiverQueryQuest(m_npc, q.id);
    }
    m_requestOut = true;
}

// orig: 0x0058CD20
std::vector<QuestFrame::Event> QuestFrame::accept(GameWorld& world, const GossipFrame& gossip) {
    std::vector<Event> events;
    if (m_dialog != Dialog::Detail || m_requestOut || world.objects().find(world.player()) == nullptr) {
        return events;
    }
    world.questGiverAcceptQuest(m_informer != 0 ? m_informer : m_npc, m_quest, m_autoAccept);
    m_autoAccept = 0;
    m_requestOut = true;
    finish(world, gossip, false, events);
    return events;
}

// orig: 0x0058CE00
std::vector<QuestFrame::Event> QuestFrame::decline(GameWorld& world, const GossipFrame& gossip) {
    std::vector<Event> events;
    const auto* giver = world.objects().find(m_npc);
    if (m_requestOut || giver == nullptr) {
        return events;
    }
    // Back to the giver's gossip, or its quest list; a player, an item or a dialog that closes on cancel closes.
    if (object::isUnit(*giver) && (giver->u32(uf::UNIT_NPC_FLAGS) & kNpcFlagGossip) != 0 &&
        world.objects().find(world.player()) != nullptr) {
        world.gossipHello(m_npc);
        m_requestOut = true;
        return events;
    }
    if (isObjectType(*giver, net::ObjectTypeId::Player) || isObjectType(*giver, net::ObjectTypeId::Item) || m_flag664) {
        finish(world, gossip, false, events);
        return events;
    }
    if (isObjectType(*giver, net::ObjectTypeId::GameObject)) {
        // The object's use again (its vtable +0xB0): openwow's game object use is the app's; the dialog stays.
        log::debug("quest: decline at a game object ({:#x}) does not use it again yet", m_npc);
        m_requestOut = true;
        return events;
    }
    world.questGiverHello(m_npc);
    m_requestOut = true;
    return events;
}

// orig: 0x0058CF40 (the sound 0x21 is not played)
void QuestFrame::complete(GameWorld& world) {
    if (m_dialog != Dialog::Progress || m_requestOut || world.objects().find(world.player()) == nullptr) {
        return;
    }
    world.questGiverRequestReward(m_npc, m_quest);
    m_requestOut = true;
}

// orig: 0x0058D350 - CloseQuest(0, quest, 1)
std::vector<QuestFrame::Event> QuestFrame::close(GameWorld& world, const GossipFrame& gossip) {
    std::vector<Event> events;
    finish(world, gossip, false, events);
    return events;
}

// orig: 0x0058CFA0
bool QuestFrame::getReward(GameWorld& world, int choice) {
    if (m_dialog != Dialog::Reward) {
        return true;
    }
    if (world.objects().find(world.player()) == nullptr || m_requestOut) {
        return true;
    }
    if (const int choices = choiceCount(); choices > 0) {
        if (choice >= choices || choice < 0) {
            return false;
        }
        m_chosenItem = m_rows[static_cast<std::size_t>(choice)].choice.item;
    }
    world.questGiverChooseReward(m_npc, m_quest, choice < 1 ? 0 : static_cast<std::uint32_t>(choice));
    m_requestOut = true;
    return true;
}

} // namespace ow::ui
