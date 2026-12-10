# Companions: the critter and mount lists (T-0435)

The client keeps companion spells (Spell_IsCompanion `0x008009B0`: Effect[0] SUMMON into SummonProperties slot 5, or
EffectApplyAuraName[0] MOUNTED) out of the spellbook, in two lists of its own. Ours: `app::Companions`
(`src/app/companions.cpp`), the Lua functions in `src/ui/src/companion_api.cpp`, HudWorld's `spellOn` and
`turnCompanionOff`.

## The lists

`0x00BE8DF8 + type * 0x10`: count, then (+4) the spell array (`0x00BE8DF4` capacity, `0x00BE8E00` growth). The type
is `0x0053B410`: Effect[0] SUMMON (28) 0 (CRITTER), else EffectApplyAuraName[0] MOUNTED (78) 1 (MOUNT), else 2
(only the action and cursor functions name it, "UNKNOWN"). Names: the table `0x00ACCCC4`.

- **Learned** (SpellBook_AddSpell `0x00542030`, `announce` = Player_AddSpell's 4th argument: 0 for the spells of
  SMSG_INITIAL_SPELLS, 1 for SMSG_LEARNED_SPELL): appended; the tutorial 0x33 (critter) or 0x34 (mount) flagged
  (not done); the creature (EffectMiscValue[0]) asked from the creature cache (`0x0067B6A0`, CMSG_CREATURE_QUERY with
  the made-up guid `0x1FE00000:spell`) with the callback `0x0053EBC0`. Cached: when announced, GameError 0x3E
  (`ERR_LEARN_COMPANION_S` with the name: kind 0, a SYSTEM chat line, no sound), the sort, COMPANION_LEARNED.
  Not cached: the pending count `0x00BE5D80` goes up.
- **The callback** `0x0053EBC0`: the count goes down; a record and announced: the chat line, the sort,
  COMPANION_LEARNED; else the sort once the count is 0.
- **Removed** (SpellBook_RemoveSpell `0x0053FAD0`): out of its list, the sort, COMPANION_UNLEARNED.
- **Entering the world** (`0x006E7F50`): SpellBook_Clear empties them; every known spell is added unannounced, then
  sorted.
- **The sort** (`0x0053CEC0`): nothing while the count is above 0; each non-empty list qsorted by `0x0053C7C0` (the
  creatures' names from the cache, the client's text compare `0x0076EC80`; a spell without a cached name after one
  with), then COMPANION_UPDATE (no argument) when either had anything. qsort is not stable; ours keeps ties in order.

Events (FrameScript_InitGameEventNames `0x00608880`): 0x25E COMPANION_LEARNED, 0x25F COMPANION_UNLEARNED, 0x260
COMPANION_UPDATE. `0x0053B440(type)` fires 0x260 with "CRITTER"/"MOUNT": from CGUnit_C_OnAuraApplied `0x00724820`
and CGUnit_C_OnAuraRemoved `0x0071E930` for each MOUNTED aura on the player (MOUNT), and from `0x006CF6C0`, the
player's UNIT_FIELD_CRITTER callback (CRITTER). Ours polls both once a frame (one event per aura that came or went).

Seen live (Owcastbar learning 10673 Bombay Cat, 10674 Cornish Rex Cat, 458 Brown Horse, all three names asked at
once): `CHAT_MSG_SYSTEM "You have added the pet Brown Horse to your collection."`, LEARNED, the same for Bombay Cat,
then for the last one the chat line, UPDATE, LEARNED - the sort waits until no name is outstanding.

## On, and off

Spell_C_IsSpellOn `0x00802CB0` (needs activeIconID or a companion): for each SUMMON effect, the player's critter
object (UNIT_FIELD_CRITTER) whose entry is the effect's creature and UNIT_FIELD_CREATEDBY the player; else, when the
SummonProperties slot of **EffectMiscValueB[0]** (+0x1C4, for every effect) is 5, the answer is whether the critter
guid's entry (`lo >> 24 | (hi & 0xFFFFF) << 8`) is the creature. Then the spell's own positive aura. Then, for a
spell whose EffectApplyAuraName[0] is MOUNTED, any aura of the player whose spell's EffectApplyAuraName[0] is MOUNTED
with the same EffectMiscValue[0]. Ours: `app::companionOn` + `app::spellOn`.

