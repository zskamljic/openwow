#include "ow/client/spells.hpp"

#include "ow/core/log.hpp"

#include <algorithm>
#include <utility>

namespace ow::client {

void SpellState::initialSpells(const net::InitialSpells& spells, std::uint32_t now) {
    m_known = spells.spells;
    std::ranges::sort(m_known);
    for (const auto& c : spells.cooldowns) {
        const auto left = std::max(c.cooldown, c.categoryCooldown);
        if (left != 0) {
            m_cooldowns[c.spellId] = {.start = now, .duration = left};
        }
    }
    log::info("spells: we know {} spells, {} cooldowns running", m_known.size(), spells.cooldowns.size());
}

void SpellState::setAction(std::size_t slot, std::uint32_t action) {
    if (slot < m_actions.size()) {
        m_actions.at(slot) = action;
    }
}

void SpellState::actionButtons(const net::ActionButtons& buttons) {
    if (buttons.state == 2) {
        m_actions.fill(0);
        return;
    }
    m_actions = buttons.slots;
    for (std::size_t i = 0; i < net::kSlotsPerBar; ++i) // the main bar
        if (m_actions[i] != 0)
            log::debug("spells: action slot {}: {:#x} {}", i + 1, net::actionType(m_actions[i]),
                       net::actionId(m_actions[i]));
}

bool SpellState::knows(std::uint32_t spellId) const { return std::ranges::binary_search(m_known, spellId); }

void SpellState::learnSpell(const net::SpellChange& change) {
    const auto it = std::ranges::lower_bound(m_known, change.spell);
    if (it == m_known.end() || *it != change.spell) {
        m_known.insert(it, change.spell);
    }
    log::debug("spells: learned {}", change.spell);
}

void SpellState::supersedeSpell(const net::SpellChange& change) {
    removeSpell({.spell = change.replaced, .replaced = 0});
    learnSpell({.spell = change.spell, .replaced = 0});
}

void SpellState::removeSpell(const net::SpellChange& change) {
    if (const auto it = std::ranges::lower_bound(m_known, change.spell); it != m_known.end() && *it == change.spell) {
        m_known.erase(it);
    }
    log::debug("spells: removed {}", change.spell);
}

void SpellState::spendRunes(const net::SpellCast& cast, std::uint32_t now) {
    if (cast.caster != m_self || !cast.runes) {
        return;
    }
    log::debug("runes: {} spent {:#04x} -> {:#04x} (ours had {:#04x})", cast.spellId, cast.runes->before,
               cast.runes->after, m_runes.readyMask() & 0x3F);
    m_runes.spent(*cast.runes, now, m_runeRegen);
}

void SpellState::spellStart(const net::SpellCast& cast, std::uint32_t now) {
    const bool ours = cast.caster == m_self;
    spendRunes(cast, now); // orig: 0x00806700 -> 0x005EE240
    if (cast.castTime != 0)
        m_casts.insert_or_assign(cast.caster, UnitCast{
                                                  .spellId = cast.spellId,
                                                  .target = cast.targets.unit,
                                                  .start = now,
                                                  .duration = cast.castTime,
                                                  .castCount = cast.castCount,
                                              });
    m_events.push_back({
        .kind = SpellEvent::Kind::Start,
        .caster = cast.caster,
        .target = cast.targets.unit,
        .spellId = cast.spellId,
        .castTime = cast.castTime,
        .hits = {},
        .result = 0,
        .ours = ours,
        .at = now,
        .castCount = cast.castCount,
        .endedCast = false,
    });
}

void SpellState::spellGo(const net::SpellCast& cast, std::uint32_t now) {
    spendRunes(cast, now); // orig: 0x0080E1B0 -> 0x005EE240
    // Only the cast it ends: a unit may start another cast while its last one is still in flight.
    bool ended = false;
    if (const auto it = m_casts.find(cast.caster); it != m_casts.end() && it->second.spellId == cast.spellId) {
        m_casts.erase(it);
        ended = true;
    }
    m_events.push_back({
        .kind = SpellEvent::Kind::Go,
        .caster = cast.caster,
        .target = cast.targets.unit,
        .spellId = cast.spellId,
        .casterItem = cast.casterItem,
        .castTime = 0,
        .hits = cast.hits,
        .result = 0,
        .ours = cast.caster == m_self,
        .at = now,
        .castCount = cast.castCount,
        .endedCast = ended,
    });
}

void SpellState::castFailed(const net::CastFailed& failed, std::uint32_t now) {
    bool ended = false;
    if (const auto it = m_casts.find(m_self); it != m_casts.end() && it->second.spellId == failed.spellId) {
        m_casts.erase(it);
        ended = true;
    }
    log::debug("spells: our {} refused: {}", failed.spellId, net::castResultName(failed.result));
    m_events.push_back({
        .kind = SpellEvent::Kind::Failed,
        .caster = m_self,
        .target = 0,
        .spellId = failed.spellId,
        .castTime = 0,
        .hits = {},
        .result = failed.result,
        .ours = true,
        .at = now,
        .castCount = failed.castCount,
        .endedCast = ended,
    });
}

void SpellState::spellFailure(const net::SpellFailure& failure, std::uint32_t now) {
    // Both SMSG_SPELL_FAILURE and _FAILED_OTHER arrive for one interruption; the second finds
    // nothing left to end and is not an event of its own.
    const auto it = m_casts.find(failure.caster);
    if (it == m_casts.end() || it->second.spellId != failure.spellId) return;
    m_casts.erase(it);
    m_events.push_back({
        .kind = SpellEvent::Kind::Interrupted,
        .caster = failure.caster,
        .target = 0,
        .spellId = failure.spellId,
        .castTime = 0,
        .hits = {},
        .result = failure.reason,
        .ours = failure.caster == m_self,
        .at = now,
        .castCount = failure.castCount,
        .endedCast = true,
    });
}

void SpellState::spellCooldown(const net::SpellCooldown& cooldown, std::uint32_t now) {
    if (cooldown.guid != m_self) return; // our pet's: no pet bar yet
    ++m_cooldownChanges;
    for (const auto& s : cooldown.spells) {
        if ((cooldown.flags & 0x1) != 0) {
            m_deferred[s.spellId] = s.cooldown;
        } else {
            m_cooldowns[s.spellId] = {.start = now, .duration = s.cooldown};
        }
    }
}

// orig: Spell_C_HandleCooldownEvent @ 0x00804010 -> 0x00802970: every entry of the spell waiting for its event
// starts now; the others are left alone. SMSG_CLEAR_COOLDOWN removes every entry of the spell.
void SpellState::cooldownEvent(const net::CooldownEvent& event, std::uint32_t now) {
    if (event.guid != m_self) {
        return;
    }
    ++m_cooldownChanges;
    if (const auto it = m_deferred.find(event.spellId); it != m_deferred.end()) {
        m_cooldowns[event.spellId] = {.start = now, .duration = it->second};
        m_deferred.erase(it);
    }
    if (const auto it = m_started.find(event.spellId); it != m_started.end() && it->second.onEvent) {
        it->second.start = now;
        it->second.onEvent = false;
    } else {
        m_eventsSeen[event.spellId] = now;
    }
}

// The client makes the entry while it handles the GO, so an event that follows the GO in the same batch finds it
// (a potion drunk out of combat: the server sends the event right behind the GO). Ours is made a frame later, by
// the bar: an event seen since the GO (`cooldown.start`) has already happened, and the entry starts with it.
void SpellState::startCooldown(std::uint32_t spellId, const StartedCooldown& cooldown) {
    StartedCooldown& kept = m_started[spellId] = cooldown;
    ++m_cooldownChanges;
    if (const auto seen = m_eventsSeen.find(spellId); seen != m_eventsSeen.end()) {
        if (kept.onEvent && seen->second >= kept.start) {
            kept.start = seen->second;
            kept.onEvent = false;
        }
        m_eventsSeen.erase(seen);
    }
}

void SpellState::clearCooldown(const net::CooldownEvent& event) {
    if (event.guid != m_self) return;
    ++m_cooldownChanges;
    m_cooldowns.erase(event.spellId);
    m_deferred.erase(event.spellId);
    m_started.erase(event.spellId);
}

void SpellState::auraUpdate(const net::AuraUpdate& update, std::uint32_t now) {
    auto& unit = m_auras[update.unit];
    if (update.all) {
        unit.slots.clear();
    }
    for (const auto& a : update.slots) {
        if (a.spellId == 0) {
            unit.slots.erase(a.slot);
        } else {
            unit.slots.insert_or_assign(a.slot, Aura{.slot = a, .at = now});
        }
    }
    unit.order.sorted = false;
    m_auraUpdates.push_back(update.unit);
}

void SpellState::forget(std::uint64_t guid) {
    m_casts.erase(guid);
    m_auras.erase(guid);
}

std::uint8_t SpellState::nextCastCount() {
    if (++m_castCount == 0) m_castCount = 1;
    return m_castCount;
}

const UnitCast* SpellState::castOf(std::uint64_t caster) const {
    const auto it = m_casts.find(caster);
    return it == m_casts.end() ? nullptr : &it->second;
}

const Cooldown* SpellState::cooldownOf(std::uint32_t spellId) const {
    const auto it = m_cooldowns.find(spellId);
    return it == m_cooldowns.end() ? nullptr : &it->second;
}

const std::flat_map<std::uint8_t, Aura>* SpellState::aurasOf(std::uint64_t unit) const {
    const auto it = m_auras.find(unit);
    return it == m_auras.end() || it->second.slots.empty() ? nullptr : &it->second.slots;
}

AuraOrder* SpellState::auraOrder(std::uint64_t unit) const {
    const auto it = m_auras.find(unit);
    return it == m_auras.end() ? nullptr : &it->second.order;
}

} // namespace ow::client
