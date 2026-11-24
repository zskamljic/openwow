#pragma once
/// @file combat_log.hpp
/// Builds the combat-log entry a received log packet produces (T-0363). Kept in ow::app rather than in the
/// event pump so the packet -> entry step can be tested without a window. docs/re/combat-log.md.

#include "ow/ui/combat_log.hpp"
#include "ow/ui/game_world.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace ow::app {

/// The client's combat-log object flags (FrameXML Constants.lua, 0x0074DCB0), for the entry's source/destination.
[[nodiscard]] std::uint32_t combatLogFlags(const ui::GameWorld& world, std::uint64_t guid);

/// orig: 0x00751050 drops SMSG_ENCHANTMENTLOG unless the spell has a SpellItemEnchantment row whose byte
/// +0x40 has bit 2 clear. Without the DBC there is no row, so nothing is posted (T-0363).
[[nodiscard]] bool acceptsEnchantmentLog(const ui::GameWorld& world, std::uint32_t spell);

/// SMSG_ENCHANTMENTLOG -> ENCHANT_APPLIED/ENCHANT_REMOVED entry: resolves the names from Item.dbc / the item
/// cache / SpellItemEnchantment.dbc and fills the 11 Lua arguments 0x0074E290 produces.
struct SpellInfo;

/// Whether a spell stays out of the combat log (orig: 0x0074D3F0): Attributes 0x180 (do not display / log), no name,
/// an effect of 36 (LEARN_SPELL), or AttributesEx4 bit 0x1.
[[nodiscard]] bool hiddenFromCombatLog(const SpellInfo& spell);

/// Whether the client's cast time for `spell` is above 0 (orig: CGUnit_C vtable +0x148, 0x0071AD20: SpellCastTimes'
/// base and per-level time, at least its minimum, scaled by the unit's cast speed unless an ability or tradeskill;
/// Attributes 0x2 is "infinite"). Only zero against non-zero matters to the log, and the base decides it.
[[nodiscard]] bool hasCastTime(const SpellInfo& spell);

/// SPELL_CAST_START (5, from SMSG_SPELL_START: 0x00751920, the caster, no destination), SPELL_CAST_SUCCESS (6, from
/// SMSG_SPELL_GO: 0x007519E0, the packet's target unit as the destination) and SPELL_CAST_FAILED (7, from
/// Spell_C_CancelCast: 0x00751AD0, the caster, no destination, then the failure text). The payload is the spell's id,
/// name and school mask (0x0074E290; Spell.dbc +0x88). AttributesEx4 0x2000 leaves the source out (0x00750400).
[[nodiscard]] ui::CombatLogEntry spellCastEntry(const ui::GameWorld& world, std::uint8_t type, const SpellInfo& spell,
                                                std::uint64_t caster, std::uint64_t target,
                                                std::optional<std::string_view> failText, double timestamp);

[[nodiscard]] ui::CombatLogEntry enchantmentLogEntry(const ui::GameWorld& world, const ui::EnchantmentLogView& log,
                                                     double timestamp);

} // namespace ow::app
