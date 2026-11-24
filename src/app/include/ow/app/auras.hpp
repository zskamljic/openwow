#pragma once

// A unit's auras as UnitAura, UnitBuff and UnitDebuff list them (T-0345; docs/re/unit-auras.md): which of the
// slots the server sent are shown, in what order, and which one a query (an index or a name, with the filter
// words) names. The client keeps two ordered lists per unit and sorts them when asked (0x0072C510); the order
// puts the player's own auras first, then those of spells the player knows, then the rest, each group in the order
// the auras were first seen. Pure functions of the slots, Spell.dbc and the player's spells, so they are tested
// without a session (tests/auras_test.cpp).

#include "ow/app/spellbook.hpp"
#include "ow/client/spells.hpp"
#include "ow/core/function_ref.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/game_world.hpp"

#include <cstdint>
#include <flat_map>
#include <span>
#include <vector>

namespace ow::db {
class Database;
}

namespace ow::app {

// What the player's spellbook says about auras, gathered as each known spell is added to the book (orig:
// SpellBook_AddSpell 0x00542030; emptied by 0x0053EC40).
struct PlayerAuraLists {
    // The dispel types the player can take off a friend (0x00BE8E3C): EffectMiscValue of each DISPEL (38) effect
    // whose EffectImplicitTargetA is not 6, an enemy.
    std::vector<std::uint32_t> dispels;
    // The creatures the player's spells summon (0x00BE8E4C): EffectMiscValue[0] where Effect[0] is SUMMON (28)
    // or SUMMON_PET (56).
    std::vector<std::uint32_t> summons;
    // The dispel types the player can steal (0x00BE5D68): a known spell whose Effect[0] is STEAL_BENEFICIAL_BUFF
    // (126) on an enemy (target 6) gives its type's SpellDispelType mask, or the type's own bit without one.
    std::uint32_t stealMask = 0;
};
// `spell` answers null for an id Spell.dbc does not have; `db` may be null (then no SpellDispelType masks).
[[nodiscard]] PlayerAuraLists playerAuraLists(std::span<const std::uint32_t> known,
                                              core::FunctionRef<const SpellInfo*(std::uint32_t)> spell,
                                              const db::Database* db);

// What the aura functions read besides the slots.
struct AuraContext {
    core::FunctionRef<const SpellInfo*(std::uint32_t)> spell; // null for an id Spell.dbc does not have
    core::FunctionRef<bool(std::uint32_t)> known;             // the player knows it (g_knownSpells 0x00BE8DC4)
    // The pet's book (0x00BE7D98): SMSG_PET_SPELLS' list, each id with its state in the top byte.
    std::span<const std::uint32_t> petSpells;
    const object::ObjectManager* objects = nullptr; // never null
    std::uint64_t player = 0, pet = 0;              // the pet with the action bar (0x005D3390(0)); 0 for none
    const PlayerAuraLists* lists = nullptr;         // never null
};

using AuraSlots = std::flat_map<std::uint8_t, client::Aura>;

// Whether the aura is listed at all (orig: 0x0053D580).
[[nodiscard]] bool auraShown(const AuraContext& ctx, const client::Aura& aura);
// Whether the "RAID" list has it (orig: 0x0053D8A0 for a helpful aura, 0x0053BDF0 for a harmful one).
[[nodiscard]] bool auraForRaid(const AuraContext& ctx, const client::Aura& aura);
// The "PLAYER" filter, and the first group of the order (orig: 0x0053BD70): the player cast it, or a unit the
// player owns or is owned by did.
[[nodiscard]] bool auraMine(const AuraContext& ctx, const client::Aura& aura);
// The second group of the order (orig: 0x0053D750): an aura spell the player (or the pet) knows, or one cast by a
// summoned creature of a kind the player's spells summon (a totem).
[[nodiscard]] bool auraOurs(const AuraContext& ctx, const client::Aura& aura);
// UnitAura's isStealable for a helpful aura on a unit the player can attack (orig: 0x0053D680 after its
// CanAttack test, which is the caller's).
[[nodiscard]] bool auraStealable(const AuraContext& ctx, const client::Aura& aura);

// Brings the lists up to date with `slots` (orig: 0x0072C510): entries whose slot no longer holds their spell
// go, then every shown aura not listed yet is put in, from the highest slot down, at the end of its group.
void sortAuras(client::AuraOrder& order, const AuraSlots& slots, const AuraContext& ctx);

// The aura `query` names, sorting first if an update came since (orig: 0x0072C9B0); null for none.
[[nodiscard]] const client::Aura* findAura(client::AuraOrder& order, const AuraSlots& slots, const ui::AuraQuery& query,
                                           const AuraContext& ctx);

// The slot index of the party-stats aura a query names (orig: 0x006147C0's member-records branch, which walks
// the spell ids at +0x20/+0x68 and the flags at +0x120/+0x168 in order), -1 for none. The slots hold spell id
// and flag pairs only: no caster, stack, duration or slot flags beyond the harmful/cancelable bits.
[[nodiscard]] int findPartyAura(std::span<const std::uint32_t> spells, std::span<const std::uint8_t> flags,
                                const ui::AuraQuery& query, const AuraContext& ctx);

} // namespace ow::app
