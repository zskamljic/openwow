# Spells

How a spell is cast and what the server says about everyone's casts, as of build 12340 (3.3.5a).
Every layout here was read out of `Wow.exe`. The handlers for the cast opcodes are registered by
`FUN_008100E0` (`.\Spell_C.cpp`), the rest by the object/combat registrars (docs/protocol/opcodes.md
lists every handler). AzerothCore's writers were used as a cross-check; where they disagree the client
wins (§10 of AGENTS.md).

Our code: `src/net/spell.{hpp,cpp}` (packets), `src/client` (spells, casts, cooldowns, auras), and `src/app`
(the interim HUD's action keys, cast bar and damage text).

## Reading notes

`FUN_0047B340` is `CDataStore::GetUInt8`, `FUN_0047B3C0` is `GetUInt32`, `FUN_0047B440` is
`GetFloat`, `CDataStore__GetGuid64` (0x0047B400) reads a **full** u64 and `CDataStore_ReadPackedGuid` a packed one.
Which one a field uses is what the tables below say. It varies inside a single packet: `SMSG_SPELL_GO` carries
packed guids in its header and full guids in its hit list.

## Spell targets (`SpellCastTargets`)

Read by `FUN_009AB9C0` and written by `FUN_009AB8B0`. The mask decides what follows:

| mask bits | field |
|---|---|
| (always) | u32 mask. 0 means the caster itself |
| any of `0x18A02` (unit, …) | packed guid: the unit/object |
| any of `0x1010` (item, …) | packed guid: the item |
| `0x20` source location | packed transport guid, float x, y, z |
| `0x40` destination location | packed transport guid, float x, y, z |
| `0x2000` string | 128 bytes, a fixed-size field (not a C string) |

## The cast

| opcode | direction | payload |
|---|---|---|
| `0x0AB` `CMSG_USE_ITEM` | C>S | u8 bag (0xFF the player), u8 slot, u8 cast count, u32 spell, u64 item guid, u32 glyph, u8 flags, targets. docs/re/action-bar.md |
| `0x128` `CMSG_SET_ACTION_BUTTON` | C>S | u8 slot (0..143), u32 action (0 clears); no answer |
| `0x12E` `CMSG_CAST_SPELL` | C>S | u8 cast count, u32 spell, u8 flags, targets. Flag 2 (missile trajectory) appends float pitch, float speed and a movement block. `FUN_0080AC90` |
| `0x12F` `CMSG_CANCEL_CAST` | C>S | u8 **0**, u32 spell. The client always writes a 0 counter (`FUN_00808200`) |
| `0x130` `SMSG_CAST_FAILED` | S>C | u8 cast count, u32 spell, u8 SpellCastResult, then u32, u32. The client reads each only *while bytes remain* (`FUN_00809AF0`) |
| `0x131` `SMSG_SPELL_START` | S>C | header, then the start body below |
| `0x132` `SMSG_SPELL_GO` | S>C | header, then the go body below |
| `0x133` `SMSG_SPELL_FAILURE` | S>C | packed caster, u8 cast count, u32 spell, u8 reason (`FUN_00809C70`) |
| `0x2A6` `SMSG_SPELL_FAILED_OTHER` | S>C | the same (`FUN_00806AD0`) |

**Header** (`FUN_0080FEE0`, shared by start and go): packed cast item (the caster again when no item),
packed caster, u8 cast count, u32 spell, u32 cast flags.

**Start body** (`FUN_00806700`): u32 cast time (ms), targets, then the cast-flag blocks in order:
`0x800` u32 power left; `0x200000` runes (u8 ready-before, u8 ready-after, one u8 per bit set
before and cleared after, six bits); `0x20` u32 ammo display, u32 inventory type; `0x4000000` u32, u32
immunities. Cast flag `0x1` suppresses the cast animation (`FUN_00805330` runs only when it is clear).

**Go body** (`FUN_0080E1B0`): u32 server time; u8 hit count and that many **full u64** guids; u8 miss
count, each a full u64 guid plus u8 SpellMissInfo, plus a u8 reflect result when the reason is 11
(reflect); targets; `0x800` power; `0x200000` runes; `0x20000` float elevation, u32 delay;
`0x20` ammo (2×u32); `0x80000` 2×u32. The tail depends on the *target* mask: `0x40` (destination) adds a u8,
followed by a block (`FUN_0080E100`) when that u8 is non-zero. Target mask `0x80000` adds a u32 count of
entries. We do not read the tail.

## Cooldowns

| opcode | payload |
|---|---|
| `0x134` `SMSG_SPELL_COOLDOWN` | **u64** guid (ours or our pet's, otherwise ignored), u8 flags, then `{u32 spell, u32 ms}` until the end. A cooldown of 0 means "Spell.dbc's own" (`FUN_00806DD0`) |
| `0x135` `SMSG_COOLDOWN_EVENT` | u32 spell, **u64** guid. A deferred cooldown starts now (`FUN_00804010`) |
| `0x1DE` `SMSG_CLEAR_COOLDOWN` | u32 spell, u64 guid (same handler) |
| `0x491` `SMSG_MODIFY_COOLDOWN` | u32 spell, u64 guid, i32 delta (same handler; not handled by us) |

Flag bit 1 of `SMSG_SPELL_COOLDOWN` means the cooldown starts when the effect ends. Bit 2 means no
global cooldown is applied.

## At login

`0x12A` `SMSG_INITIAL_SPELLS` (`FUN_006DF050`): u8 (dropped), u16 n × {u32 spell, u16 (dropped)},
u16 n × {u32 spell, u16 item, u16 category, u32 cooldown ms, u32 category cooldown ms}. The top bit
of the category cooldown is a flag that the client splits off.
AzerothCore may send fewer cooldown entries than the count says (it counts the ones the client tracks itself;
docs/re/server-quirks.md). The client reads past the end regardless (failed reads leave the last entry's values), so
openwow keeps the whole entries and ignores the shortfall (T-0204).

`0x129` `SMSG_ACTION_BUTTONS` (`FUN_006D8750`): u8 state. Then, only for states 0 and 1, 144 × u32:
the action id in the low 24 bits and the type in the top byte (0 spell, 0x40 macro, 0x80 item). State 2 clears
the bars (the server sends it when a talent spec has none).

## What a spell did

`0x250` `SMSG_SPELLNONMELEEDAMAGELOG` (`FUN_006D3840`): packed **target**, packed caster, u32 spell, u32
damage, u32 overkill, u8 school mask, u32 absorbed, u32 resisted, u8 physical, u8 (dropped), u32
blocked, u32 hit info (bit 1: critical), u8 debug. When the debug byte is set it is followed by
2 floats for hit info bit 0, 2 for bit 2 and 6 for bit 5.

`0x24E` `SMSG_PERIODICAURALOG` (`FUN_007531F0`): packed target, packed caster, u32 spell, u32 count,
then per entry u32 aura type and:

- 3 / 89 (periodic damage, percent damage): u32 damage, u32 overkill, u32 school, u32 absorbed, u32 resisted, u8 crit;
- 8 / 20 (periodic heal, obs. mod health): u32 heal, u32 overheal, u32 absorbed, u8 crit;
- 21 / 24 (periodic energize, obs. mod power): u32 power type, u32 amount;
- 64 (periodic mana leech): u32 power type, u32 amount, float multiplier;
- any other type: the client's `default` case skips the rest of the packet and keeps the entries before
  it, and so do we.

## Auras

`0x495` `SMSG_AURA_UPDATE_ALL` and `0x496` `SMSG_AURA_UPDATE` (`FUN_007300A0`, entries by
`FUN_00716510`): packed unit guid, then until the end of the packet, per slot:

| field | when |
|---|---|
| u8 slot | always |
| u32 spell | always; **0 empties the slot** and nothing else follows |
| u8 flags, u8 caster level, u8 stack/charges | spell ≠ 0 |
| packed caster guid | flags & `0x08` clear (when it is set, the caster is the unit itself) |
| u32 full duration, u32 remaining (ms) | flags & `0x20` |

The other flag bits are `0x10` positive and `0x80` negative. `_ALL` clears every slot the unit had
before reading.
