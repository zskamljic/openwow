/// @file gossip_frame.cpp
/// The client's GossipInfo.cpp (T-0334; docs/re/gossip.md).

#include "ow/ui/gossip_frame.hpp"

#include "ow/core/log.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"

#include <random>
#include <utility>

namespace ow::ui {

namespace {

namespace uf = net::uf;

constexpr std::size_t kTextBuffer = 0x800; // 0x00C00EF0

GossipFrame::Event event(std::string name, std::vector<EventArg> args = {}) {
    return {.name = std::move(name), .args = std::move(args)};
}

/// Active quests are the ones with icon 3 or 4 (0x0058A6C0).
bool isActive(const net::GossipQuest& q) { return q.icon == 3 || q.icon == 4; }

} // namespace

GossipFrame::GossipFrame(Random random) : m_random(std::move(random)) {
    if (!m_random) {
        m_random = [engine = std::minstd_rand{std::random_device{}()}] mutable {
            return std::uniform_real_distribution<float>(0.0f, 1.0f)(engine);
        };
    }
}

std::vector<GossipFrame::Event> GossipFrame::sync(GameWorld& world, Subject who) {
    std::vector<Event> events;
    step(world, who, events);
    // The "npc" unit is the gossip's NPC while one is open (0x0051FCE0 sets it, the close releases it - unless
    // another window, the quest dialog, holds it by then).
    if (m_npc != 0) {
        world.setNpcUnit(m_npc);
    } else if (m_held != 0 && world.npcUnit() == m_held) {
        world.setNpcUnit(0);
    }
    m_held = m_npc;
    return events;
}

void GossipFrame::step(GameWorld& world, Subject who, std::vector<Event>& events) {
    for (auto& packet : world.takeGossip()) {
        if (packet) {
            onMessage(world, std::move(*packet), events);
            show(world, who, events);
        } else {
            setNpc(0, events);  // SMSG_GOSSIP_COMPLETE (0x0058A840)
            world.setBanker(0); // GameUI_CloseNpcWindows (0x00512E60) closes the bank as well
        }
    }
    // The npccache callback (0x0058AAE0): the text came, show the menu now (or close for "no such text").
    if (m_showPending) {
        show(world, who, events);
    }
    if (m_npc == 0) {
        return;
    }
    // 0x0071A0B0: the NPC losing its gossip flag closes the gossip.
    if (const auto* npc = world.objects().find(m_npc); npc != nullptr && object::isUnit(*npc)) {
        const std::uint32_t flags = npc->u32(uf::UNIT_NPC_FLAGS);
        const bool lost = (m_npcFlags & net::npc_flag::Gossip) != 0 && (flags & net::npc_flag::Gossip) == 0;
        m_npcFlags = flags;
        if (lost) {
            log::debug("gossip: {:#x} is no longer a gossip npc", m_npc);
            setNpc(0, events);
            return;
        }
    }
    // 0x0051FDE0: gone, no longer one we may talk to, or out of reach. It releases g_npcGuid first
    // (0x00518D50), whose window - ours - closes through 0x00512E60: GOSSIP_CLOSED once.
    if (!world.npcInteractionHolds(m_npc)) {
        log::debug("gossip: {:#x} out of reach", m_npc);
        m_npc = 0;
        m_menuId = 0;
        events.push_back(event("GOSSIP_CLOSED"));
    }
}

std::vector<const net::GossipQuest*> GossipFrame::quests(bool active) const {
    std::vector<const net::GossipQuest*> out;
    for (const auto& q : m_quests) {
        if (q.id == 0) {
            break; // the client's lists end at the first empty row
        }
        if (isActive(q) == active) {
            out.push_back(&q);
        }
    }
    return out;
}

void GossipFrame::onMessage(GameWorld& world, net::GossipMessage menu, std::vector<Event>& events) {
    // orig: 0x0058B1B0.
    setNpc(menu.guid, events);
    clearMenu();
    if (const auto* npc = world.objects().find(menu.guid); npc != nullptr && object::isUnit(*npc)) {
        m_npcFlags = npc->u32(uf::UNIT_NPC_FLAGS);
    }
    m_menuId = menu.menuId;
    m_optionCount = static_cast<int>(menu.options.size());
    for (std::size_t i = 0; i < menu.options.size(); ++i) {
        m_options[i] = std::move(menu.options[i]);
    }
    m_quests = std::move(menu.quests);
    m_textId = menu.textId;
    m_showPending = true;
}

// orig: SetGossipNpc 0x0058A550. A new NPC becomes the "npc" unit (0x0051FCE0), which first releases the old
// one (0x00518D50 -> 0x00512E60): a gossip open with another NPC closes (GOSSIP_CLOSED). Closing (guid 0) also
// releases the "npc" unit while no quest dialog holds it; that release closes the gossip it belongs to - this
// one - before SetGossipNpc goes on to clear it and fire GOSSIP_CLOSED itself, so the event comes twice.
void GossipFrame::setNpc(std::uint64_t guid, std::vector<Event>& events) {
    if (guid == m_npc) {
        return;
    }
    if (m_npc != 0) {
        events.push_back(event("GOSSIP_CLOSED")); // the release through 0x00512E60
    }
    m_npc = guid;
    if (guid == 0) {
        m_menuId = 0;
        events.push_back(event("GOSSIP_CLOSED"));
    }
}

// orig: 0x0058A7B0 - the options and the quest list; the text and the npc stay.
void GossipFrame::clearMenu() {
    m_optionCount = 0;
    m_options = {};
    m_quests.clear();
}

void GossipFrame::show(GameWorld& world, Subject who, std::vector<Event>& events) {
    // orig: 0x0058AC30. Text id 0 is never looked up: the menu waits for good.
    if (m_textId == 0) {
        m_textPending = true;
        m_showPending = false;
        return;
    }
    const auto lookup = world.npcText(m_textId, m_npc);
    if (!lookup.answered) {
        m_textPending = true; // 0x00C00BE8: selecting waits for the text
        return;
    }
    m_showPending = false;
    if (lookup.text == nullptr) {
        setNpc(0, events); // the cache's "not found" callback (0x0058AAE0 with 0)
        return;
    }
    m_textPending = false;
    const auto* npc = world.objects().find(m_npc);
    if (npc == nullptr || world.objects().find(world.player()) == nullptr) {
        return;
    }
    // The sex the text is for: a unit's own (UNIT_FIELD_BYTES_0 byte 2, 1 female), else the female text when
    // the first male text is empty.
    const auto& entries = lookup.text->entries;
    const bool female = object::isUnit(*npc) ? npc->byte(uf::UNIT_FIELD_BYTES_0, 2) == 1 : entries[0].text[0].empty();
    const std::size_t sex = female ? 1 : 0;
    // One of the texts by its probability: r in [1, 2), the first text whose running sum reaches (2 - r) * sum.
    float total = 0.0f;
    for (const auto& e : entries) {
        if (!e.text[sex].empty()) {
            total += e.probability;
        }
    }
    const float r = 1.0f + m_random();
    const float threshold = (2.0f - r) * total;
    const net::NpcText::Entry* picked = nullptr;
    float sum = 0.0f;
    for (const auto& e : entries) {
        if (e.text[sex].empty()) {
            continue;
        }
        sum += e.probability;
        if (sum >= threshold) {
            picked = &e;
            break;
        }
    }
    if (picked == nullptr) {
        log::warn("gossip: Missing gossip text! (text {})", m_textId);
        setNpc(0, events);
        return;
    }
    // The text's emotes on the NPC (0x007207C0): the pairs up to the first without an emote, at most 3.
    std::vector<net::QuestEmote> pairs;
    for (std::size_t i = 0; i < picked->emote.size() && picked->emote[i] != 0; ++i) {
        pairs.push_back({.emote = picked->emote[i], .delay = picked->delay[i]});
    }
    if (!pairs.empty()) { // the npc is there (checked above)
        world.playEmoteChain(m_npc, pairs);
    }
    // Not done: the client garbles a text in a language the player does not know (0x00505930); the texts are taken
    // as they are.
    m_text = expandQuestText(picked->text[sex], who());
    if (m_text.size() >= kTextBuffer) {
        m_text.resize(kTextBuffer - 1);
    }
    events.push_back(event("GOSSIP_SHOW"));
}

std::vector<GossipFrame::Event> GossipFrame::selectOption(GameWorld& world, int index, const std::string& code,
                                                          bool confirmed) {
    // orig: 0x0058AF10.
    if (m_textPending || index < 0 || std::cmp_greater_equal(index, m_options.size())) {
        return {};
    }
    const auto& row = m_options[static_cast<std::size_t>(index)];
    if (!row) {
        return {};
    }
    const int number = index + 1;
    if (!row->boxText.empty() && !confirmed) {
        return {
            event("GOSSIP_CONFIRM", {static_cast<double>(number), row->boxText, static_cast<double>(row->boxMoney)}),
        };
    }
    if (row->coded && code.empty()) {
        return {event("GOSSIP_ENTER_CODE", {static_cast<double>(number)})};
    }
    if (const auto* self = world.objects().find(world.player());
        self != nullptr && self->u32(uf::PLAYER_FIELD_COINAGE) < row->boxMoney) {
        log::debug("gossip: option {} costs {} copper, we have less (error 0x28 not shown yet)", number, row->boxMoney);
        return {};
    }
    world.selectGossipOption(m_npc, m_menuId, row->id, row->coded ? std::optional<std::string>(code) : std::nullopt);
    // The banker icon (6, docs/protocol/gossip.md) sends CMSG_BANKER_ACTIVATE; the server's 0x1B8 opens the bank.
    if (row->icon == 6) {
        world.activateBanker(m_npc);
    }
    clearMenu();
    return {event("GOSSIP_CONFIRM_CANCEL")};
}

void GossipFrame::selectQuest(GameWorld& world, int index, bool active) const {
    // orig: 0x0058B070 (available) / 0x0058B120 (active).
    const auto list = quests(active);
    if (index < 0 || std::cmp_greater_equal(index, list.size()) || world.objects().find(world.player()) == nullptr) {
        return;
    }
    const net::GossipQuest& q = *list[static_cast<std::size_t>(index)];
    // An available quest with icon 0 is handed in (0x18A) as the active ones are; the rest is asked about (0x186).
    if (active || q.icon == 0) {
        world.questGiverCompleteQuest(m_npc, q.id);
    } else {
        world.questGiverQueryQuest(m_npc, q.id);
    }
}

std::vector<GossipFrame::Event> GossipFrame::close(GameWorld& world) {
    std::vector<Event> events;
    if (m_npc == 0) {
        return events; // SetGossipNpc(0) with none: nothing (the quest dialog's NPC stays the "npc" unit)
    }
    setNpc(0, events);
    world.setNpcUnit(0);
    world.setBanker(0);
    m_held = 0;
    return events;
}

std::vector<GossipFrame::Event> GossipFrame::released() {
    std::vector<Event> events;
    if (m_npc != 0) {
        m_npc = 0;
        m_menuId = 0;
        m_held = 0;
        events.push_back(event("GOSSIP_CLOSED"));
    }
    return events;
}

} // namespace ow::ui
