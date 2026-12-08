# Melee combat

How a melee fight is started and what the server says about it, as of build 12340 (3.3.5a).
Everything here was read out of `Wow.exe` itself, and cross-checked against AzerothCore's writers
where the client and the server disagree the client wins (§10 of AGENTS.md).

Our code: `src/net/combat.{hpp,cpp}` (packets), `src/client` (attack state), `src/app`
(the interim HUD's right-button attack and the damage text).

## The packets

**The guids in these packets are not all the same kind** - `CMSG_ATTACKSWING` and `SMSG_ATTACKSTART`
carry *full u64s* while `SMSG_ATTACKSTOP` and `SMSG_ATTACKERSTATEUPDATE` carry *packed* ones. All of it
was read out of the client and then confirmed against a live capture; getting it wrong is not a small
mistake, it makes the server throw `ByteBufferException` (for the request) or produce garbage guids
(for the answers).

| opcode | direction | payload |
|---|---|---|
| `0x141` `CMSG_ATTACKSWING` | C>S | **u64** target guid. Nothing else. |
| `0x142` `CMSG_ATTACKSTOP` | C>S | nothing at all |
| `0x143` `SMSG_ATTACKSTART` | S>C | **u64** attacker, **u64** target (16 bytes) |
| `0x144` `SMSG_ATTACKSTOP` | S>C | packed attacker, packed target, u32 nowDead (13 bytes for a wolf and a player) |
| `0x145` `SMSG_ATTACKSWING_NOTINRANGE` | S>C | none |
| `0x146` `SMSG_ATTACKSWING_BADFACING` | S>C | none |
| `0x148` `SMSG_ATTACKSWING_DEADTARGET` | S>C | none; the client calls the combat off (0x00756800 -> 0x006E1660) |
| `0x149` `SMSG_ATTACKSWING_CANT_ATTACK` | S>C | none; the same. (Listed here as 0x147 until T-0432: 0x147 is SMSG_INSTANCE_LOCK_WARNING_QUERY, which the client's combat handler does not take) |
| `0x14A` `SMSG_ATTACKERSTATEUPDATE` | S>C | packed attacker, packed target, then see below |
| `0x14E` `SMSG_CANCEL_COMBAT` | S>C | none: the server ended *our* combat (see below) |

One handler serves all of them: **`FUN_00756800`**, whose assert strings name the file
(`.\\UnitCombat_C.cpp`). It switches on the opcode:

```
0x143: FUN_0047B400  (read a full u64 guid)   x2 -> attacker, target
       unit->[0xA28] = 0; FUN_00754FF0(target)      // set target
0x144: CDataStore_ReadPackedGuid  x2             -> attacker, target
       FUN_0047B3C0 (GetUInt32) -> attacker type; FUN_00756770(target, type)
0x145: FUN_006CEE70(1)          // "out of range"
0x146: FUN_006CEE70(2)          // "wrong facing"
0x148, 0x149: FUN_006E1660()    // one case for both: dead target / cannot attack
0x14A: FUN_007161C0(); FUN_00755630(packet); ... FUN_007512B0(&parsed)
```

`FUN_0047B400` reads eight bytes into a two-dword guid (disassembly: `MOV EAX,[ECX+EDX]; MOV ECX,
[ECX+EDX+4]`), which is what makes 0x143 and 0x144 different.

`unit->[0xA28] = 0` on the attack start is the important line: it is the attacker's swing timer,
reset to zero, which is why a unit that starts attacking swings **at once** and not one attack
time later. No animation arrives in any packet - the unit animates itself from that timer (see
"Animations" below).

`CMSG_ATTACKSWING` is built by **`FUN_006E2610`** (`Player_C.cpp:0x2e10`, reached from the auto-attack
path, not from `StartAttack`): `PutUInt32(0x141)` then **`CDataStore::PutUInt64(target)`**, then
`ClientServices::SendPacket`. AzerothCore reads it with `recvData >> guid` on an `ObjectGuid`, which
is the unpacked form as well - a packed guid there is the `ByteBufferException` above.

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

Out of reach is not a refusal of the target but of the moment, so `PlayerController::setCombatTarget`
makes the character face the target and walk to it while it is further away than the melee reach
(`kMeleeReach`, 4.5 yards - the server's own is `ATTACK_DISTANCE`, 5.0, `ObjectDefines.h:25`), and
the HUD only asks for swings inside 6 yards. Approaching from far away is what the client does when
you attack something across a field, and it is why a swing is not rejected in a loop.

## Measured against a live server (2026-10-17)

AzerothCore 3.3.5, `openwow --login owtest:owtest --char Owtwo --attack-after 2`, and
`owtool pkt dump <capture> --hex`:

```
C>S 0x141 CMSG_ATTACKSWING            8 bytes    -> the u64 guid, nothing else
S>C 0x145 SMSG_ATTACKSWING_NOTINRANGE 0 bytes    -> we were still walking to it
S>C 0x143 SMSG_ATTACKSTART            16 bytes   -> u64 attacker + u64 target
S>C 0x14A SMSG_ATTACKERSTATEUPDATE    43 bytes   -> damage 5-8, every ~2.0 s
S>C 0x144 SMSG_ATTACKSTOP             13 bytes   -> packed attacker + packed target + u32
```

The 43-byte state update decodes as: `u32 hitInfo` (`0x10` swing, `0x02` affects victim), a 6-byte
packed guid for the wolf and a 3-byte one for us, `u32 damage`, `u32 overkill`, `u8 schoolCount`,
`u8 victimState`, `u32 attackerState`, `u32 meleeSpellId`, and one `u32 rageGain` because
`hitInfo & 0x800000`.

`pinfo Owtwo` on the server agrees: the character went from level 1 (310/400 xp) to level 2
(420/900 xp) to level 3 (516/1400 xp) over three runs, so the kills really are kills.

What the run *also* showed, and the three wire bugs it found on the way:

1. `CMSG_ATTACKSWING` with a packed guid - the server threw `ByteBufferException` on opcode 321 for
   every swing. It wants the full u64 (`FUN_006E2610`, see above).
2. `SMSG_ATTACKSTART` read as packed - the payload is 16 bytes, so a packed reading consumed the
   wrong number of bytes and left `trailing bytes after attack start`; the fight never started.
3. `SMSG_ATTACKSTOP` read as a full u64 after (2) - it is 13 bytes, so it really is packed. The
   two packets are genuinely different, which is easy to get wrong in both directions.

And one thing that is *not* a wire bug: our faction reaction is more permissive than the
server's (T-0122), so `--attack-after` picks a rabbit or a turkey that looks hostile here and is
refused there. The client behaves the same way - it also sends the swing and is refused - so the
HUD does what a player does: shows the refusal and moves on to the next one.

## Animations

Every `SMSG_ATTACKERSTATEUPDATE` is a swing (T-0631): `NetClient_HandleCombat` 0x00756800 plays it on the attacker
in the packet's frame (live, 2026-12-08: the original's whole-model Attack1H starts in the same tick as each packet,
misses included; Ready1H when the attack starts and when each swing ends). The cadence is the server's. openwow:
`Session::takeMeleeSwings`, played for the animation's length by `PlayerController::swing` (ours, from the next
frame) and `ObjectPresenter::startSwings` (others). A packet while a swing still plays does not start its swing:
the playing one goes on at twice the speed and the new one waits for its end (`CGUnit_C_PlayAnimation` 0x007387AF).
Between swings a unit with an attack target stands in its weapon's ready stance (docs/re/unit-animation.md "The
ready stance"). Not explained yet: some of the original's swings end 1.33-1.59 s after their start, where the
sequences are 1000 ms long (live, 2026-12-08).

- the animation follows the **equipped weapon** (`FUN_00755130` 0x00755130, called by the
  SMSG_ATTACKERSTATEUPDATE handler `NetClient_HandleCombat` 0x00756800). It reads the visible-item
  struct through the unit vtable's +0x12C (`Player_GetVisibleItem` 0x006E04D0): byte 0 is the item
  class, byte 1 the subclass (`VisibleItem_Class` 0x00758D30, `VisibleItem_Subclass` 0x00758D80,
  which prefer the item-cache record's +4/+8 and fall back to Item.dbc's). For the main hand
  (hitInfo & 0x4 clear), an empty hand or a non-weapon plays 16 AttackUnarmed; item class 2 plays
  17 Attack1H for subclasses 0/4/7/11/14, 18 Attack2H for 1/5/8/12 while the other hand is empty
  (17 if anything is in it), 19 Attack2HL for 6/10/17/20, and 85 Attack1HPierce for 15 (dagger).
  hitInfo & 0x4 selects the off hand: no weapon plays 117 AttackUnarmedOff, a dagger 88
  AttackOffPierce, another weapon 87 AttackOff. The client skips the animation when hitInfo has
  0x40000 or the state's meleeSpellId (+0x5C) is nonzero, or the attacker's health is not above 0; so does openwow.
- `M2Renderer::unitSwingAnimations(id, equipment)` and `world::meleeSwingAnimations` implement that
  choice, with the model's closest available swing as a fallback (Kobold.m2 has Attack1H but no
  Attack2H, so playing 18 there would have fallen back to standing still). Creatures, which have no
  visible items, keep the old model-only pick: 2H, else 1H, else unarmed (46 AttackBow is ranged).

