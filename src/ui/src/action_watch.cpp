/// @file action_watch.cpp
/// ui::ActionWatch (actions.hpp): the action bar, spellbook and casting events. docs/re/action-bar.md "Events".

#include "ow/ui/actions.hpp"

#include "ow/net/update_fields.hpp"

#include <algorithm>
#include <span>
#include <string>

namespace ow::ui {

namespace {

/// The UNIT_SPELLCAST_* events a cast ends with (orig: 0x007FECC0): SUCCEEDED for a spell that went off (the
/// result 0xBB the GO handler passes), FAILED_QUIET for 0x18, 0x1B and 0x69, INTERRUPTED for 0x28 and 0x29
/// (SPELL_FAILED_INTERRUPTED, _INTERRUPTED_COMBAT), FAILED for the rest.
const char* endEvent(const CastEvent& e) {
    if (e.kind == CastEvent::Kind::Go) {
        return "UNIT_SPELLCAST_SUCCEEDED";
    }
    switch (e.result) {
    case 0x18:
    case 0x1B:
    case 0x69: return "UNIT_SPELLCAST_FAILED_QUIET";
    case 0x28:
    case 0x29: return "UNIT_SPELLCAST_INTERRUPTED";
    default: return "UNIT_SPELLCAST_FAILED";
    }
}

} // namespace

std::vector<ActionWatch::Event> ActionWatch::poll(const GameWorld& world) {
    std::vector<Event> events;
    castEvents(world, events);

    if (const int page = world.actionPage(); page != m_page) {
        m_page = page;
        events.push_back({.name = "ACTIONBAR_PAGE_CHANGED", .args = {}});
    }
    autoRepeatEvents(world, events);
    if (const int bonus = world.bonusBarOffset(); bonus != m_bonus) {
        m_bonus = bonus; // orig: 0x005A83C0 fires it when the offset changes
        events.push_back({.name = "UPDATE_BONUS_ACTIONBAR", .args = {}});
    }

    std::size_t changed = 0;
    std::size_t lastChanged = 0;
    bool cooldown = false;
    bool usable = false;
    bool state = false;
    for (std::size_t i = 0; i < kSlots; ++i) {
        Slot now{.action = world.action(i)};
        if (now.action != 0) {
            const ActionState s = world.actionState(i);
            now.usable = s.usable;
            now.noMana = s.noMana;
            now.current = s.current;
            now.cooldownStart = s.cooldownStart;
            now.cooldownDuration = s.cooldownDuration;
            now.count = s.count;
        }
        Slot& was = m_slots[i];
        if (now.action != was.action) {
            ++changed;
            lastChanged = i;
        } else {
            cooldown |= now.cooldownStart != was.cooldownStart || now.cooldownDuration != was.cooldownDuration;
            usable |= now.usable != was.usable || now.noMana != was.noMana || now.count != was.count;
            state |= now.current != was.current;
        }
        was = now;
    }
    if (changed != 0) {
        const double arg = changed == 1 ? static_cast<double>(lastChanged + 1) : 0.0;
        events.push_back({.name = "ACTIONBAR_SLOT_CHANGED", .args = {arg}});
    }
    // orig: the spell handlers call 0x0053BAC0 (ACTIONBAR_UPDATE_COOLDOWN, SPELL_UPDATE_COOLDOWN) and then 0x005D6F10
    // (BAG_UPDATE_COOLDOWN) wherever they change one of the player's cooldowns (Spell_C_HandleSpellGo,
    // _HandleSpellCooldown, _HandleCooldownEvent, ...).
    if (const std::uint32_t changes = world.cooldownChanges(); changes != m_cooldownChanges) {
        m_cooldownChanges = changes;
        cooldown = true;
    }
    formEvents(world, events);
    if (cooldown) {
        events.push_back({.name = "ACTIONBAR_UPDATE_COOLDOWN", .args = {}});
        // orig: 0x0053BAC0 fires it between the two while the forms bar has any.
        if (!m_forms.empty()) {
            events.push_back({.name = "UPDATE_SHAPESHIFT_COOLDOWN", .args = {}});
        }
        events.push_back({.name = "SPELL_UPDATE_COOLDOWN", .args = {}});
        events.push_back({.name = "BAG_UPDATE_COOLDOWN", .args = {}});
    }
    if (usable) {
        events.push_back({.name = "ACTIONBAR_UPDATE_USABLE", .args = {}});
        events.push_back({.name = "SPELL_UPDATE_USABLE", .args = {}});
    }
    if (state) {
        events.push_back({.name = "ACTIONBAR_UPDATE_STATE", .args = {}});
    }
    bookEvents(world, events);
    return events;
}

// UNIT_SPELLCAST_START (unit, name, rank, castID) for a cast with a cast time; at its end SUCCEEDED/FAILED/... and
// then STOP when it ended the unit's cast in progress (orig: 0x007FECC0 fires the end event, then 0x145). Each for
// every token the caster has (unitTokens: player, pet, target, focus). The channel handlers (0x00801C90,
// 0x00801DB0) fire CHANNEL_START, CHANNEL_UPDATE and CHANNEL_STOP with castID 0; the delay handler (0x00801B80)
// fires DELAYED with the cast's.
void ActionWatch::castEvents(const GameWorld& world, std::vector<Event>& events) {
    for (const CastEvent& e : world.castEvents()) {
        const auto tokens = unitTokens(world, e.caster);
        if (tokens.empty()) {
            continue;
        }
        const auto spell = world.spell(e.spellId);
        const std::string name = spell ? spell->name : std::string();
        const std::string rank = spell ? spell->rank : std::string();
        const auto fire = [&](const char* event) {
            for (const auto& unit : tokens) {
                events.push_back({.name = event, .args = {unit, name, rank, static_cast<double>(e.castId)}});
            }
        };
        if (e.kind == CastEvent::Kind::Start) {
            if (e.castTime != 0) {
                fire("UNIT_SPELLCAST_START");
            }
            continue;
        }
        switch (e.kind) {
        case CastEvent::Kind::ChannelStart: fire("UNIT_SPELLCAST_CHANNEL_START"); continue;
        case CastEvent::Kind::ChannelUpdate: fire("UNIT_SPELLCAST_CHANNEL_UPDATE"); continue;
        case CastEvent::Kind::ChannelStop: fire("UNIT_SPELLCAST_CHANNEL_STOP"); continue;
        case CastEvent::Kind::Delayed: fire("UNIT_SPELLCAST_DELAYED"); continue;
        default: break;
        }
        fire(endEvent(e));
        if (e.endedCast) {
            fire("UNIT_SPELLCAST_STOP");
        }
    }
}

// SPELLS_CHANGED when the book changed; LEARNED_SPELL_IN_TAB (tab + 1) for each spell new to it once there was one
// (orig: 0x00542030 fires 0x1C0 per learned spell and 0xF2 after every rebuild).
void ActionWatch::bookEvents(const GameWorld& world, std::vector<Event>& events) {
    const SpellBook* book = world.spellBook();
    if (book == nullptr || book->spells == m_book) {
        return;
    }
    if (m_bookSeen) {
        std::size_t first = 0;
        for (std::size_t tab = 0; tab < book->tabs.size(); ++tab) {
            const std::size_t end = first + book->tabs[tab].count;
            for (std::size_t i = first; i < end && i < book->spells.size(); ++i) {
                if (std::ranges::find(m_book, book->spells[i]) == m_book.end()) {
                    events.push_back({.name = "LEARNED_SPELL_IN_TAB", .args = {static_cast<double>(tab + 1)}});
                }
            }
            first = end;
        }
    }
    m_book = book->spells;
    m_bookSeen = !m_book.empty();
    events.push_back({.name = "SPELLS_CHANGED", .args = {}});
}

// The forms bar (docs/re/action-bar.md "The forms bar"):
// - UPDATE_SHAPESHIFT_FORMS when its list changed (orig: 0x00542030 and 0x0053FAD0 fire 0x178 per spell added,
//   replaced or removed; here once for all of a frame's).
// - UPDATE_SHAPESHIFT_USABLE when a form's castable (usable and not short of power) changed (0x0053CF10 and
//   0x0053D1B0 fire 0x17A; a form just added sets its flags without it).
// - UPDATE_SHAPESHIFT_FORM when the player's form byte changed (0x006DA130, 0x179; once on entering the world in a
//   form, 0x006E7F50), or the aura of a form without MOD_SHAPESHIFT came or went on the player (0x00722090 and
//   0x00727760 on the aura update: Stealth's form byte says it, a paladin aura's does not).
void ActionWatch::autoRepeatEvents(const GameWorld& world, std::vector<Event>& events) {
    // orig: 0x00800A00 / 0x00807560 (the spell being shot) and 0x007FE140 (the auto-ranged switch's) fire
    // START_AUTOREPEAT_SPELL (0x1AD) or STOP_AUTOREPEAT_SPELL (0x1AE) when one changes while the other is 0 (from one
    // spell to another: the start alone). Polled: the shot's change is looked at first.
    const std::uint32_t shooting = world.autoRepeatSpell();
    const std::uint32_t pending = world.autoRangedPending();
    if (shooting != m_autoRepeat) {
        m_autoRepeat = shooting;
        if (m_autoRangedPending == 0) {
            events.push_back({.name = shooting != 0 ? "START_AUTOREPEAT_SPELL" : "STOP_AUTOREPEAT_SPELL", .args = {}});
        }
    }
    if (pending != m_autoRangedPending) {
        m_autoRangedPending = pending;
        if (m_autoRepeat == 0) {
            events.push_back({.name = pending != 0 ? "START_AUTOREPEAT_SPELL" : "STOP_AUTOREPEAT_SPELL", .args = {}});
        }
    }
}

void ActionWatch::formEvents(const GameWorld& world, std::vector<Event>& events) {
    const SpellBook* book = world.spellBook();
    const std::span<const std::uint32_t> forms =
        book != nullptr ? std::span(book->forms) : std::span<const std::uint32_t>{};
    bool form = false;
    if (const auto* me = world.objects().find(world.player())) {
        if (const std::uint8_t now = me->byte(net::uf::UNIT_FIELD_BYTES_2, 3); now != m_form) {
            m_form = now;
            form = true;
        }
    }
    const bool listChanged = !std::ranges::equal(forms, m_forms);
    if (listChanged) {
        m_forms.assign(forms.begin(), forms.end());
        events.push_back({.name = "UPDATE_SHAPESHIFT_FORMS", .args = {}});
    }
    m_formStates.resize(m_forms.size());
    bool usable = false;
    for (std::size_t i = 0; i < m_forms.size(); ++i) {
        const ShapeshiftFormState now = world.shapeshiftFormState(i);
        ShapeshiftFormState& was = m_formStates[i];
        if (!listChanged) {
            usable |= (now.usable && !now.noPower) != (was.usable && !was.noPower);
            form |= !now.shapeshift && now.active != was.active;
        }
        was = now;
    }
    if (usable) {
        events.push_back({.name = "UPDATE_SHAPESHIFT_USABLE", .args = {}});
    }
    if (form) {
        events.push_back({.name = "UPDATE_SHAPESHIFT_FORM", .args = {}});
    }
}

} // namespace ow::ui
