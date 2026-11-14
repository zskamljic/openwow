#pragma once
/// @file actions.hpp
/// The action bar, spellbook and casting events (T-0328; docs/re/action-bar.md "Events"), worked out once a frame
/// from what ui::GameWorld answers, as UnitEventWatch and InventoryWatch do for theirs:
/// ACTIONBAR_SLOT_CHANGED, ACTIONBAR_PAGE_CHANGED, UPDATE_BONUS_ACTIONBAR, ACTIONBAR_UPDATE_COOLDOWN,
/// ACTIONBAR_UPDATE_USABLE, ACTIONBAR_UPDATE_STATE, SPELL_UPDATE_COOLDOWN, SPELL_UPDATE_USABLE, SPELLS_CHANGED,
/// LEARNED_SPELL_IN_TAB, the forms bar's UPDATE_SHAPESHIFT_FORMS, _FORM, _USABLE and _COOLDOWN, and the
/// UNIT_SPELLCAST_* events from the world's cast events.

#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ow::ui {

class ActionWatch {
public:
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    /// The events since the last call: the cast events first (in the client's order), then what changed on the
    /// bars and in the book. The first call compares against empty bars, so the slots the server filled fire
    /// ACTIONBAR_SLOT_CHANGED (with 0 when more than one changed, as SMSG_ACTION_BUTTONS does).
    std::vector<Event> poll(const GameWorld& world);

private:
    static constexpr std::size_t kSlots = 144;
    struct Slot {
        std::uint32_t action = 0;
        bool usable = false, noMana = false, current = false;
        double cooldownStart = 0.0, cooldownDuration = 0.0;
        std::uint32_t count = 0;
    };
    static void castEvents(const GameWorld& world, std::vector<Event>& events);
    void bookEvents(const GameWorld& world, std::vector<Event>& events);
    void formEvents(const GameWorld& world, std::vector<Event>& events);
    void autoRepeatEvents(const GameWorld& world, std::vector<Event>& events);

    std::array<Slot, kSlots> m_slots{};
    std::uint32_t m_cooldownChanges = 0;
    int m_page = 1, m_bonus = 0;
    std::uint32_t m_autoRepeat = 0, m_autoRangedPending = 0; ///< the world's two as last seen
    std::vector<std::uint32_t> m_book;                       ///< the spells as last seen
    bool m_bookSeen = false;            ///< a book was seen: new spells after it are learned (LEARNED_SPELL_IN_TAB)
    std::vector<std::uint32_t> m_forms; ///< the forms bar's spells as last seen
    std::vector<ShapeshiftFormState> m_formStates; ///< and their states
    std::uint8_t m_form = 0;                       ///< the player's form (UNIT_FIELD_BYTES_2 byte 3) as last seen
};

} // namespace ow::ui
