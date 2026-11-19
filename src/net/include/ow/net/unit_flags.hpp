#pragma once

// UNIT_FIELD_FLAGS / UNIT_FIELD_FLAGS_2 bits (next to update_fields.hpp). AzerothCore names where the codebase
// already uses them; addresses noted where known from RE/comments. Use these instead of local literals.

#include <cstdint>

// NOLINTBEGIN(readability-identifier-naming) T-0440 consolidated unit flag names mirror AzerothCore/client identifiers
namespace ow::net::unit_flag {

// UNIT_FIELD_FLAGS
inline constexpr std::uint32_t NonAttackable = 0x00000002;    // 0x2
inline constexpr std::uint32_t PlayerControlled = 0x00000008; // 0x8
inline constexpr std::uint32_t Preparation = 0x00000020;      // arena preparation
inline constexpr std::uint32_t NotAttackable1 = 0x00000080;   // 0x80 (client CanAttack rejects)
inline constexpr std::uint32_t ImmuneToPc = 0x00000100;       // 0x100
inline constexpr std::uint32_t ImmuneToNpc = 0x00000200;      // 0x200 (0x00729C70, 0x007293D0)
inline constexpr std::uint32_t Silenced = 0x00002000;         // 0x2000
inline constexpr std::uint32_t NotAttackable2 = 0x00010000;   // 0x10000 / untargetable (0x00809610 +0xD6)
inline constexpr std::uint32_t Pacified = 0x00020000;         // 0x20000
inline constexpr std::uint32_t Stunned = 0x00040000;          // 0x40000
inline constexpr std::uint32_t InCombat = 0x00080000;         // 0x80000 (e.g. 0x0060F860 UnitAffectingCombat)
inline constexpr std::uint32_t TaxiFlight = 0x00100000;       // 0x100000
inline constexpr std::uint32_t Disarmed = 0x00200000;         // 0x200000 (main hand, 0x00718FC0)
inline constexpr std::uint32_t Confused = 0x00400000;         // 0x400000
inline constexpr std::uint32_t Fleeing = 0x00800000;          // 0x800000
inline constexpr std::uint32_t NotSelectable = 0x02000000;    // 0x2000000 (0x00729740 / 0x0071A390)
inline constexpr std::uint32_t Skinnable = 0x04000000;        // 0x4000000 (skinnable once looted)

// Tab-target / CanAttack exclusions mentioned in hud.cpp (0x00729740).
inline constexpr std::uint32_t NoAttack = NonAttackable | NotAttackable1 | NotAttackable2 | TaxiFlight | NotSelectable;

// 0x00729530: a unit with this flag is never treated as an NPC to talk to.
inline constexpr std::uint32_t NoNpcInteract = NotSelectable;
// 0x0073C330: a change in these bits is treated as a reaction change.
inline constexpr std::uint32_t ReactionChange = NotAttackable1 | ImmuneToPc;

} // namespace ow::net::unit_flag

namespace ow::net::unit_flag2 {

// UNIT_FIELD_FLAGS_2
inline constexpr std::uint32_t FeignDeath = 0x00000001;         // bit 1
inline constexpr std::uint32_t NoSpellClick = 0x00002000;       // 0x2000 (0x0071C570)
inline constexpr std::uint32_t SpellClickInGroup = 0x00001000;  // 0x1000
inline constexpr std::uint32_t AllowEnemyInteract = 0x00004000; // 0x4000
inline constexpr std::uint32_t DisarmOffhand = 0x00000200;      // 0x200
inline constexpr std::uint32_t DisarmRanged = 0x00000400;       // 0x400

} // namespace ow::net::unit_flag2
// NOLINTEND(readability-identifier-naming) T-0440 consolidated unit flag names mirror AzerothCore/client identifiers
