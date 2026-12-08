#include "ow/client/spells.hpp"

#include "ow/core/log.hpp"

#include <algorithm>
#include <utility>

namespace ow::client {

void SpellState::initialSpells(const net::InitialSpells& spells, std::uint32_t now) {
    ++m_initialSpellsCount;
    const auto previous = m_known;
    m_known = spells.spells;
    std::ranges::sort(m_known);
    if (m_known != previous) {
        ++m_knownGeneration;
    }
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
    for (std::size_t i = 0; i < net::kSlotsPerBar; ++i) { // the main bar
        if (m_actions[i] != 0) {
            log::debug("spells: action slot {}: {:#x} {}", i + 1, net::actionType(m_actions[i]),
                       net::actionId(m_actions[i]));
        }
    }
}

bool SpellState::knows(std::uint32_t spellId) const { return std::ranges::binary_search(m_known, spellId); }

void SpellState::learnSpell(const net::SpellChange& change) {
    const auto it = std::ranges::lower_bound(m_known, change.spell);
    if (it == m_known.end() || *it != change.spell) {
        m_known.insert(it, change.spell);
        ++m_knownGeneration;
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
        ++m_knownGeneration;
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
    // orig: FUN_006FBE50 0x006FBE50 from Spell_C_HandleSpellStart 0x008069BD (for the active mover's own cast): a
    // SPELL_START for the spell a trajectory cast was sent for fills the window's start time, opening it.
    if (const auto window = m_trajectoryWindows.find(cast.caster);
        window != m_trajectoryWindows.end() && window->second.spellId == cast.spellId) {
        window->second.startedAt = now;
    }
    if (cast.castTime != 0) {
        m_casts.insert_or_assign(cast.caster, UnitCast{
                                                  .spellId = cast.spellId,
                                                  .target = cast.targets.unit,
                                                  .start = now,
                                                  .duration = cast.castTime,
                                                  .castCount = cast.castCount,
                                              });
    }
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
        .castFlags = cast.castFlags,
        .destination = std::nullopt,
        .missileElevation = 0.0f,
        .missileDelay = 0,
    });
}

void SpellState::spellGo(const net::SpellCast& cast, std::uint32_t now, bool pet) {
    spendRunes(cast, now);                      // orig: 0x0080E1B0 -> 0x005EE240
    trajectoryEnded(cast.caster, cast.spellId); // orig: 0x007FECC0 -> 0x006FBE80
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
        .pet = pet,
        .at = now,
        .castCount = cast.castCount,
        .endedCast = ended,
        .castFlags = cast.castFlags,
        .destination = (cast.targets.mask & net::target_flag::DestLocation) != 0
                           ? std::optional(std::array{cast.targets.dest.x, cast.targets.dest.y, cast.targets.dest.z})
                           : std::nullopt,
        .missileElevation = cast.missileElevation,
        .missileDelay = cast.missileDelay,
    });
}

void SpellState::castFailed(const net::CastFailed& failed, std::uint32_t now) {
    bool ended = false;
    trajectoryEnded(m_self, failed.spellId); // orig: 0x007FECC0 -> 0x006FBE80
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
        .castFlags = 0,
        .destination = std::nullopt,
        .missileElevation = 0.0f,
        .missileDelay = 0,
    });
}

void SpellState::spellFailure(const net::SpellFailure& failure, std::uint32_t now) {
    // orig: 0x007FECC0 -> 0x006FBE80, called for the interruption however the cast end is seen.
    trajectoryEnded(failure.caster, failure.spellId);
    // Both SMSG_SPELL_FAILURE and _FAILED_OTHER arrive for one interruption; the second finds
    // nothing left to end and is not an event of its own.
    const auto it = m_casts.find(failure.caster);
    if (it == m_casts.end() || it->second.spellId != failure.spellId) {
        return;
    }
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
        .castFlags = 0,
        .destination = std::nullopt,
        .missileElevation = 0.0f,
        .missileDelay = 0,
    });
}