## SMSG_CANCEL_COMBAT

An empty packet. AzerothCore sends it from `Unit::CombatStop` (after its own `SMSG_ATTACKSTOP` when the
player was swinging), from some auras and when an attacker loses its target. The client has its own
handler, `0x006E2210` (registered by `0x006E83B0`): it ignores the payload, looks up the **active
player** and calls `0x006E1660` on it, which

1. if the player still has an attack target (`unit+0xA20/0xA24`, test `0x0071AF90`) or a swing
   timer (`unit+0xA28`), sends `CMSG_ATTACKSTOP` itself (`0x007559E0`, which also sets `unit+0xA2C`,
   "stop asked for") and cancels the pending on-next-swing spells (`0x00806480`: Attributes `0x404`);
2. clears the auto-repeat spell (Auto Shot, Shoot) and some per-player flags, and fires the
   tutorial/UI events for leaving combat.

The target itself is cleared by the `SMSG_ATTACKSTOP` that answers. `Session::onCancelCombat` does
step 1's attack stop; we have no on-next-swing or auto-repeat spells yet.

## Not done

- Sheathing and ranged attacks are T-0076; the client also suppresses a melee animation for
  hitInfo & 0x40000 and for a nonzero meleeSpellId, which our swing clock does not track yet.
- Spells are T-0126; they use `meleeSpellId` and much more of this packet.
- Our own death is T-0075: the HUD already says "Dead", but the character keeps playing.
- Nothing here has been compared against the **original client** running against the same server yet
  (only against AzerothCore, and the layouts read out of the binary).

