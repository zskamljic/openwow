#pragma once
/// @file combat_log.hpp
/// Builds the combat-log entry a received log packet produces (T-0363). Kept in ow::app rather than in the
/// event pump so the packet -> entry step can be tested without a window. docs/re/combat-log.md.

#include "ow/ui/combat_log.hpp"
#include "ow/ui/game_world.hpp"

#include <cstdint>

namespace ow::app {

/// The client's combat-log object flags (FrameXML Constants.lua, 0x0074DCB0), for the entry's source/destination.
[[nodiscard]] std::uint32_t combatLogFlags(const ui::GameWorld& world, std::uint64_t guid);

/// orig: 0x00751050 drops SMSG_ENCHANTMENTLOG unless the spell has a SpellItemEnchantment row whose byte
/// +0x40 has bit 2 clear. Without the DBC there is no row, so nothing is posted (T-0363).
[[nodiscard]] bool acceptsEnchantmentLog(const ui::GameWorld& world, std::uint32_t spell);

/// SMSG_ENCHANTMENTLOG -> ENCHANT_APPLIED/ENCHANT_REMOVED entry: resolves the names from Item.dbc / the item
/// cache / SpellItemEnchantment.dbc and fills the 11 Lua arguments 0x0074E290 produces.
[[nodiscard]] ui::CombatLogEntry enchantmentLogEntry(const ui::GameWorld& world, const ui::EnchantmentLogView& log,
                                                     double timestamp);

} // namespace ow::app