// The condition all three handlers put before they touch the unit: the spell's record exists, and AttributesEx4
// 0x08000000 shows it always; otherwise not a ranged attack (Attributes 0x2), and either our own cast or none of
// Attributes 0x180, AttributesEx4 0x1 and - in the two channel handlers only - AttributesEx3 0x2000.
bool SpellState::castShown(std::uint32_t spellId, std::uint64_t caster, bool channel) const {
    if (!m_showLookup) {
        return spellId != 0;
    }
    const auto flags = m_showLookup(spellId);
    if (!flags) {
        return false;
    }
    if ((flags->attributesEx4 & 0x08000000u) != 0) {
        return true;
    }
    if ((flags->attributes & 0x2u) != 0) {
        return false;
    }
    if (caster == m_self) {
        return true;
    }
    const bool hiddenChannel = channel && (flags->attributesEx3 & 0x2000u) != 0;
    return (flags->attributes & 0x180u) == 0 && (flags->attributesEx4 & 0x1u) == 0 && !hiddenChannel;
}

void SpellState::castChanged(SpellEvent::Kind kind, std::uint64_t caster, std::uint32_t spellId, std::uint32_t time,
                             std::uint8_t castCount, std::uint32_t now) {
    m_events.push_back({
        .kind = kind,
        .caster = caster,
        .target = 0,
        .spellId = spellId,
        .castTime = time,
        .hits = {},
        .result = 0,
        .ours = caster == m_self,
        .at = now,
        .castCount = castCount,
        .endedCast = false,
        .castFlags = 0,
        .destination = std::nullopt,
        .missileElevation = 0.0f,
        .missileDelay = 0,
    });
}

// orig: 0x00801C90 -> 0x0072AD20. A duration under 1 does nothing. The channel runs from now; the unit's cast in
// progress is dropped without an event (+0xA6C/+0xA78/+0xA7C zeroed), then UNIT_SPELLCAST_CHANNEL_START. Not done:
// 0x007262E0 (whether the player can interrupt it, for the target and focus) and the target's nameplate bar
// (0x00720E50).
void SpellState::channelStart(const net::ChannelStart& start, std::uint32_t now) {
    if (start.duration < 1 || !castShown(start.spellId, start.caster, true)) {
        return;
    }
    m_channels.insert_or_assign(
        start.caster,
        UnitChannel{.spellId = start.spellId, .start = now, .end = now + static_cast<std::uint32_t>(start.duration)});
    m_casts.erase(start.caster);
    castChanged(SpellEvent::Kind::ChannelStart, start.caster, start.spellId, static_cast<std::uint32_t>(start.duration),
                0, now);
}

// orig: 0x00801DB0 -> 0x00726280. For the spell the unit channels (none: nothing happens). The end becomes now +
// the time left and the start moves to keep the length; the unit's cast is dropped as above. With 0 left the
// channel is cleared (0x00726220) and the event is UNIT_SPELLCAST_CHANNEL_STOP, else _CHANNEL_UPDATE. Not done:
// 0x00721190, which then ends the spell's effects on the unit's model.
void SpellState::channelUpdate(const net::CastTimeChange& update, std::uint32_t now) {
    const auto it = m_channels.find(update.caster);
    if (it == m_channels.end() || !castShown(it->second.spellId, update.caster, true)) {
        return;
    }
    const std::uint32_t spellId = it->second.spellId;
    m_casts.erase(update.caster);
    if (update.time == 0) {
        m_channels.erase(it);
        castChanged(SpellEvent::Kind::ChannelStop, update.caster, spellId, 0, 0, now);
        return;
    }
    const std::uint32_t length = it->second.end - it->second.start;
    it->second.end = now + update.time;
    it->second.start = it->second.end - length;
    castChanged(SpellEvent::Kind::ChannelUpdate, update.caster, spellId, update.time, 0, now);
}