## Threat, AI reactions and emotes

The client handlers for these packets were read directly from build 12340. Threat updates share
`NetClient_HandleThreatUpdate` (`0x00741C90` -> `0x007417A0`); the other handler addresses are
listed in the symbol table. Packed GUIDs are used for threat lists, while AI reactions and emotes
carry full GUIDs.

| opcode | packet | payload |
|---|---|---|
| `0x482` | `SMSG_HIGHEST_THREAT_UPDATE` | packed unit, packed new highest-threat victim, u32 count, then count (packed victim, u32 threat) pairs |
| `0x483` | `SMSG_THREAT_UPDATE` | packed unit, u32 count, then count (packed victim, u32 threat) pairs |
| `0x484` | `SMSG_THREAT_REMOVE` | packed unit, packed victim |
| `0x485` | `SMSG_THREAT_CLEAR` | packed unit |
| `0x13C` | `SMSG_AI_REACTION` | full u64 unit, u32 reaction (2 is hostile) |
| `0x103` | `SMSG_EMOTE` | u32 Emotes.dbc id, full u64 unit |

`Session::threatState().lists` holds each unit's current victims and threat values. Only
`SMSG_HIGHEST_THREAT_UPDATE` sets the highest-threat victim (the unit's `+0xFD8` in `0x007417A0`); a plain update
keeps it even when another victim's threat is now larger, and removing that victim zeroes it (`0x00737750`)
without picking the next one. Clear and remove update that state. Like the original handlers, Session drops these
updates when the referenced unit is not in the object manager.

**AI reactions are sound only** (`NetClient_HandleAiReaction` @ `0x00716B10`): reaction 0 calls the unit's vtable
`+0x118` with (8, 0), which is a unit sound in both classes (`CGUnit_C` vtable `0x00A34D90` → `0x00747310`,
`CGPlayer_C` vtable `0x00A326C8` → `0x007631A0`; each rolls a chance per sound kind first); reaction 2 plays the
creature's aggro sound (`0x007474B0(0)`, CreatureSoundData); other values do nothing. Without audio Session only logs
them (T-0301).

**Emotes play the emote's animation once** (T-0301, `app::emoteAnimation`, `ObjectPresenter::startEmotes`).
`NetClient_HandleEmote` @ `0x006CFE70` finds the unit and goes on only when it is not asleep (stand state 3, unit
fields `+0x110`) and not swimming (CMovement `+0x44` & `0x200000`); then `0x0073AB90` on the unit takes the Emotes.dbc
row's AnimId (row `+8`) and plays it (`0x007385C0(anim, 0)`) unless:
- the id is outside AnimationData's rows (`0..0x1F9`) or the unit is already playing it (`0x00717260`);
- the unit channels (`UNIT_CHANNEL_SPELL` ≠ 0) or has `CGUnit_C+0xA38 & 0x400` (not identified; we skip this check);
- it is fighting (`0x0071AFB0`: `UNIT_FIELD_FLAGS & 0x800` or an attack target, `+0xA20`) and the animation is
  not LiftOff or Land (192, 200).

Moving, a swing or a spell's animation ends the one-shot (for us, the controller plays it in the spell animation's
place). A model that lacks the animation plays none (ours would stand in its place and never finish). Checked live
with AzerothCore's `.debug anim 2` (it sends SMSG_EMOTE for the selection, or for you): our character and Falkhaan
Isenstrider bowed and stood up again.
