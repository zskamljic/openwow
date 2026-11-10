/// @file trainer_frame.cpp
/// The client's ClassTrainerFrame.cpp and the trainer handler of Player_C.cpp (T-0336; docs/re/merchant.md
/// "Trainers").

#include "ow/ui/trainer_frame.hpp"

#include "trainer_rules.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/gossip_frame.hpp"

#include <algorithm>
#include <utility>

namespace ow::ui {

namespace {

namespace uf = net::uf;

TrainerFrame::Event event(std::string name) { return {.name = std::move(name), .args = {}}; }

constexpr std::size_t kGreetingBuffer = 0x800; // 0x00C0DC90

} // namespace

std::vector<TrainerFrame::Event> TrainerFrame::sync(GameWorld& world, GossipFrame& gossip, Subject who,
                                                    std::uint32_t typeFilter) {
    std::vector<Event> events;
    // orig: 0x006D1F20 - asking a trainer for its list first closes the one open (0x005940E0 with 0).
    if (const std::uint32_t asks = world.trainerAsks(); asks != m_asks) {
        m_asks = asks;
        if (m_trainer != 0) {
            for (auto& e : close(world)) {
                events.push_back(std::move(e));
            }
        }
    }
    for (auto& packet : world.takeTrainer()) {
        if (const auto* list = std::get_if<net::TrainerList>(&packet)) {
            onList(world, gossip, *list, who, typeFilter, events);
        } else if (const auto* failed = std::get_if<net::TrainerBuyFailed>(&packet)) {
            // orig: 0x006D8410 - console lines only.
            static constexpr std::array<const char*, 3> kReasons{
                "Trainer service %d unavailable",
                "Not enough money for trainer service %d",
                "Not enough skill points for trainer service %d",
            };
            if (failed->reason < kReasons.size()) {
                log::info("trainer: {} ({})", kReasons[failed->reason], failed->spell);
            }
        }
    }
    if (m_trainer != 0) {
        if (world.npcUnit() != m_trainer && m_held != 0) {
            // Another window took the "npc" unit (0x0051FCE0 -> 0x00512E60 -> 0x005940E0 with 0).
            m_held = 0;
            m_trainer = 0;
            events.push_back(event("TRAINER_CLOSED"));
        } else if (m_held != 0 && !world.npcInteractionHolds(m_trainer)) {
            // 0x0051FDE0: out of reach - the release closes the trainer through 0x00512E60.
            log::debug("trainer: {:#x} out of reach", m_trainer);
            events.push_back(event("TRAINER_CLOSED"));
            world.setNpcUnit(0);
            m_held = 0;
            m_trainer = 0;
        }
    }
    // orig: 0x00596B00's callers - a spell learned, the money, a skill or the level changed: the states again.
    if (const std::uint64_t signature = playerSignature(world); signature != m_signature) {
        m_signature = signature;
        if (m_trainer != 0) {
            refreshStates(world);
            filter(world, typeFilter);
            events.push_back(event("TRAINER_UPDATE"));
        }
    }
    return events;
}

const TrainerFrame::Row* TrainerFrame::row(int index) const {
    return index >= 0 && static_cast<std::size_t>(index) < m_rows.size() ? &m_rows[static_cast<std::size_t>(index)]
                                                                         : nullptr;
}

std::optional<int> TrainerFrame::headerGroup(int index) const {
    const Row* r = row(index);
    if (r == nullptr || r->spell >= 0) {
        return std::nullopt;
    }
    const auto it = std::ranges::find(m_groups, r->group, &Group::key);
    return it != m_groups.end() ? std::optional(static_cast<int>(it - m_groups.begin())) : std::nullopt;
}

std::optional<int> TrainerFrame::selection() const {
    if (m_selection == 0) {
        return std::nullopt;
    }
    const auto it = std::ranges::find(m_rows, m_selection, &Row::spell);
    return it != m_rows.end() ? std::optional(static_cast<int>(it - m_rows.begin())) : std::nullopt;
}

void TrainerFrame::select(int index) {
    const Row* r = row(index);
    m_selection = r != nullptr && r->spell >= 0 ? r->spell : 0;
}

void TrainerFrame::buy(GameWorld& world, int index) const {
    // A header's state byte is whatever its row's memory held in the client (0x00596450 sets only its spell and
    // key), so the client may send one; openwow sends only services.
    if (const Row* r = row(index); r != nullptr && r->spell >= 0 && r->service.state == kAvailable) {
        world.trainerBuySpell(m_trainer, static_cast<std::uint32_t>(r->spell));
    }
}

std::vector<TrainerFrame::Event> TrainerFrame::setSkillLineFilter(const GameWorld& world, std::uint32_t mask,
                                                                  std::uint32_t typeFilter) {
    m_skillLineFilter = mask;
    return refilter(world, typeFilter);
}

std::vector<TrainerFrame::Event> TrainerFrame::setExpanded(const GameWorld& world, std::uint32_t mask,
                                                           std::uint32_t typeFilter) {
    m_expanded = mask;
    return refilter(world, typeFilter);
}

std::vector<TrainerFrame::Event> TrainerFrame::refilter(const GameWorld& world, std::uint32_t typeFilter) {
    filter(world, typeFilter);
    return {event("TRAINER_UPDATE")};
}

std::vector<TrainerFrame::Event> TrainerFrame::close(GameWorld& world) {
    std::vector<Event> events;
    if (m_trainer == 0) {
        return events;
    }
    // orig: 0x005940E0 with 0 - TRAINER_CLOSED, then the "npc" unit released (when it is ours).
    events.push_back(event("TRAINER_CLOSED"));
    if (world.npcUnit() == m_trainer) {
        world.setNpcUnit(0);
    }
    m_trainer = 0;
    m_held = 0;
    m_rows.clear();
    m_groups.clear();
    m_visible = 0;
    return events;
}

void TrainerFrame::setTrainer(GameWorld& world, GossipFrame& gossip, std::uint64_t guid, std::uint32_t type,
                              std::vector<Event>& events) {
    // orig: 0x005940E0 - nothing for the trainer already open (its type stays).
    if (guid == m_trainer) {
        return;
    }
    if (guid != world.player()) {
        // 0x0051FCE0 releases the old "npc" unit first: a gossip on it closes (once).
        if (const std::uint64_t old = world.npcUnit(); old != 0 && gossip.npc() == old) {
            for (auto& e : gossip.released()) {
                events.push_back({.name = std::move(e.name), .args = std::move(e.args)});
            }
        }
        world.setNpcUnit(guid);
        m_held = guid;
    }
    m_trainer = guid;
    m_type = type;
}

void TrainerFrame::onList(GameWorld& world, GossipFrame& gossip, const net::TrainerList& list, Subject who,
                          std::uint32_t typeFilter, std::vector<Event>& events) {
    // orig: 0x006D12C0 - only the trainer asked for (0x00C9EAD8) or the gossip's NPC.
    if (list.trainer != world.trainerAsked() && list.trainer != gossip.npc()) {
        log::debug("trainer: list from {:#x}, which we did not ask", list.trainer);
        return;
    }
    setTrainer(world, gossip, list.trainer, list.type, events);
    // orig: 0x00596450 - the rows, grouped; a service whose group key is 0 is dropped.
    m_skillLineFilter = 0xFFFFFFFF;
    m_expanded = 0xFFFFFFFF;
    m_rows.clear();
    m_groups.clear();
    for (const auto& s : list.services) {
        const std::uint32_t key = groupKey(world, s.spell);
        if (key == 0) {
            continue;
        }
        const bool profession = s.profDialog != 0 || s.profButton != 0;
        auto group = std::ranges::find(m_groups, key, &Group::key);
        if (group == m_groups.end()) {
            m_groups.push_back(
                {.key = key, .counts = {}, .shown = false, .collapsed = false, .profession = profession});
            group = m_groups.end() - 1;
        } else if (group->profession) {
            group->profession = profession;
        }
        if (s.state < group->counts.size()) {
            ++group->counts[s.state];
        }
        m_rows.push_back({.spell = static_cast<std::int32_t>(s.spell), .group = key, .service = s, .visible = false});
    }
    sortGroups(world);
    for (const auto& g : m_groups) {
        auto& header = m_rows.emplace_back();
        header.spell = -1;
        header.group = g.key;
    }
    filter(world, typeFilter);
    if (!list.greeting.empty()) {
        m_greeting = expandQuestText(list.greeting, who());
        if (m_greeting.size() >= kGreetingBuffer) {
            m_greeting.resize(kGreetingBuffer - 1);
        }
    }
    m_signature = playerSignature(world);
    events.push_back(event("TRAINER_SHOW"));
}

std::uint32_t TrainerFrame::groupKey(const GameWorld& world, std::uint32_t spell) const {
    const auto rec = trainer::spellRecord(world, spell);
    if (m_type == kTradeskillType) {
        // orig: 0x00596450 - passives, skill steps, the rest.
        if (!rec) {
            return kLearnGroup;
        }
        if ((rec->getUInt32(db::schema::Spell::kAttributes) & trainer::kAttrPassive) != 0) {
            return kPassiveGroup;
        }
        for (int i = 0; i < 3; ++i) {
            if (trainer::effect(*rec, i) == trainer::kEffectSkillStep) {
                return kStepGroup;
            }
        }
        return kLearnGroup;
    }
    // orig: 0x00594AE0 - the skill line of what it teaches (its first LEARN_SPELL not for the pet), else its own.
    if (!rec) {
        return 0;
    }
    return world.spellSkillLine(trainer::taughtSpell(*rec, spell));
}

void TrainerFrame::sortGroups(const GameWorld& world) {
    if (m_type == kTradeskillType) {
        std::ranges::stable_sort(m_groups, {}, &Group::key); // orig: 0x00593CE0
        return;
    }
    // orig: 0x005941B0 - the profession groups last, then by the skill line's name.
    std::ranges::stable_sort(m_groups, [&](const Group& a, const Group& b) {
        if (a.key == b.key) {
            return false;
        }
        if (a.profession != b.profession) {
            return !a.profession;
        }
        return compareText(trainer::skillLineName(world, a.key), trainer::skillLineName(world, b.key)) < 0;
    });
}

void TrainerFrame::filter(const GameWorld& world, std::uint32_t typeFilter) {
    // orig: 0x00594BA0
    for (std::size_t gi = 0; gi < m_groups.size(); ++gi) {
        auto& g = m_groups[gi];
        const std::uint32_t bit = gi < 32 ? 1U << gi : 0;
        bool passes = false;
        for (std::size_t s = 0; s < g.counts.size() && !passes; ++s) {
            passes = (typeFilter & (1U << s)) != 0 && g.counts[s] != 0;
        }
        g.shown = passes && (m_skillLineFilter & bit) != 0;
        g.collapsed = (m_expanded & bit) == 0;
    }
    m_visible = 0;
    for (auto& r : m_rows) {
        r.visible = rowVisible(r, typeFilter);
        m_visible += r.visible ? 1 : 0;
    }
    sortRows(world);
    // The selection: the first visible available service, else the second row's spell.
    const auto first = std::ranges::find_if(
        m_rows, [](const Row& r) { return r.spell > 0 && r.service.state == kAvailable && r.visible; });
    if (first != m_rows.end()) {
        m_selection = first->spell;
    } else {
        m_selection = m_rows.size() < 2 ? 0 : std::max(m_rows[1].spell, 0);
    }
}

bool TrainerFrame::rowVisible(const Row& r, std::uint32_t typeFilter) const {
    const bool passes = r.spell < 0 || (r.service.state < 32 && (typeFilter & (1U << r.service.state)) != 0);
    if (!passes || m_groups.empty()) {
        return passes;
    }
    const auto it = std::ranges::find(m_groups, r.group, &Group::key);
    const Group& g = it != m_groups.end() ? *it : m_groups.front();
    return g.shown && (r.spell < 0 || !g.collapsed);
}

namespace {

/// 0x005947D0 keeps the last group with the key, 0 when none has it.
std::size_t groupIndex(const std::vector<TrainerFrame::Group>& groups, std::uint32_t key) {
    std::size_t found = 0;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        if (groups[i].key == key) {
            found = i;
        }
    }
    return found;
}

/// The last of the sorts' keys, two services of the same group: (the level,) the skill needed, the name (and rank).
int compareServices(const GameWorld& world, bool tradeskill, const TrainerFrame::Row& a, const TrainerFrame::Row& b) {
    using db::schema::Spell;
    const auto ra = trainer::spellRecord(world, static_cast<std::uint32_t>(a.spell));
    const auto rb = trainer::spellRecord(world, static_cast<std::uint32_t>(b.spell));
    if (!ra || !rb) {
        return 0;
    }
    if (!tradeskill && a.service.level != b.service.level) {
        return a.service.level < b.service.level ? -1 : 1;
    }
    if (a.service.skillValue != b.service.skillValue) {
        return a.service.skillValue < b.service.skillValue ? -1 : 1;
    }
    const int byName = compareText(ra->getString(Spell::kSpellName), rb->getString(Spell::kSpellName));
    if (byName != 0 || tradeskill) {
        return byName;
    }
    return compareText(ra->getString(Spell::kRank), rb->getString(Spell::kRank));
}

} // namespace