// orig: 0x00801B80 -> 0x00726240. For the unit's cast in progress (none: nothing happens): its start and end move
// back by the delay, the unit's channel is cleared, then UNIT_SPELLCAST_DELAYED with the cast's castID.
void SpellState::spellDelayed(const net::CastTimeChange& delay, std::uint32_t now) {
    const auto it = m_casts.find(delay.caster);
    if (it == m_casts.end() || !castShown(it->second.spellId, delay.caster, false)) {
        return;
    }
    it->second.start += delay.time;
    m_channels.erase(delay.caster);
    castChanged(SpellEvent::Kind::Delayed, delay.caster, it->second.spellId, delay.time, it->second.castCount, now);
}

// The server sends cooldowns for either our guid or our pet's (0x00806DD0); the client puts them on list 0 or 1.
void SpellState::spellCooldown(const net::SpellCooldown& cooldown, std::uint32_t now) {
    const bool pet = cooldown.guid == m_pet && m_pet != 0;
    if (cooldown.guid != m_self && !pet) {
        return;
    }
    auto& cooldowns = pet ? m_petCooldowns : m_cooldowns;
    auto& deferred = pet ? m_petDeferred : m_deferred;
    ++m_cooldownChanges;
    for (const auto& s : cooldown.spells) {
        if ((cooldown.flags & 0x1) != 0) {
            deferred[s.spellId] = s.cooldown;
        } else {
            cooldowns[s.spellId] = {.start = now, .duration = s.cooldown};
        }
    }
}

