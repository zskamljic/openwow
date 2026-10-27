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
        if (left != 0) m_cooldowns[c.spellId] = {now, left};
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

void SpellState::spellStart(const net::SpellCast& cast, std::uint32_t now) {
    const bool ours = cast.caster == m_self;
    if (ours && cast.runes) {
        log::debug("runes: {} spent {:#04x} -> {:#04x} (ours had {:#04x})", cast.spellId, cast.runes->before,
                   cast.runes->after, m_runes.readyMask() & 0x3F);
        m_runes.spent(*cast.runes, now, m_runeRegen); // orig: 0x00806700 -> 0x005EE240
    }
    if (cast.castTime != 0)
        m_casts.insert_or_assign(cast.caster,
                                 UnitCast{cast.spellId, cast.targets.unit, now, cast.castTime, cast.castCount});
    m_events.push_back(
        {SpellEvent::Kind::Start, cast.caster, cast.targets.unit, cast.spellId, cast.castTime, {}, 0, ours, now});
}

void SpellState::spellGo(const net::SpellCast& cast, std::uint32_t now) {
    if (cast.caster == m_self && cast.runes) {
        log::debug("runes: {} spent {:#04x} -> {:#04x} (ours had {:#04x})", cast.spellId, cast.runes->before,
                   cast.runes->after, m_runes.readyMask() & 0x3F);
        m_runes.spent(*cast.runes, now, m_runeRegen); // orig: 0x0080E1B0 -> 0x005EE240
    }
    // Only the cast it ends: a unit may start another cast while its last one is still in flight.
    if (const auto it = m_casts.find(cast.caster); it != m_casts.end() && it->second.spellId == cast.spellId)
        m_casts.erase(it);
    m_events.push_back({SpellEvent::Kind::Go, cast.caster, cast.targets.unit, cast.spellId, 0, cast.hits, 0,
                        cast.caster == m_self, now});
}

void SpellState::castFailed(const net::CastFailed& failed, std::uint32_t now) {
    if (const auto it = m_casts.find(m_self); it != m_casts.end() && it->second.spellId == failed.spellId)
        m_casts.erase(it);
    log::debug("spells: our {} refused: {}", failed.spellId, net::castResultName(failed.result));
    m_events.push_back({SpellEvent::Kind::Failed, m_self, 0, failed.spellId, 0, {}, failed.result, true, now});
}

void SpellState::spellFailure(const net::SpellFailure& failure, std::uint32_t now) {
    // Both SMSG_SPELL_FAILURE and _FAILED_OTHER arrive for one interruption; the second finds
    // nothing left to end and is not an event of its own.
    const auto it = m_casts.find(failure.caster);
    if (it == m_casts.end() || it->second.spellId != failure.spellId) return;
    m_casts.erase(it);
    m_events.push_back({SpellEvent::Kind::Interrupted,
                        failure.caster,
                        0,
                        failure.spellId,
                        0,
                        {},
                        failure.reason,
                        failure.caster == m_self,
                        now});
}

void SpellState::spellCooldown(const net::SpellCooldown& cooldown, std::uint32_t now) {
    if (cooldown.guid != m_self) return; // our pet's: no pet bar yet
    for (const auto& s : cooldown.spells) {
        if (cooldown.flags & 0x1)
            m_deferred[s.spellId] = s.cooldown;
        else
            m_cooldowns[s.spellId] = {now, s.cooldown};
    }
}

void SpellState::cooldownEvent(const net::CooldownEvent& event, std::uint32_t now) {
    if (event.guid != m_self) return;
    std::uint32_t duration = 0;
    if (const auto it = m_deferred.find(event.spellId); it != m_deferred.end()) {
        duration = it->second;
        m_deferred.erase(it);
    }
    m_cooldowns[event.spellId] = {now, duration};
}

void SpellState::clearCooldown(const net::CooldownEvent& event) {
    if (event.guid != m_self) return;
    m_cooldowns.erase(event.spellId);
    m_deferred.erase(event.spellId);
}

void SpellState::auraUpdate(const net::AuraUpdate& update, std::uint32_t now) {
    auto& slots = m_auras[update.unit];
    if (update.all) slots.clear();
    for (const auto& a : update.slots) {
        if (a.spellId == 0)
            slots.erase(a.slot);
        else
            slots.insert_or_assign(a.slot, Aura{a, now});
    }
    if (slots.empty()) m_auras.erase(update.unit);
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
    return it == m_auras.end() ? nullptr : &it->second;
}

} // namespace ow::client