Turning one off (`0x00802F80`, the player's part): nothing while charmed (UNIT_FIELD_CHARMEDBY); a SUMMON effect whose
creature is the critter's entry (slot 5 as above) sends CMSG_DISMISS_CRITTER (0x48D, u64 the critter). A spell with an
aura effect (`0x007FDF20` -> `Spell_IsAuraEffectWithoutEffect27 @ 0x0076BE10`: 6, 35, 65, 119, 128, 129, 143): while mounted
(UNIT_FIELD_MOUNTDISPLAYID) and applying MOUNTED, another of the player's auras whose spell applies MOUNTED[0] with
the same creature is turned off instead; else the mount's model comes off at once (`0x00740450(0)`; ours: `Session::dismountLocally`, T-0517,
docs/re/mounts.md); the forms and vehicle parts (no companion has them) and an AttributesEx 0x2000 case
that sends nothing (with `0x006E2880`, not done); then CMSG_CANCEL_AURA (0x136, u32 the spell). Another unit (a pet)
gets CMSG_PET_CANCEL_AURA 0x26B (not used here). T-0397: the player's path is now shared by `DismissCompanion`,
`CancelUnitBuff`, `CancelShapeshiftForm` and a toggled cast in `ow::app::SpellBar::turnSpellOff`; the form branch
refuses a forms-bar spell when the Lua caller is tainted. The vehicle branch and the AttributesEx 0x2000 refusal are still not modelled.

## The Lua API (table 0x00ACCCE0)

The type argument (`0x0053B600`): arg 1 as text (numbers converted), SStrCmpI against "CRITTER" and "MOUNT"; else the
usage error. The index: `lua_tonumber(2) == 0` (also a non-number) is the usage error; rounded, minus 1, compared
unsigned with the count (0 and below are past the end).

| Function | orig | Answers |
|---|---|---|
| GetNumCompanions(type) | `0x0053C2A0` | the count |
| GetCompanionInfo(type, i) | `0x0053E2C0` | creature, its cached name (nil while not), spell, icon (activeIconID's while on, else SpellIconID's; nil without a row), 1 or nil on; nothing past the end |
| GetCompanionCooldown(type, i) | `0x0053E490` | start, duration, enabled as GetSpellCooldown; nothing without the player |
| PickupCompanion(type, i) | `0x0053C310` -> `0x0053BBC0` | protected (0xE); the cursor reset; the same spell held: put down; none held: picked up; another held: only dropped |
| CallCompanion(type, i) | `0x0053E5E0` | Spell_C_CastSpellAsPlayer |
| DismissCompanion(type) | `0x0053E6B0` | each one that is on -> `0x00802F80` |
| SummonRandomCritter() | `0x0053E7E0` -> `0x006D7B30` | rand() over a list on the player (+0x18D0), cast |

GetActionInfo (`0x005A8F10`) and GetCursorInfo (`0x00515200`) for a companion's spell: "companion", the index in its
list + 1 (`0x0053D990`, 0 for one not in it), "CRITTER"/"MOUNT"/"UNKNOWN"; GetActionInfo adds the spell id.

## Verified

Against the original (tools/run-original.sh --hook, Owcastbar, 2026-11-14) and ours on the same character: the same
lists in the same order, the same GetCompanionInfo / GetCompanionCooldown values, the critter and the horse on after
CallCompanion and off after DismissCompanion with the same four COMPANION_UPDATE events (CRITTER, CRITTER, MOUNT,
MOUNT), `PickupCompanion('MOUNT', 1)` -> GetCursorInfo `companion 1 MOUNT`, GetActionInfo of the slot it was put in
`companion 1 MOUNT 458`, index 0 the usage error, index 3 nothing.