void TrainerFrame::sortRows(const GameWorld& world) {
    // orig: 0x005947D0 (class trainers: by group index) and 0x005949A0 (profession trainers: by group key) - the
    // visible rows first, then the group, the header first, then the services' own order.
    const bool tradeskill = m_type == kTradeskillType;
    const auto compare = [&](const Row& a, const Row& b) -> int {
        if (a.visible != b.visible) {
            return a.visible ? -1 : 1;
        }
        if (!a.visible) {
            return 0;
        }
        const std::size_t ga = tradeskill ? a.group : groupIndex(m_groups, a.group);
        const std::size_t gb = tradeskill ? b.group : groupIndex(m_groups, b.group);
        if (ga != gb) {
            return ga < gb ? -1 : 1;
        }
        if (a.spell < 0 || b.spell < 0) {
            return a.spell < 0 ? -1 : 1;
        }
        return compareServices(world, tradeskill, a, b);
    };
    std::ranges::stable_sort(m_rows, [&](const Row& a, const Row& b) { return compare(a, b) < 0; });
}

void TrainerFrame::refreshStates(const GameWorld& world) {
    // orig: 0x00596B00
    for (auto& r : m_rows) {
        if (r.spell >= 0) {
            r.service.state = trainer::serviceState(world, r.service);
        }
    }
    recount();
}

void TrainerFrame::recount() {
    for (auto& g : m_groups) {
        g.counts = {};
        g.profession = true;
    }
    for (const auto& r : m_rows) {
        if (r.spell == -1) {
            continue;
        }
        if (const auto it = std::ranges::find(m_groups, r.group, &Group::key);
            it != m_groups.end() && r.service.state < it->counts.size()) {
            ++it->counts[r.service.state];
        }
    }
}

std::uint64_t TrainerFrame::playerSignature(const GameWorld& world) {
    const auto* self = world.objects().find(world.player());
    if (self == nullptr) {
        return 0;
    }
    // FNV-1a over what the refresh reads.
    std::uint64_t h = 1469598103934665603ULL;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(self->u32(uf::PLAYER_FIELD_COINAGE));
    mix(self->u32(uf::UNIT_FIELD_LEVEL));
    for (std::uint16_t i = 0; i < trainer::kSkillSlots * 3; ++i) {
        mix(self->u32(static_cast<std::uint16_t>(uf::PLAYER_SKILL_INFO_1_1 + i)));
    }
    if (const auto* book = world.spellBook()) {
        mix(book->spells.size());
        for (const auto id : book->spells) {
            mix(id);
        }
    }
    return h;
}

} // namespace ow::ui
