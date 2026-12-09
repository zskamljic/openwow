#pragma once

// The client's own checks before it sends CMSG_CAST_SPELL (T-0151): whether a spell can be cast now
// (Spell_C_CanCast and Spell_C_HasPower, which are Lua's IsUsableSpell), what it costs, whether the
// target is a kind the spell takes, and whether it is in range (Spell_C_CheckTargetAndRange, Lua's
// IsSpellInRange). The client refuses these itself, with the same SpellCastResult texts the server
// would send, and sends nothing. Pure functions of a SpellInfo and the units' update fields, so they
// are tested without a session (tests/spell_rules_test.cpp). docs/re/spell-rules.md has the RE and
// what is left out.

#include "ow/app/spellbook.hpp"
#include "ow/core/function_ref.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"
#include "ow/net/query.hpp"
#include "ow/net/spell.hpp"

#include <glm/ext/vector_double3.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::client {
struct SpellModifiers;
class RuneState;
} // namespace ow::client
namespace ow::object {
class Object;
}

namespace ow::object {
class ObjectManager;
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
    std::uint32_t flags2 = 0;       // UNIT_FIELD_FLAGS_2
    std::uint32_t dynamicFlags = 0; // UNIT_DYNAMIC_FLAGS
    std::uint32_t auraState = 0;    // UNIT_FIELD_AURASTATE: bit n-1 is aura state n
    std::uint8_t form = 0;          // UNIT_FIELD_BYTES_2 byte 3: the shapeshift form, 0 for none
    std::uint32_t formFlags =
        0; // that form's SpellShapeshiftForm.dbc flags (0x1 a stance, 0x400 no spells, 0x100 no unshift)
    bool stealthed = false;      // UNIT_FIELD_BYTES_1 byte 2, UNIT_STAND_FLAGS_CREEP
    std::uint8_t standState = 0; // UNIT_FIELD_BYTES_1 byte 0: 0 standing
    bool mounted = false;        // UNIT_FIELD_MOUNTDISPLAYID set
    float combatReach = 0.0f;
    std::array<std::int32_t, 7> costModifier{}; // UNIT_FIELD_POWER_COST_MODIFIER, by school
    std::array<float, 7> costMultiplier{};      // UNIT_FIELD_POWER_COST_MULTIPLIER, by school
    float modCastSpeed = 1.0f;                  // UNIT_MOD_CAST_SPEED: haste scales cast times by it
    std::uint32_t rangedAttackTime = 0;         // UNIT_FIELD_RANGEDATTACKTIME, ms (the weapon's, with haste)
    // The worn weapons as the item query has them (the caster's, ours only): the ranged slot's delay and
    // RangedModRange (percent; none while not cached or nothing worn), the main hand's delay.
    std::uint32_t rangedWeaponDelay = 0, mainHandDelay = 0;
    std::optional<float> rangedWeaponRange;
    std::uint64_t charm = 0, summon = 0;      // UNIT_FIELD_CHARM, UNIT_FIELD_SUMMON: the pet we control
    const client::RuneState* runes = nullptr; // ours, a death knight's (the caster's only)
    glm::vec3 position{};
    bool moving = false;
    // Moving forward, strafing or falling (movement flags 0x100D) faster than twice the walk speed: what
    // 0x00716FA0 and the range leeway ask of both units.
    bool runningLeeway = false;
    // Our class's SpellFamilyName (ChrClasses.SpellClassSet) and our talents' and auras' spell modifiers: the
    // caster's only (null for anyone else).
    std::uint32_t family = 0;
    const client::SpellModifiers* modifiers = nullptr;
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
// What a channel costs each second (orig: 0x007FF100): ManaPerSecond + (level - BaseLevel) * ManaPerSecondPerLevel,
// not clamped at 0 as powerCost's levels are; when positive, times SPELLMOD_COST's percentage only (its flat part is
// not added).
std::int32_t powerCostPerSecond(const SpellInfo& spell, const UnitState& caster);
// The spell's own kind (orig: 0x007FE1B0), which picks the friendly or hostile range when there is no target:
// 1 helpful (Targets 0x100; else an effect at the caster that is no dummy aura, or at an ally/party/area of allies),
// 2 harmful (Targets 0x80, or an implicit target at an enemy), 0 neither.
int spellKind(const SpellInfo& spell);

// What the caster's spell modifiers add to `spell` for modifier op `op` (5 range, 14 cost, ...): the flat sum and
// the percentage (100 + the percent sum, at least 0) over the spell's SpellFamilyFlags bits; nullopt when nothing
// applies - another class's spell, AttributesEx3 0x20000000, or all zero. orig: 0x007FD970.
inline constexpr std::uint8_t kSpellModRange = 5, kSpellModRadius = 6, kSpellModCost = 14;
inline constexpr std::uint8_t kSpellModCastTime = 10, kSpellModCooldown = 11, kSpellModGlobalCooldown = 21;
std::optional<std::pair<std::int32_t, std::int32_t>> spellModifier(const SpellInfo& spell, const UnitState& caster,
                                                                   std::uint8_t op);
// `value` with op `op` applied: (value + flat) * percentage / 100, in integers as the client's 0x007FDB50 (the
// division rounds towards zero); `value` unchanged when nothing applies.
std::int32_t modifiedValue(const SpellInfo& spell, const UnitState& caster, std::uint8_t op, std::int32_t value);
// The cast time in ms as the client works it out for its own checks (orig: Spell_C_GetCastTime @ 0x007FF180):
// SpellCastTimes' base, the cast-time modifier (op 10: a -100% one makes the spell instant), then the caster's
// UNIT_MOD_CAST_SPEED unless the spell is an ability or a trade skill (Attributes 0x30) or ignores modifiers
// (AttributesEx3 0x20000000); a ranged attack (Attributes 0x2) adds 500, then all of it scales by
// rangedAttackTime / rangedWeaponDelay when both are known. Never below 0.
std::uint32_t castTime(const SpellInfo& spell, const UnitState& caster);
// The same before the clamp at 0 (the client's allowNegative, which GetSpellInfo asks for): Auto Shot's base of
// -1000000 (SpellCastTimes 18) scaled by the ranged attack time over the bow's delay.
std::int32_t signedCastTime(const SpellInfo& spell, const UnitState& caster);
// A spell's own cooldowns when SMSG_SPELL_COOLDOWN gives 0 ms for it (orig: Spell_C_HandleSpellCooldown @
// 0x00806DD0): its RecoveryTime and CategoryRecoveryTime with the cooldown modifier (op 11; the category's not for
// AttributesEx6 0x80000000, 0x007FEF60, after SpellCategory flag 1's main-hand scaling and a ranged attack's
// rangedAttackTime), and its global cooldown with op 21. Never below 0.
std::uint32_t recovery(const SpellInfo& spell, const UnitState& caster);
std::uint32_t categoryRecovery(const SpellInfo& spell, const UnitState& caster);
std::uint32_t globalCooldown(const SpellInfo& spell, const UnitState& caster);
// Whether `caster`'s ready runes pay for `spell`'s SpellRuneCost (orig: 0x005EE5B0): the counts scaled by the cost
// percentage (UNIT_FIELD_POWER_COST_MODIFIER and _MULTIPLIER of its school, then op 14) when that is above 100, 0%
// being free; each type's shortfall must be made up by ready death runes. True without a rune state.
bool hasRunes(const SpellInfo& spell, const UnitState& caster);
// A spell that teaches a spell we already know - or a rank above it, walking the ranks with `nextRank` - gives the
// client's ERR_SPELL_ALREADY_KNOWN_S with the taught spell, and nothing is cast (orig: 0x00739650's
// SPELL_EFFECT_LEARN_SPELL branch over 0x007260E0 and 0x00726160). Returns that spell. An effect with
// EffectTriggerSpell 0 teaches what the casting item names (`itemTaught`: its spell with trigger 6, a tome or a
// recipe). The pet's version (ERR_PET_SPELL_ALREADY_KNOWN_S) is not done.
std::optional<std::uint32_t> alreadyKnown(const SpellInfo& spell, core::FunctionRef<bool(std::uint32_t)> knows,
                                          core::FunctionRef<std::uint32_t(std::uint32_t)> nextRank,
                                          std::uint32_t itemTaught = 0);
// Whether a toggled spell is on for the player: one of the player's `auras` (net::AuraSlot) is the spell's and
// positive (orig: 0x00802CB0, which GetShapeshiftFormInfo and the cast's toggle ask). Only a spell with an active
// icon, or a companion, is ever on. The client's other two ways, a companion's summoned critter and a mount whose
// creature matches a MOUNTED aura's, are app::companionOn (companions.hpp). Not done: its +0x9F4 override that
// turns a shapeshift off, which is not modelled (unit_names.cpp says the same).
template <std::ranges::input_range Auras> bool spellOn(const SpellInfo& spell, const Auras& auras) {
    if (spell.activeIconId == 0 && !spell.companion) {
        return false;
    }
    return std::ranges::any_of(auras, [&](const net::AuraSlot& a) {
        return a.spellId == spell.id && (a.flags & net::aura_flag::Positive) != 0;
    });
}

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

// What the player carries and wears, as the item checks see it (built from our own item objects).
inline constexpr std::size_t kEquipmentAndBagSlots = 23; // 0..18 worn, 19..22 the bags (the client's slot loop bound)
inline constexpr std::size_t kMainHandSlot = 15, kOffHandSlot = 16, kRangedSlot = 17;
inline constexpr std::size_t kFirstBagSlot = 19;      // 19..22 hold the bags
inline constexpr std::size_t kFirstBackpackSlot = 23; // the backpack's 16, as an ItemPlace's slot in bag 0xFF
inline constexpr std::size_t kBackpackSlots = 16;     // PLAYER_FIELD_PACK_SLOT_1..16
inline constexpr std::size_t kMaxBagSlots = 36;       // the most a bag holds (CONTAINER_FIELD_SLOT_1..36)
inline constexpr std::uint8_t kPlayerBag = 0xFF;      // an ItemPlace's bag for the worn slots and the backpack

// The item guid in inventory slot `slot` (PLAYER_FIELD_INV_SLOT_HEAD: 0..18 worn, 19..22 the bags); 0 for none.
[[nodiscard]] std::uint64_t inventorySlotGuid(const object::Object& player, std::size_t slot);
// Each carried item (not the worn ones) with where it is, in the client's walk order (0x007546F0 over the inventory
// slots, into each bag as its slot comes): the bags in slots 19..22, then the backpack. Stops at the first item
// `visit` returns true for and gives its place; nullopt when it never did.
std::optional<net::ItemPlace>
walkCarried(const object::ObjectManager& objects, const object::Object& player,
            core::FunctionRef<bool(const net::ItemPlace& place, const object::Object& item)> visit);
struct CarriedItems {
    struct Worn {
        std::int32_t itemClass = 0;
        std::uint32_t subClass = 0;
        bool broken = false;        // durability 0 out of a maximum above 0: it counts as not worn
        std::uint32_t ammoType = 0; // a ranged weapon's: the projectile subclass it fires (item query)
    };
    struct Carried {
        std::uint32_t entry = 0, count = 0;
        std::int32_t itemClass = -1; // Item.dbc's (or the item query's); -1 unknown
        std::uint32_t subClass = 0;
        std::array<std::uint32_t, 5> chargedSpells{}; // its on-use spells that have charges (item query)
    };
    // A carried or worn item's TotemCategory (the item query's, resolved through TotemCategory.dbc).
    struct Tool {
        std::uint32_t type = 0, mask = 0;
    };
    std::array<std::optional<Worn>, kEquipmentAndBagSlots> worn;
    std::vector<Carried> bags;                    // the backpack and the bags together
    std::vector<Tool> tools;                      // worn and carried
    std::array<std::uint32_t, 3> noReagentCost{}; // PLAYER_NO_REAGENT_COST_1..3: family flags
    std::uint32_t ammo = 0;                       // PLAYER_AMMO_ID: the projectile the ammo slot names
    bool reagentsFree = false; // cast through an item with ITEM_FLAG_NO_REAGENT_COST (0x10000000; Spell_C_CanCast)
    [[nodiscard]] std::uint32_t count(std::uint32_t entry) const;
    [[nodiscard]] const Carried* find(std::uint32_t entry) const;
};
// Why the item checks refuse, with what the message names: an item id (reagents, totems) or the item class and
// subclass mask (an equipped weapon or armour).
struct ItemRefusal {
    std::uint8_t result = 0;
    std::uint32_t arg1 = 0, arg2 = 0;
};
// The totems, tools, reagents and equipped item a spell needs, in the client's order: totems (0x83 TOTEMS), tool
// categories (0x82 TOTEM_CATEGORY, the category's id), reagents (0x64 REAGENTS, one more of a reagent whose own
// on-use spell with charges is this spell; skipped in an arena's preparation for AttributesEx5 0x2 spells and for
// the family flags our PLAYER_NO_REAGENT_COST covers), then the equipped item (0x1D EQUIPPED_ITEM_CLASS,
// 0x1E _MAINHAND, 0x1F _OFFHAND; both hands for AttributesEx3 0x400|0x1000000) and the ammo a worn ranged weapon
// fires (0x34 NEED_AMMO, the ammo type): PLAYER_AMMO_ID set and such a projectile carried.
// orig: 0x008091D0 and 0x008093D0. Not done: 0x008093D0 lets a weapon through without ammo when a list at
// 0x00AD3F4C (0x34-byte entries keyed by the weapon's guid, flag 0x10) says so; we don't know that list yet.
std::optional<ItemRefusal> checkItems(const SpellInfo& spell, const UnitState& caster, const CarriedItems& items);

// What `self` carries and wears, read from our own objects: PLAYER_FIELD_INV_SLOT_HEAD's 23 guids (worn, then the
// bags), each bag's CONTAINER_FIELD_SLOT_1.., the backpack's PLAYER_FIELD_PACK_SLOT_1..16, every item's entry and
// stack count, PLAYER_AMMO_ID; Item.dbc gives an item's class and subclass, `stats` (the item cache, null while an
// item is unknown) its ammo type, on-use spells and tool category, which `tool` resolves.
CarriedItems carriedItems(const object::ObjectManager& objects, std::uint64_t self,
                          const db::DbcStore<db::schema::Item>* itemTable,
                          core::FunctionRef<const net::ItemStats*(std::uint32_t)> stats,
                          core::FunctionRef<std::optional<ToolCategory>(std::uint32_t)> tool);

// Where the first carried `entry` is, in the client's walk order (0x007546F0 over the inventory slots, into each
// bag as its slot comes): the worn slots when `worn`, the bags in slots 19..22, then the backpack (slots 23..38).
std::optional<net::ItemPlace> findItem(const object::ObjectManager& objects, std::uint64_t self, std::uint32_t entry,
                                       bool worn);
// How many of `entry` the bags and the backpack hold (an item slot's count, GetActionCount).
[[nodiscard]] std::uint32_t carriedCount(const object::ObjectManager& objects, std::uint64_t self, std::uint32_t entry);
// An item's spell for using it: the first of its five with trigger 0 (ON_USE) - 0x00707C60, which falls back to an
// enchantment's use spell (0x00706EC0): the first of the item object's 12 update-field enchantments whose row has an
// Effect of type 7 (SPELL_EFFECT_SPELL) with a nonzero argument. `item` may be null when there is no object yet.
// And the spell a tome or recipe teaches: its spell with trigger 6 (LEARN_SPELL_ID; 0x00739650). 0 for none.
[[nodiscard]] std::uint32_t useSpell(const net::ItemStats& item);
[[nodiscard]] std::uint32_t useSpell(const net::ItemStats& item, const object::Object* object,
                                     const db::DbcStore<db::schema::SpellItemEnchantment>* enchantments);
[[nodiscard]] std::uint32_t learnedSpell(const net::ItemStats& item);

// Whether `target` is a kind of unit `spell` takes. orig: the target half of 0x00809610.
bool targetFits(const SpellInfo& spell, const CastTarget& target);

// The spell's reach at `target` (yards, centre to centre). orig: 0x007FF480.
struct RangeLimits {
    float min = 0.0f, max = 0.0f;
};
RangeLimits spellRange(const SpellInfo& spell, const UnitState& caster, const CastTarget& target);
// TOO_CLOSE or OUT_OF_RANGE, or nothing in range. orig: 0x00803850.
std::optional<std::uint8_t> checkRange(const SpellInfo& spell, const UnitState& caster, const CastTarget& target);

// Where a ground spell's targeting cursor points, as 0x00803EE0 grades it for WorldFrame_UpdateSpellTargetCursor
// (0x004F66C0): within the spell's range for a place (no target's reach) is Valid (the Cast cursor and, with it, the
// ground circle); beyond four times the maximum is Far; too close, too far or nothing under the mouse is Unable. Far
// and Unable both show UnableCast.
enum class PlaceState : std::uint8_t { Valid, Unable, Far };
[[nodiscard]] PlaceState placeState(const SpellInfo& spell, const UnitState& caster,
                                    const std::optional<glm::vec3>& place);
// The spell's area in yards: the larger of its first two effects' SpellRadius (radius + caster level * per level; the
// third effect is not looked at), then SPELLMOD_RADIUS as (radius + flat) * pct / 100. orig: 0x008019C0.
[[nodiscard]] float spellRadius(const SpellInfo& spell, const UnitState& caster);
// The circle under a ground spell's targeting cursor: Spell-Shadow-Acceptable at a Valid place, `min(spellRadius,
// 20)` yards (0x009F281C), else Spell-Shadow-Unacceptable; a radius of 0 is drawn 25/18 yards wide (0x009F98DC).
// Nothing when Far. orig: WorldFrame_UpdateSpellTargetCursor @ 0x004F66C0 sets it, 0x004F8A40 draws it.
struct PlaceCircle {
    bool acceptable = false;
    float radius = 0.0f;
};
[[nodiscard]] std::optional<PlaceCircle> placeCircle(const SpellInfo& spell, const UnitState& caster, PlaceState state);

// The targets of a ground spell cast at `place` (the targeting cursor, T-0201): the source location
// when the spell's Targets ask for one (0x20), else the destination (0x40), with no transport.
// orig: Spell_C_TargetLocation @ 0x0080C340, which fills the source first and keeps waiting for the
// destination when a spell asks for both (none we cast does).
[[nodiscard]] net::SpellTargets placeTargets(const SpellInfo& spell, const glm::dvec3& place);

// The lowest value of effect `e` (0..2) for a player whose value in the spell's skill line is `skill`
// (object::skillWithBonuses; a class spell's line is at level * 5): base points + 1, plus the points per level
// times the caster's spell level, rounded. The spell level is the skill, capped at MaxLevel * 5 when the spell has
// one, divided by 5 (0x006DC330, Spell_C_GetCasterSpellLevel 0x007FF070), less the spell's BaseLevel, not below 0.
// orig: 0x008016C0 -> 0x007FF770, without the spell modifiers it applies last (ops 8, 3/12/23, 0/22, 2) and without
// the stance replacement of 0x006D4920.
[[nodiscard]] int effectValue(const SpellInfo& spell, std::size_t e, int skill);

// Skinning (docs/re/click-to-move.md "Skinning"). The spell the client casts on a skinnable creature of `kind`
// (client::skinKind): the known spell whose first effect is SKINNING (0x5F) with that misc value; 0 for none. The
// client keeps one per kind (g_skinSpells 0x00BE5D6C, written by SpellBook_AddSpell 0x00542030 for each spell learned
// and zeroed when that spell is removed, 0x0053FAD0); this takes the last of `known`, which differs only after the last
// one learned of two is removed.
inline constexpr std::uint32_t kEffectSkinning = 0x5F;

// ENCHANT_ITEM_TEMPORARY (SpellEffect.dbc 54; e.g. Minor Wizard Oil, Spell.dbc 25117, has it in effect 0): the
// effect that picks a held weapon for an oil or a weapon imbue (0x0080C790 and 0x005210D0, docs/re/spell-rules.md).
inline constexpr std::uint32_t kEffectEnchantItemTemporary = 54;
[[nodiscard]] std::uint32_t skinSpell(std::span<const std::uint32_t> known, const Spellbook& book, std::uint32_t kind);
// Stuck() (docs/re/help.md): the spell it casts, the known spell whose first effect is STUCK (84; g_stuckSpell
// 0x00BE7D8C, kept by SpellBook_AddSpell 0x00542030 and SpellBook_RemoveSpell 0x0053FAD0 as g_skinSpells is); the last
// of `known`, 0 for none.
inline constexpr std::uint32_t kEffectStuck = 84;
[[nodiscard]] std::uint32_t stuckSpell(std::span<const std::uint32_t> known, const Spellbook& book);
// The value the client compares with client::skinningSkillNeeded: that of the spell's first SKINNING effect for
// `skill`; 0 without one. orig: 0x00731260.
[[nodiscard]] int skinningValue(const SpellInfo& spell, int skill);

} // namespace ow::app
