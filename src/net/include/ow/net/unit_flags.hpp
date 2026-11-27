#pragma once

// UNIT_FIELD_FLAGS / UNIT_FIELD_FLAGS_2 / PLAYER_FLAGS bits (next to update_fields.hpp). AzerothCore names where the
// codebase already uses them; addresses noted where known from RE/comments. Use these instead of local literals.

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

namespace ow::net::npc_flag {

// UNIT_NPC_FLAGS. The NPC chooser tests gossip first (0x006DDBB0); 0x00729530 refuses a unit with
// unit_flag::NoNpcInteract before looking at any of these.
inline constexpr std::uint32_t Gossip = 0x00000001;

} // namespace ow::net::npc_flag

namespace ow::net::item_flag {

// ItemStats::flags (the item cache's flags, Item.dbc column 19) and ITEM_FIELD_FLAGS (the item object's field
// 0x15). AzerothCore's ITEM_FLAG_* names where they exist; the client addresses of the tests in comments.
inline constexpr std::uint32_t Soulbound = 0x00000001;      // ITEM_FIELD_FLAGS, Item_IsSoulbound 0x00708520
inline constexpr std::uint32_t BoundTradeable = 0x00000100; // ITEM_FIELD_FLAGS, Item_IsBoundForGood 0x00708B40
inline constexpr std::uint32_t Readable = 0x00000200;       // ITEM_FIELD_FLAGS, Item_Use 0x00708C20
inline constexpr std::uint32_t Conjured = 0x00000002;       // ItemStats::flags, tooltip's ITEM_CONJURED
inline constexpr std::uint32_t Lootable = 0x00000004;       // ItemStats::flags, Item_Use 0x006DCD70
inline constexpr std::uint32_t Wrapper = 0x00000200;        // ItemStats::flags, Item_Use 0x00708C20
inline constexpr std::uint32_t Charter = 0x00002000;        // ItemStats::flags, 0x00708C20 and 0x005210D0
inline constexpr std::uint32_t Prospectable = 0x00040000;   // ItemStats::flags, 0x005210D0
inline constexpr std::uint32_t Millable = 0x20000000;       // ItemStats::flags, 0x005210D0
inline constexpr std::uint32_t NoSkillNeeded = 0x20040000;  // ItemStats::flags, 0x006DC3F0

// SpellItemEnchantment.dbc column 32 (the in-memory row's +0x40, docs/re/spell-rules.md): an enchantment with it
// binds the item (Item_IsSoulbound 0x00708520, BIND_ENCHANT 0x005210D0).
inline constexpr std::uint32_t EnchantBinds = 0x00000001;

} // namespace ow::net::item_flag

namespace ow::net::player_flag {

// PLAYER_FLAGS (the client's player block +0x1008, +8). AzerothCore's PLAYER_FLAGS_* names.
inline constexpr std::uint32_t Afk = 0x00000002;
inline constexpr std::uint32_t Dnd = 0x00000004;
inline constexpr std::uint32_t Gm = 0x00000008;
inline constexpr std::uint32_t Ghost = 0x00000010;   // 0x0060F580, 0x006E0FD0
inline constexpr std::uint32_t Resting = 0x00000020; // IsResting 0x0060DD40
inline constexpr std::uint32_t PvP = 0x00000200;     // the tooltip's PVP_ENABLED line
inline constexpr std::uint32_t Developer = 0x00008000;
inline constexpr std::uint32_t CannotAttack = 0x00080000; // bit 19, CGUnit_C::CanAttack 0x00729740
inline constexpr std::uint32_t NoXpGain = 0x02000000;     // IsXPUserDisabled 0x00614140

} // namespace ow::net::player_flag
// NOLINTEND(readability-identifier-naming) T-0440 consolidated unit flag names mirror AzerothCore/client identifiers
