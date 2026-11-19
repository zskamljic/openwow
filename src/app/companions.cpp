/// @file companions.cpp
/// app::Companions (companions.hpp): the critter and mount lists, docs/re/companions.md.

#include "ow/app/companions.hpp"

#include "ow/client/session.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/quest_text.hpp"

#include <algorithm>
#include <iterator>
#include <ranges>

namespace ow::app {

namespace uf = net::uf;

namespace {

// The creature query the client sends for a companion carries a made-up guid: high 0x1FE00000, low the spell
// (orig: 0x00542030 builds it from the spell id, sign-extended).
std::uint64_t queryGuid(std::uint32_t spell) {
    const std::uint64_t high = (spell & 0x80000000u) != 0 ? 0xFFFFFFFFu : 0x1FE00000u;
    return (high << 32) | spell;
}

std::uint32_t creatureOf(const SpellInfo& spell) { return static_cast<std::uint32_t>(spell.miscValue[0]); }

std::size_t listIndex(ui::CompanionType type) { return type == ui::CompanionType::Critter ? 0 : 1; }

} // namespace

ui::CompanionType companionType(const SpellInfo& spell) {
    if (spell.effect[0] == kEffectSpellSummon) {
        return ui::CompanionType::Critter;
    }
    return spell.auraName[0] == kAuraMounted ? ui::CompanionType::Mount : ui::CompanionType::Unknown;
}

bool companionOn(const SpellInfo& spell, const Spellbook& book, const client::Session& session) {
    if (!spell.companion) {
        return false;
    }
    const auto* me = session.objects().find(session.playerGuid());
    if (me == nullptr) {
        return false;
    }
    const std::uint64_t critterGuid = me->u64(uf::UNIT_FIELD_CRITTER);
    const auto* critter = critterGuid != 0 ? session.objects().find(critterGuid) : nullptr;
    for (std::size_t e = 0; e < spell.effect.size(); ++e) {
        if (spell.effect[e] != kEffectSpellSummon) {
            continue;
        }
        const auto creature = static_cast<std::uint32_t>(spell.miscValue[e]);
        if (critter != nullptr && critter->u32(uf::OBJECT_FIELD_ENTRY) == creature &&
            critter->u64(uf::UNIT_FIELD_CREATEDBY) == session.playerGuid()) {
            return true;
        }
        if (spell.summonSlot == kSummonSlotCompanion) {
            return guidEntry(critterGuid) == creature;
        }
    }
    // The toggled-aura part (a positive aura of the spell itself) comes between these two in the client; the caller
    // asks spellOn for it. A mount's aura is positive, so the order makes no difference.
    if (spell.auraName[0] != kAuraMounted) {
        return false;
    }
    const auto* auras = session.spells().aurasOf(session.playerGuid());
    if (auras == nullptr) {
        return false;
    }
    return std::ranges::any_of(*auras, [&](const auto& entry) {
        const SpellInfo* other = book.find(entry.second.slot.spellId);
        return other != nullptr && other->auraName[0] == kAuraMounted && other->miscValue[0] == spell.miscValue[0];
    });
}

std::span<const std::uint32_t> Companions::list(ui::CompanionType type) const {
    if (type == ui::CompanionType::Unknown) {
        return {};
    }
    return m_lists.at(listIndex(type));
}

std::vector<ui::CompanionEvent> Companions::takeEvents() { return std::exchange(m_events, {}); }

void Companions::update(const Spellbook& book, client::Session& session) {
    const auto& spells = session.spells();
    if (spells.initialSpellsCount() != m_initialSpells) {
        // Entering the world (orig: 0x006E7F50): SpellBook_Clear empties the lists, every spell is added without
        // being announced, then the lists are sorted.
        m_initialSpells = spells.initialSpellsCount();
        m_knownGeneration = spells.knownGeneration();
        for (auto& l : m_lists) {
            l.clear();
        }
        m_pending.clear();
        m_known = spells.known();
        for (const std::uint32_t spell : m_known) {
            add(book, session, spell, false);
        }
        sort(book, session);
    } else if (spells.knownGeneration() != m_knownGeneration) {
        m_knownGeneration = spells.knownGeneration();
        // SMSG_REMOVED_SPELL / SMSG_LEARNED_SPELL / SMSG_SUPERCEDED_SPELL: the old goes before the new comes.
        const auto& now = spells.known();
        std::vector<std::uint32_t> gone;
        std::vector<std::uint32_t> come;
        std::ranges::set_difference(m_known, now, std::back_inserter(gone));
        std::ranges::set_difference(now, m_known, std::back_inserter(come));
        m_known = now;
        for (const std::uint32_t spell : gone) {
            remove(book, session, spell);
        }
        for (const std::uint32_t spell : come) {
            add(book, session, spell, true);
        }
    }
    answers(book, session);
    playerState(book, session);
}

// orig: 0x00542030's companion part. Appended to its list; the creature's name asked for (0x0067B6A0 with the
// callback 0x0053EBC0). Cached already: a learned one is announced at once (ERR_LEARN_COMPANION_S, the sort,
// COMPANION_LEARNED); else the lists wait for the answer. Not done: the tutorials it flags (0x33 for a critter,
// 0x34 for a mount; 0x00530840).
void Companions::add(const Spellbook& book, client::Session& session, std::uint32_t spell, bool announce) {
    const SpellInfo* info = book.find(spell);
    if (info == nullptr || !info->companion) {
        return;
    }
    const ui::CompanionType type = companionType(*info);
    if (type == ui::CompanionType::Unknown) {
        return; // a companion is a critter or a mount (Spell_IsCompanion's two ways), never this
    }
    m_lists.at(listIndex(type)).push_back(spell);
    const std::uint32_t creature = creatureOf(*info);
    if (session.creatureName(creature, queryGuid(spell)) != nullptr) {
        if (announce) {
            learned(book, session, creature);
        }
        return;
    }
    if (session.creatureQueryPending(creature)) {
        m_pending.push_back({.spell = spell, .creature = creature, .announce = announce});
    }
    // Neither cached nor asked: a creature the server does not know (or entry 0). The client's cache would answer
    // the callback with no record: nothing is announced, and the sort waits for no one.
}

// orig: 0x0053EBC0 for a learned one whose name came, and 0x00542030 for one cached already: the chat line
// (GameError_Show 0x3E, ERR_LEARN_COMPANION_S with the creature's name), the sort, COMPANION_LEARNED.
void Companions::learned(const Spellbook& book, client::Session& session, std::uint32_t creature) {
    const auto* name = session.creatureName(creature, 0);
    m_events.push_back({
        .kind = ui::CompanionEvent::Kind::Announce,
        .type = {},
        .learnedName = name != nullptr ? name->name : std::string(),
    });
    sort(book, session);
    m_events.push_back({.kind = ui::CompanionEvent::Kind::Learned, .type = {}, .learnedName = {}});
}

// orig: 0x0053FAD0's companion part: out of its list, the sort, COMPANION_UNLEARNED; nothing for one not in it.
void Companions::remove(const Spellbook& book, client::Session& session, std::uint32_t spell) {
    const SpellInfo* info = book.find(spell);
    if (info == nullptr || !info->companion) {
        return;
    }
    const ui::CompanionType type = companionType(*info);
    if (type == ui::CompanionType::Unknown) {
        return;
    }
    auto& l = m_lists.at(listIndex(type));
    const auto it = std::ranges::find(l, spell);
    if (it == l.end()) {
        return;
    }
    l.erase(it);
    sort(book, session);
    m_events.push_back({.kind = ui::CompanionEvent::Kind::Unlearned, .type = {}, .learnedName = {}});
}

// orig: 0x0053CEC0: nothing while a query is outstanding; each list that has anything sorted by its creatures'
// names (0x0053C7C0: the client's text compare 0x0076EC80; a spell without a cached name after those with one),
// then COMPANION_UPDATE when either had anything. The client's qsort is not stable: two companions of one name may
// come in either order there; ours keep their order.
void Companions::sort(const Spellbook& book, client::Session& session) {
    if (!m_pending.empty()) {
        return;
    }
    const auto nameOf = [&](std::uint32_t spell) -> const std::string* {
        const SpellInfo* info = book.find(spell);
        const auto* creature = info != nullptr ? session.creatureName(creatureOf(*info), 0) : nullptr;
        return creature != nullptr ? &creature->name : nullptr;
    };
    bool any = false;
    for (auto& l : m_lists) {
        if (l.empty()) {
            continue;
        }
        any = true;
        std::ranges::stable_sort(l, [&](std::uint32_t a, std::uint32_t b) {
            const std::string* na = nameOf(a);
            const std::string* nb = nameOf(b);
            if (na == nullptr || nb == nullptr) {
                return na != nullptr && nb == nullptr;
            }
            return ui::compareText(*na, *nb) < 0;
        });
    }
    if (any) {
        m_events.push_back({.kind = ui::CompanionEvent::Kind::Update, .type = {}, .learnedName = {}});
    }
}

// orig: 0x0053EBC0, the creature cache's callback for each query: one fewer outstanding; a learned companion's name
// announced (the chat line, the sort, COMPANION_LEARNED); else the sort once none is left.
void Companions::answers(const Spellbook& book, client::Session& session) {
    for (std::size_t i = 0; i < m_pending.size();) {
        if (session.creatureQueryPending(m_pending[i].creature)) {
            ++i;
            continue;
        }
        const Pending done = m_pending[i];
        m_pending.erase(m_pending.begin() + static_cast<std::ptrdiff_t>(i));
        const bool found = session.creatureName(done.creature, 0) != nullptr;
        if (found && done.announce) {
            learned(book, session, done.creature);
        } else if (m_pending.empty()) {
            sort(book, session);
        }
    }
}

// COMPANION_UPDATE with "MOUNT" for each MOUNTED aura that came or went on the player (orig: CGUnit_C_OnAuraApplied
// 0x00724820 and CGUnit_C_OnAuraRemoved 0x0071E930 -> 0x0053B440(1)), and with "CRITTER" when the player's critter
// changed (0x006CF6C0, the UNIT_FIELD_CRITTER callback -> 0x0053B440(0)).
void Companions::playerState(const Spellbook& book, const client::Session& session) {
    const std::uint64_t player = session.playerGuid();
    const auto* me = session.objects().find(player);
    if (me == nullptr) {
        m_playerSeen = false;
        m_playerGuid = 0;
        m_auraGeneration = session.spells().auraGeneration();
        m_mountAuras.clear();
        m_critter = 0;
        return;
    }

    const std::uint64_t critter = me->u64(uf::UNIT_FIELD_CRITTER);
    const std::uint64_t auraGeneration = session.spells().auraGeneration();
    const bool refreshMounts = !m_playerSeen || player != m_playerGuid || auraGeneration != m_auraGeneration;

    if (refreshMounts) {
        auto& mounts = m_mountScratch;
        mounts.clear();
        if (const auto* auras = session.spells().aurasOf(player)) {
            for (const auto& [slot, aura] : *auras) {
                const SpellInfo* info = book.find(aura.slot.spellId);
                if (info != nullptr && std::ranges::contains(info->auraName, kAuraMounted)) {
                    mounts.push_back(aura.slot.spellId);
                }
            }
        }
        std::ranges::sort(mounts);
        if (m_playerSeen && player == m_playerGuid) {
            std::vector<std::uint32_t> changed;
            std::ranges::set_symmetric_difference(m_mountAuras, mounts, std::back_inserter(changed));
            for (std::size_t i = 0; i < changed.size(); ++i) {
                m_events.push_back(
                    {.kind = ui::CompanionEvent::Kind::Update, .type = ui::CompanionType::Mount, .learnedName = {}});
            }
        }
        m_mountAuras.swap(mounts);
        m_auraGeneration = auraGeneration;
    }

    if (m_playerSeen && player == m_playerGuid && critter != m_critter) {
        m_events.push_back(
            {.kind = ui::CompanionEvent::Kind::Update, .type = ui::CompanionType::Critter, .learnedName = {}});
    }
    m_critter = critter;
    m_playerGuid = player;
    m_playerSeen = true;
}

} // namespace ow::app
