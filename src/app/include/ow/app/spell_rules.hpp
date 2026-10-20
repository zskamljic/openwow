#pragma once

// The client's own checks before it sends CMSG_CAST_SPELL (T-0151): whether a spell can be cast now
// (Spell_C_CanCast and Spell_C_HasPower, which are Lua's IsUsableSpell), what it costs, whether the
// target is a kind the spell takes, and whether it is in range (Spell_C_CheckTargetAndRange, Lua's
// IsSpellInRange). The client refuses these itself, with the same SpellCastResult texts the server
// would send, and sends nothing. Pure functions of a SpellInfo and the units' update fields, so they
// are tested without a session (tests/spell_rules_test.cpp). docs/re/spell-rules.md has the RE and
// what is left out.

#include "ow/app/spellbook.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace ow::object {
class Object;
}

namespace ow::app {

// A unit as the rules see it: the update fields they read.
struct UnitState {
    bool dead = false;   // no health, or a spirit
    bool player = false; // TYPEMASK_PLAYER
    std::int32_t health = 0;
    std::array<std::int32_t, 7> power{}; // UNIT_FIELD_POWER1..7, by power type
    std::int32_t baseMana = 0, baseHealth = 0;
    std::uint32_t level = 0;
    std::uint32_t flags = 0;        // UNIT_FIELD_FLAGS
    std::uint32_t dynamicFlags = 0; // UNIT_DYNAMIC_FLAGS
    std::uint32_t auraState = 0;    // UNIT_FIELD_AURASTATE: bit n-1 is aura state n
    std::uint8_t form = 0;          // UNIT_FIELD_BYTES_2 byte 3: the shapeshift form, 0 for none
    bool stealthed = false;         // UNIT_FIELD_BYTES_1 byte 2, UNIT_STAND_FLAGS_CREEP
    std::uint8_t standState = 0;    // UNIT_FIELD_BYTES_1 byte 0: 0 standing
    bool mounted = false;           // UNIT_FIELD_MOUNTDISPLAYID set
    float combatReach = 0.0f;
    std::array<std::int32_t, 7> costModifier{}; // UNIT_FIELD_POWER_COST_MODIFIER, by school
    std::array<float, 7> costMultiplier{};      // UNIT_FIELD_POWER_COST_MULTIPLIER, by school
    glm::vec3 position{};
    bool moving = false;
    std::span<const std::uint32_t> auras; // the spell ids of its auras, for the aura-spell rules
};

// The update fields of `o`; position, moving, dead and auras are the caller's (it knows them better).
UnitState unitState(const object::Object& o);

// A spell's target and how it relates to the caster.
struct CastTarget {
    UnitState unit;
    bool self = false;
    bool canAttack = false, friendly = false;
    bool groupMember = false; // in our party or raid (we are in our own)
};

// The kinds of target a spell takes, as target_flag bits: Spell.dbc's Targets plus what each
// effect's implicit target adds (orig: the loop at the top of 0x00809610).
std::uint32_t spellTargetMask(const SpellInfo& spell);

// What casting `spell` costs `caster` in its power type. orig: 0x008012F0.
std::int32_t powerCost(const SpellInfo& spell, const UnitState& caster);
// orig: 0x008017E0.
bool hasPower(const SpellInfo& spell, const UnitState& caster);
// The GameError the client shows for a cast it has no power for ("ERR_OUT_OF_MANA").
// orig: Spell_C_CancelCast's NO_POWER case, the table at 0x00A439C8.
std::string_view noPowerError(std::int32_t powerType);

// Lua's IsUsableSpell, which greys an action button out: why `caster` cannot cast `spell` now (at
// `target`, when it has one), or nothing when it can; NO_POWER is its "not enough mana" (a blue
// button). orig: 0x0080B5D0 then 0x008017E0, in the client's order.
std::optional<std::uint8_t> checkUsable(const SpellInfo& spell, const UnitState& caster, const CastTarget* target);

// What the cast itself refuses, after the cooldown, the target and the range: power, the caster's
// state (stunned, silenced, mounted, sitting, ...), its form and aura states. orig: Spell_C_CheckCast
// @ 0x00739650 (what it checks of pets, items, arenas, skills and reagents is not done here).
//
// The player's own cast is let through some of them by the client's CVars (all "1" by default,
// registered in 0x0051D9B0): the server then stands it up, dismounts it or cancels the form.
struct AutoActions {
    bool stand = true;    // autoStand (0x0071B090): NOT_STANDING
    bool dismount = true; // autoDismount (0x0071B0C0): NOT_MOUNTED, not on a taxi
    bool unshift = true;  // autoUnshift (0x0071B130): NOT_SHAPESHIFT, not on a taxi
};
std::optional<std::uint8_t> checkCast(const SpellInfo& spell, const UnitState& caster, const AutoActions& autos = {});

// Whether `target` is a kind of unit `spell` takes. orig: the target half of 0x00809610.
bool targetFits(const SpellInfo& spell, const CastTarget& target);

// The spell's reach at `target` (yards, centre to centre). orig: 0x007FF480.
struct RangeLimits {
    float min = 0.0f, max = 0.0f;
};
RangeLimits spellRange(const SpellInfo& spell, const UnitState& caster, const CastTarget& target);
// TOO_CLOSE or OUT_OF_RANGE, or nothing in range. orig: 0x00803850.
std::optional<std::uint8_t> checkRange(const SpellInfo& spell, const UnitState& caster, const CastTarget& target);

} // namespace ow::app
