# Melee combat

How a melee fight is started and what the server says about it, as of build 12340 (3.3.5a).
Everything here was read out of `Wow.exe` itself, and cross-checked against AzerothCore's writers
where the client and the server disagree the client wins (§10 of AGENTS.md).

Our code: `src/net/combat.{hpp,cpp}` (packets), `src/client` (attack state), `src/app`
(the interim HUD's right-button attack and the damage text).

## The packets

| opcode | direction | payload |
|---|---|---|
| `0x141` `CMSG_ATTACKSWING` | C>S | packed guid of the unit to hit. Nothing else. |
| `0x142` `CMSG_ATTACKSTOP` | C>S | nothing at all |
| `0x143` `SMSG_ATTACKSTART` | S>C | packed guid attacker, packed guid target |
| `0x144` `SMSG_ATTACKSTOP` | S>C | packed guid attacker, packed guid target, u32 nowDead |
| `0x145` `SMSG_ATTACKSWING_NOTINRANGE` | S>C | none |
| `0x146` `SMSG_ATTACKSWING_BADFACING` | S>C | none |
| `0x147` `SMSG_ATTACKSWING_CANT_ATTACK` | S>C | none |
| `0x148` `SMSG_ATTACKSWING_DEADTARGET` | S>C | none |
| `0x14A` `SMSG_ATTACKERSTATEUPDATE` | S>C | see below |
| `0x14E` `SMSG_CANCEL_COMBAT` | S>C | (not handled yet) |

One handler serves all of them: **`FUN_00756800`**, whose assert strings name the file
(`.\\UnitCombat_C.cpp`). It switches on the opcode:

```
0x143: read packed guid; read packed guid; unit->[0xA28] = 0; set target
0x144: read packed guid; read packed guid; read u32; Unit_AttackStop(target, type)
0x145: FUN_006CEE70(1)          // "out of range"
0x146: FUN_006CEE70(2)          // "wrong facing"
0x148, 0x149: FUN_006E1660()    // one case for both: dead target / cannot attack
0x14A: FUN_007161C0(); FUN_00755630(packet); ... FUN_007512B0(&parsed)
```

`unit->[0xA28] = 0` on the attack start is the important line: it is the attacker's swing timer,
reset to zero, which is why a unit that starts attacking swings **at once** and not one attack
time later. No animation arrives in any packet - the unit animates itself from that timer (see
"Animations" below).

The refusals carry no payload; the client only shows a message (`FUN_006CEE70`) and lets the
swing drop. We do the same (`Session::takeSwingErrors`).

## `SMSG_ATTACKERSTATEUPDATE`

Read by **`FUN_00755630`**, the same function for every swing. The reader primitives are
`CDataStore::GetUInt8` (`FUN_0047B340`), `GetUInt32` (`FUN_0047B3C0`) and `GetFloat`
(`FUN_0047B440`) - names confirmed by disassembly, not by the decompiler's guesses.

```
u32  hitInfo                                     struct +0x10
packed guid attacker                             +0x00
packed guid target                               +0x08
u32  damage (the whole hit, all schools)         +0x14
u32  overkill                                    +0x18
u8   schoolCount
    per school: u32 schoolMask, float damage, u32 damage      +0x1c / +0x34 / +0x3c
if (hitInfo & 0x60)    per school: u32 absorbed                 +0x44
if (hitInfo & 0x180)   per school: u32 resisted                 +0x4c
u8   victimState                                  +0x54
u32  attackerState                                +0x58   (the client never reads it)
u32  meleeSpellId                                 +0x5c
if (hitInfo & 0x2000)    u32 blocked               +0x60
if (hitInfo & 0x800000)   u32 rageGain             +0x64
if (hitInfo & 0x1)        debug tail: u32, 12 floats, u32
```

Which of `+0x14` / `+0x18` is the damage is settled by the tail of `FUN_00755630`: *"if the target
exists, the damage is 0 and the blocked amount is not, the victim state becomes 5"* - state 5 is
blocked, so `+0x14` is the damage and `+0x60` the blocked amount.

AzerothCore's `Unit::SendAttackStateUpdate` writes the same fields in the same order, which is
how the meanings are confirmed (`Full damage`, `Overkill`, `Sub damage count`, `School of sub
damage`, `Sub damage`, `Absorb`, `Resist`, `TargetState`, `Unknown attackerstate`, `Melee
spellid`, `blocked_amount`). One difference: its debug tail has **thirteen** floats and its own
comment says the tail "is not known to appear on retail servers"; the client reads twelve, and
the client wins.

### `hitInfo`

The names come from what the client does with each bit (`FUN_007512B0` builds the combat text
from them) and from AzerothCore's `enum HitInfo`:

| bit | meaning | what follows it |
|---|---|---|
| `0x00000001` | debug | the debug tail |
| `0x00000004` | off hand | - |
| `0x00000010` | miss (dodged, parried, blocked, missed) | - |
| `0x00000020` / `0x00000040` | full / partial absorb | the absorbed list |
| `0x00000080` / `0x00000100` | full / partial resist | the resisted list |
| `0x00000200` | critical hit | - |
| `0x00000400` / `0x00000800` / `0x00001000` | rolled dodge / parry / block | - |
| `0x00002000` | blocked | the blocked amount |
| `0x00010000` / `0x00020000` | glancing / crushing | - |
| `0x00800000` | rage gain | an extra amount |
| `0x01000000` | fake damage | - |

`victimState`: 1 hurt, 2 dodged, 3 parried, 4/5 blocked, 6 missed - the word the client shows
(`FUN_0074D4C0` / `FUN_0074D4F0`).

## Starting an attack

`Script_StartAttack` (`0x00523090`) reaches `CGUnit_C::Attack` (`FUN_0072C2B0`), which calls
**`CGUnit_C::MeleeAttack` (`FUN_0072BDB0`)** - that is where the client decides whether to swing
at all. It refuses (with its own message) when the target is dead, out of combat, in sanctuary,
facing the wrong way (`0x40000`/`0x20000`/`0x00020000`/`0x00010000` of the unit's flags) or out
of range, and it faces the target. Then the swing itself is a bare `CMSG_ATTACKSWING`.

We do the same shape of thing: the interim HUD checks what it can (reaction, sanctuary, PvP
flag, dead), turns the character to face the target (`PlayerController::faceToward`, which puts a
`MSG_MOVE_SET_FACING` out on the next frame) and sends `CMSG_ATTACKSWING`; the server's refusals
come back as the four `SMSG_ATTACKSWING_*` opcodes. The holding of the right mouse button is
vanilla auto-attack: `CMSG_ATTACKSTOP` on release.

## Animations

No packet carries an animation, so both sides animate a swinging unit from its own clock:

- the attack start zeroes the attacker's timer and every `SMSG_ATTACKERSTATEUPDATE` re-zeros it,
  so the unit swings when the server's next hit is due;
- the cadence is `UNIT_FIELD_BASEATTACKTIME` (ms; 2000 for a fresh character);
- the animation is the pair the unit's **model** carries, from AnimationData.dbc: 16 AttackUnarmed,
  17 Attack1H, 18 Attack2H, 19 Attack2HL, 46 AttackBow. The client picks by the equipped weapon,
  which we cannot read for another player yet (T-0078), so `M2Renderer::unitSwingAnimations`
  takes the best one the model has - 2H, else 1H, else unarmed. Kobold.m2, for instance, has
  Attack1H but no Attack2H, and playing 18 there would have fallen back to standing still.

## Not done

- `SMSG_CANCEL_COMBAT` (the target left combat, e.g. ran out of range) is not handled.
- Sheathing, ranged attacks and the off-hand swing (`hitInfo & 0x4`) are T-0076/T-0078.
- Spells are T-0126; they use `meleeSpellId` and much more of this packet.
- Nothing here has been compared against the original client yet.