// orig: Spell_C_HandleCooldownEvent @ 0x00804010 -> 0x00802970: every entry of the spell waiting for its event
// starts now; the others are left alone. SMSG_CLEAR_COOLDOWN removes every entry of the spell.
void SpellState::cooldownEvent(const net::CooldownEvent& event, std::uint32_t now) {
    const bool pet = event.guid == m_pet && m_pet != 0;
    if (event.guid != m_self && !pet) {
        return;
    }
    auto& cooldowns = pet ? m_petCooldowns : m_cooldowns;
    auto& deferred = pet ? m_petDeferred : m_deferred;
    auto& started = pet ? m_petStarted : m_started;
    auto& seen = pet ? m_petEventsSeen : m_eventsSeen;
    ++m_cooldownChanges;
    if (const auto it = deferred.find(event.spellId); it != deferred.end()) {
        cooldowns[event.spellId] = {.start = now, .duration = it->second};
        deferred.erase(it);
    }
    if (const auto it = started.find(event.spellId); it != started.end() && it->second.onEvent) {
        it->second.start = now;
        it->second.onEvent = false;
    } else {
        seen[event.spellId] = now;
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

void SpellState::startPetCooldown(std::uint32_t spellId, const StartedCooldown& cooldown) {
    StartedCooldown& kept = m_petStarted[spellId] = cooldown;
    ++m_cooldownChanges;
    if (const auto seen = m_petEventsSeen.find(spellId); seen != m_petEventsSeen.end()) {
        if (kept.onEvent && seen->second >= kept.start) {
            kept.start = seen->second;
            kept.onEvent = false;
        }
        m_petEventsSeen.erase(seen);
    }
}

bool SpellState::clearEventCooldown(std::uint32_t spellId, std::uint32_t item, std::uint32_t category) {
    bool cleared = false;
    for (auto it = m_started.begin(); it != m_started.end();) {
        const auto& c = it->second;
        const bool matchSpell = it->first == spellId && c.item == item && c.recovery != 0;
        const bool matchCategory = category != 0 && c.category == category && c.categoryRecovery != 0;
        if (c.onEvent && (matchSpell || matchCategory)) {
            it = m_started.erase(it);
            cleared = true;
        } else {
            ++it;
        }
    }
    if (m_deferred.erase(spellId) != 0) {
        cleared = true;
    }
    if (cleared) {
        ++m_cooldownChanges;
    }
    return cleared;
}

void SpellState::clearCooldown(const net::CooldownEvent& event) {
    const bool pet = event.guid == m_pet && m_pet != 0;
    if (event.guid != m_self && !pet) {
        return;
    }
    auto& cooldowns = pet ? m_petCooldowns : m_cooldowns;
    auto& deferred = pet ? m_petDeferred : m_deferred;
    auto& started = pet ? m_petStarted : m_started;
    ++m_cooldownChanges;
    cooldowns.erase(event.spellId);
    deferred.erase(event.spellId);
    started.erase(event.spellId);
}

// orig: the SMSG_PET_SPELLS handler (0x005D6B90) resets the pet's cooldown list (0x00804420 -> 0x00802A50 clears
// the list at 0x00D3F5C4) at every bar update before adding what the server sent.
void SpellState::petSpells(std::uint64_t pet, const std::vector<net::PetSpellCooldown>& cooldowns, std::uint32_t now) {
    m_petCooldowns.clear();
    m_petDeferred.clear();
    m_petStarted.clear();
    m_petEventsSeen.clear();
    m_pet = pet;
    if (pet == 0) {
        return;
    }
    ++m_cooldownChanges;
    for (const auto& c : cooldowns) {
        const auto left = std::max(c.cooldownMs, c.categoryCooldownMs);
        if (c.onHold) {
            m_petDeferred[c.spellId] = left;
        } else if (left != 0) {
            m_petCooldowns[c.spellId] = {.start = now, .duration = left};
        }
    }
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
    ++m_auraGeneration;
}

void SpellState::forget(std::uint64_t guid) {
    m_casts.erase(guid);
    m_channels.erase(guid);
    m_trajectoryWindows.erase(guid);
    if (m_auras.erase(guid) != 0) {
        ++m_auraGeneration;
    }
    // The app's AuraFades reads the updates this frame after the object presenter has forgotten a removed
    // object: a queued update for a gone guid would put its per-unit fade state back.
    std::erase(m_auraUpdates, guid);
}

std::uint8_t SpellState::nextCastCount() {
    if (++m_castCount == 0) {
        m_castCount = 1;
    }
    return m_castCount;
}

const UnitChannel* SpellState::channelOf(std::uint64_t caster) const {
    const auto it = m_channels.find(caster);
    return it == m_channels.end() ? nullptr : &it->second;
}

// orig: FUN_006FBE30 0x006FBE30 (Spell_C_SendCastSpell 0x0080AC90 at 0x0080B479, after the packet is written): the
// spell and the send time; the start time waits for SPELL_START.
void SpellState::trajectorySent(std::uint64_t caster, std::uint32_t spellId, std::uint32_t now) {
    m_trajectoryWindows.insert_or_assign(caster, TrajectoryWindow{.spellId = spellId, .sentAt = now});
}

const TrajectoryWindow* SpellState::trajectoryWindowOf(std::uint64_t caster) const {
    const auto it = m_trajectoryWindows.find(caster);
    return it == m_trajectoryWindows.end() ? nullptr : &it->second;
}

// orig: FUN_006FBE80 0x006FBE80: only the spell that was sent clears it; the fields then read as never sent.
void SpellState::trajectoryEnded(std::uint64_t caster, std::uint32_t spellId) {
    const auto it = m_trajectoryWindows.find(caster);
    if (it != m_trajectoryWindows.end() && it->second.spellId == spellId) {
        m_trajectoryWindows.erase(it);
    }
}

const UnitCast* SpellState::castOf(std::uint64_t caster) const {
    const auto it = m_casts.find(caster);
    return it == m_casts.end() ? nullptr : &it->second;
}

const Cooldown* SpellState::cooldownOf(std::uint32_t spellId) const {
    const auto it = m_cooldowns.find(spellId);
    return it == m_cooldowns.end() ? nullptr : &it->second;
}

const Cooldown* SpellState::petCooldownOf(std::uint32_t spellId) const {
    const auto it = m_petCooldowns.find(spellId);
    return it == m_petCooldowns.end() ? nullptr : &it->second;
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
