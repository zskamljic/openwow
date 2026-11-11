# Click-to-move

The client walking our character somewhere by itself: to a corpse or an NPC that was right-clicked out of reach, to
a clicked place, after a unit (`/follow`). Read out of Wow.exe (build 12340, T-0339); symbol rows in
`re/symbols/functions.tsv` and `globals.tsv`. Code: `ow/app/click_to_move.hpp` (the state machine,
`ow::app::ClickToMove`), `Hud::walkTo` / `walkToPlace` / `rightClickAttack` / `clickToMove` / `arrived`
(`src/app/hud.cpp`).

## When it starts

The senders of a right-click take a `rangeCheck` argument: `CGPlayer_C_LootUnit` (`0x006DAD90`),
`CGPlayer_C_LootCorpse` (`0x006DAC40`), `CGPlayer_C_InteractNpc` (`0x006DDBB0`), the skinning cast (`0x006D6F40`).
`CGUnit_C_OnRightClick` (`0x00731260`) passes `0x00721F50`: we are alive, the active player, and the **`autoInteract`
cvar** (`0x00BD08F4`, registered in `0x0051D9B0`; default `0`, `1` for koKR) is on.

| Sender | In range | Out of range, `rangeCheck` set | Out of range otherwise (or the walk did not start) |
|---|---|---|---|
| loot a unit | `CMSG_LOOT` | click-to-move, action 6 | `CMSG_LOOT` anyway: the server decides |
| NPC | the NPC chooser | click-to-move, action 5 | error `0x2C9` `ERR_TOO_FAR_TO_INTERACT` |
| skin | the skinning spell | click-to-move, action 9 | the cast anyway |

`CGUnit_C_StartClickToMove` (`0x0072B4A0`, guid, action) then tests: the target is not us, we are the active
player, the object exists; action 0, 1, 5: it is a unit; action 6, 9: it is a corpse object or a unit with health
below 1; action 3 (follow) has its own errors; and we are alive. `CGUnit_C_ClickToMove` (`0x00727400`):

1. ends a walk already under way (silently);
2. `0x00715C70`: when the action moves and has a maximum distance and the target is that far or further (3D) -
   error `0x139` `ERR_AUTOFOLLOW_TOO_FAR`, nothing starts;
3. `0x0071B3B0`: the distance at which it will arrive, squared, into `0x00CA11E0`;
4. stores the state (below), turn rate pi, counter 0, flags 0;
5. a player who is not standing asks to stand (`CGPlayer_C_RequestStandState(0)`).

| Action | Arrives at |
|---|---|
| 3 follow | 3 yards (9.0 at `0x00ADAAA0`) |
| 4 a place | 0.5 yards (0.25 at `0x00ADAAAC`), times max(1, speed / 7) |
| 5 NPC | half its `UNIT_FIELD_COMBATREACH` + 2 |
| 6 loot, 10 | the melee range (`0x004F5F40`: max(5, both combat reaches + 4/3)) less 4/3; not a unit: 5 |
| 7 game object | `0x00CA11E8` (below: the previous walk's range) |
| 9 skin, 11 | 0.9 of the spell's maximum range (11: the ranged auto attack, `0x00BE5D84`) |

## A place, an attack, a game object (T-0372)

**A place (4).** `GameUI_OnWorldClick` (`0x00527360`) takes the world's clicks: the left button targets (or places
a ground spell); any other gives the point it hit (in the object's own space when that was a transport) to
`0x0072B6D0`, which, when we are alive, the active mover and `autoInteract` is on, starts action 4 with no guid. The
walk goes to that point and arrives within 0.5 yards times `max(1, speed / 7)` (the speed of the moment,
`CMovement_CurrentSpeed`), measured in the plane. It has no maximum distance and no object: on arrival it neither
turns nor acts.

**Turning (2).** `0x0072B660(facing)`, with the same tests as `0x0072B6D0`, starts action 2 with that facing
(`0x00CA11EC`). The update turns to the stored facing at the usual rates, never runs, and once turned ends
(`0x007272C0(0, 1)`), with no arrival.

**Attack (10, 11).** `CGUnit_C_OnRightClick`'s last branch (a unit we can attack, `0x00729A70`, whose
`CGUnit_C__MeleeAttack` test passes) calls `0x006E4950(guid, 0, autoInteract)`, then, when we are the active mover
and `0x0056C220()` is 0, `0x0072EE20(unit)`:

- `0x006E4950` starts the attack. **Only while mounted** (player `+0x9C0`, which `Script_IsMounted` reads and
  `NetClient_HandleDismount` clears) it tests the range: the melee range (`0x004F5F40`, or the ranged auto attack's
  range with `autoRangedCombat`), 3D; beyond it error `0x86` `ERR_OUT_OF_RANGE` unless the third argument (silent)
  is set, and no attack; within it `0x007412E0` (the dismount) first. On foot the swing goes out wherever the unit
  stands: the original sent `CMSG_ATTACKSWING` with the kobold about 40 yards away and the server answered
  `SMSG_ATTACKSTART` before its first step.
- `0x0072EE20`: strictly within `max(5, both combat reaches + 4/3)` (3D) it turns to the unit (`0x0072B660`).
  Otherwise, with `autoInteract`, it puts the unit's position on the floor under it (the collision query
  `0x00783A40`, flags `0x100111`, then the plane's height there) and starts action 10, or 11 when the unit is ours
  and `0x006D71E0` is set: the `autoRangedCombat` cvar (`0x00BD091C`) and a known spell with attribute bit
  `0x1000000` (`0x00BE5D84`, set in `SpellBook_AddSpell`; the auto shot or wand).
- The update walks action 10 to the stored place, not after the unit (it may wander off); 11 goes after the unit.
  10 arrives at the melee range less 4/3 (in the plane), 11 at 0.9 of the spell's range. On arrival the unit's
  guid goes to the attack slot and, once we stand, `0x006E4950(guid, 0, 0)` runs again: mounted and out of reach it
  now says `ERR_OUT_OF_RANGE`.

**Game objects (7).** A game object's use (`0x0070F680`, its vtable `+0x1C` decides): when that says error `0xF0`
`ERR_USE_TOO_FAR` and we are not on a taxi, `0x0072B730(player, range)` starts action 7 to the object and, after
the start, sets `0x00CA11E8` to range × 0.9. The start has already read `0x00CA11E8` for the arrival distance
(`0x0071B3B0` case 7), so each walk ends at the *previous* walk's range, and the first one of a session at 0 (the
global is in `.bss`): it never arrives and ends on a give-up test. Arrival calls `0x0070F680` again. Otherwise the
use goes out (`CMSG_GAMEOBJ_USE` through the vtable, then `CMSG_GAMEOBJ_REPORT_USE` `0x481`), or the error shows.

**Action 8** (`0x0072F040`, from `0x005278C0`) walks along a direction and never arrives; not read further.

## Follow

`Script_FollowUnit` (`0x005224C0`, FrameXML's `/follow` and the unit menu): the text goes through `0x00520190`
(a unit token, with `emptyIsTarget` set so `/follow` alone is the target; else a player's name, else any unit's).
No unit: error `0x13A` `ERR_UNIT_NOT_FOUND`, or `199` `ERR_GENERIC_NO_TARGET` when the text is empty or "target".
Then `CGUnit_C_StartClickToMove(guid, 3)`, whose follow case refuses with:

| Test | Error |
|---|---|
| `0x00729BD0`: a player, not us, its `UNIT_FIELD_CHARMEDBY` 0, the same FactionTemplate `FactionGroup` (+0xC; either template unknown passes), and not one we can attack | `0x13B` `ERR_INVALID_FOLLOW_TARGET` |
| our health below 1 | `0x87` `ERR_PLAYER_DEAD` |
| our `UNIT_FIELD_FLAGS & 0x40000` (stunned) | `0x1B2` `ERR_GENERIC_STUNNED` |
| our `UNIT_CHANNEL_SPELL` not 0 | `0x147` `ERR_TOOBUSYTOFOLLOW` |
| 30 yards or more (the table's 900) | `0x139` `ERR_AUTOFOLLOW_TOO_FAR` |

A follow that starts fires `AUTOFOLLOW_BEGIN` (event `0x165`) with the leader's name (`0x0072A000`);
`0x007272C0` fires `AUTOFOLLOW_END` (`0x166`) whenever action 3 ends. Within 3 yards the arrival
(`0x0072B3A0`'s default case) only stops the run (`ClickToMove_StopForward` `0x0071AEE0`): the follow goes on, still
turning to the leader. Standing, it runs again only once the leader is further than `max(1, speed / 7) × 4.5`
yards in 3D (`0x00A1E90C` = 1/7, `0x00A34CF0` = 4.5; the speed is the walk speed with `MovementFlags & 0x100`,
else the run speed), so it stands between 3 and 4.5 yards at the run speed. It ends at 30 yards (in the plane), when
the leader dies, takes a taxi or goes, or on our own movement. Not reimplemented: the drunk branches (`0x00B2FA30`
and `0x00A34CF4`/`F8`/`FC`).

**The name search** (`GameUI_ResolveUnitByTokenOrName` `0x00520190`; T-0371). `FollowUnit(text[, exact])` calls it
twice: players (`OBJECT_FIELD_TYPE` mask `0x10`, Tab filter mode 3), then any unit (`8`, mode 0), pushing `FLT_MAX`
(`0x009EA8FC`) as the best score so far and 0 for its arena flag. A text that is a unit token resolves as one
(the unit must have the type and pass the filter; a token naming nothing stops the search). Otherwise the visitor
`0x0051FFE0` runs over every visible object (`0x004D4B30`):

- the type mask, then for a unit `GameUI_TabFilter` (`0x00518E40`, mode in EAX): mode 3 is `CanAssist` and health
  of at least 1, mode 0 lets everything through;
- the score is the squared 3D distance from the player (`0x004F61D0`); the player itself scores 2.5e9
  (`0x00A02A3C`), so it matches only when nothing else does; a dead unit (its own dead test `vfunc +0x128`, the dead
  dynamic flag `0x20`, or stand state 7) adds 10000 (`0x00AC8A74`), so the living within 100 yards come first;
- the name (`vfunc +0xD8`; a player's "name-realm" when the text has a '-') is compared case-insensitively
  (`0x0076EA40`) over the text's length in characters, so a prefix matches, or over `0x7FFFFFFF` when `exact`;
- a strictly lower score replaces the best one.

Before the visitor, modes other than 1 and 2 walk the party (`0x0052BC50`) and, unless mode 5, the raid list
(`0x00BEB568`, count `0x00BEB608`) and name the members that are out of sight from the name cache. For FollowUnit
that changes nothing: the follow needs the object, so such a match gives the same `0x13A`.

**`CGUnit_C__CanAssist`** (`0x007293D0`, self in EDI, the unit in EBX, flag 0 here): no when the unit has
`UNIT_FIELD_FLAGS 0x02000000`; when it is immune to our kind (`0x100` if we have `0x8` player-controlled, else
`0x200`); when our reaction to it is below friendly (4), unless our creature type flags (cache record `+0x964`,
`+0xC`) have bit 26. An NPC (no `0x8`): yes unless we are player-controlled and it is neither PvP-flagged
(`UNIT_FIELD_BYTES_2` byte 1 bit 0) nor has creature type flag `0x1000` (`0x00715F90`) or `0x04000000`
(`0x00715DF0`). A player-controlled unit: no when its controlling player (`0x00718B70`: itself, else the player
behind `UNIT_FIELD_CHARMEDBY` or, when 0, `UNIT_FIELD_CREATEDBY`, one step further at most) has a `PLAYER_DUEL_TEAM`
and ours differs in arbiter or team (`+0x1008` is the player block); when it is free-for-all (bit 2) and we are not;
when we are in a sanctuary (bit 3) and it is PvP-flagged and not in one; else yes.

**Names.** The visitor only finds players whose names the client already has. The original has every visible
player's name because it draws names over players by default (`UnitNameFriendlyPlayerName` etc.); openwow draws
none yet (T-0373), so its first `FollowUnit("Name")` only sends `CMSG_NAME_QUERY` and fails with "Unknown unit.";
the next one finds the player.

openwow: `FollowUnit` (`movement_api.cpp`; the search is `ui::unitByName` and `ui::canAssist`) ->
`HudWorld::followUnit` -> `Hud::follow` / `startFollow` (the next frame) -> `ClickToMove` action 3; the events go
out through `GameWorld::takeFollowEvents`.

**Checked live** (2026-11-11, AzerothCore, recipe in docs/TESTING.md "Follow"): "You have no target.",
"Unknown unit." and "Target is too far away." on the error stripe; Owcastbar followed Owshield from 20.9 yards,
stood at 2.89 and showed "Following Owshield."; with the original client as the leader (driven by
`MoveForwardStart()`), it ran again at 4.52 and 4.54 yards and stood at 2.82 to 2.93. The other way round, the
original following openwow's Owcastbar (its `MSG_MOVE_*` in our capture): it started again with us 4.6 to 4.8
yards away (4.5 plus the relay's delay) and stopped 2.97 to 2.99 yards behind. Ours stops a little shorter: it
tests once a frame and these runs drew about 30 frames a second.

## The table and the state

`0x00ADAAB8`, 12 bytes per action 0..11 (`ow::app::kClickToMoveRules`); `0xD` is "none":

| Action | +0 moves | +4 max distance² | +8 stuck check | +9 never arrives |
|---|---|---|---|---|
| 0, 1, 2 (turn only) | 0 | 0 | 0 | 0 |
| 3 follow | 1 | 900 | 0 | 0 |
| 4 a place | 1 | 0 | 1 | 0 |
| 5 NPC, 6 loot, 7 game object, 9 skin, 10 attack | 1 | 6400 | 1 | 0 |
| 8 | 1 | 0 | 1 | 1 |
| 11 | 1 | 0 | 1 | 0 |

Globals: action `0x00CA11F4`, target guid `0x00CA11F8`, destination `0x00CA1264`, facing `0x00CA11EC`, our last
position `0x00CA1258`, last update (ms) `0x00CA11F0`, turn rate `0x00CA11DC`, arrive distance `0x00CA11E4`, stuck
counter `0x00CA11D4`, flags `0x00CA1200` (1: the move call in progress is click-to-move's own, 2: we have faced the
target, 4: the pitch is reached).

## Each frame

The player's update (`0x006DEB30`) calls `CGUnit_C_UpdateClickToMove` (`0x007317A0`) while an action is set
(`Unit_IsClickToMoving` `0x00721F90`); its arguments are the drunk fraction and the drunk sway, 0 when sober.

1. The target's position. No object, a unit with `UNIT_FIELD_FLAGS & 0x100000`, or a dead unit when the action is
   not 6 or 9: stop.
2. The distance, squared: in the plane, or 3D while swimming or flying (`MovementFlags & 0x2200000`). At the
   action's maximum or beyond: stop.
3. Once we have faced the target (flag 2), for actions other than 2, 3, 5, 8: when last frame's position was
   nearer the target (3D) than this frame's, the counter goes up; above 4: stop.
4. Turn toward `Math_AngleTo` (`0x004F5130`) by at most `fmod(rate × dt, 2π)` (`0x00731650`). Within 0.001 rad
   (of 0 or 2π) the turn is over and flag 2 is set. The first call that has to turn replaces the initial rate (pi)
   with 800°/s, or 1200°/s when the target is between 120° and 240° to our left - after the step size was
   computed, so the first step is still at pi a second.
5. While swimming or flying it also steers the pitch (`0x0072F1F0`); **not reimplemented**.
6. Moving (`MovementFlags & 3`), not turning, the action's stuck check set, and we moved less than 7.7e-6 yards²
   (`0x00ADAA74`) since the last frame: the counter goes up; above 4: stop.
7. Unless the action never arrives: distance² ≤ arrive² - arrival (below).
8. The counter is zeroed when neither 3 nor 6 counted this frame.
9. Not moving forward yet, alive and in control: start running forward (`0x0072ECF0`). It runs while it turns.

It walks in a straight line; there is no path finding, only the two give-up tests.

**Stopping** is `CGUnit_C_StopClickToMove` (`0x007272C0`, face, stopMoving): action back to `0xD`. Every move call
of ours that click-to-move did not make itself ends it: the start calls `0x0072E5D0` (forward/backward) and its
siblings, the mouse's set-facing `0x0072EA50`; so do a knockback (`0x0072D1B0`), a teleport (move event `0xC7` in
`0x007413F0`) and `NetClient_HandleCombat`.

**Arrival** (`0x0072B3A0`) puts the target's guid into the action's slot - NPC `0x00CA11A8` (actions 4, 5), skin
`0x00CA11B0` (9), game object `0x00CA11B8` (7), loot `0x00CA11C0` (6), attack `0x00CA11C8` (10, 11) - and stops
with both flags: we turn to the target and stop running. The slots are emptied by `0x0071B1E0`, which the move
event handler `0x007413F0` calls after a stop (`MSG_MOVE_STOP`, `STOP_STRAFE`, `0xE9`, `0xEB`) that leaves
`MovementFlags & 0xC010FF` clear: `CGPlayer_C_LootUnit(unit, 0)`, `CGPlayer_C_InteractNpc(unit, 0)`, the skinning
cast, each without the range check. The loot slot is looked up as a unit, so a walk to a corpse *object* ends in
nothing.

## What openwow does

- Loot (6), NPC (5) and skinning (9) right-clicks, with `autoInteract` on; without it the loot request goes out
  from where we stand, an NPC out of reach says `ERR_TOO_FAR_TO_INTERACT` and the skinning spell is cast anyway, as
  in the client.
- Our movement keys, a turn with the mouse, a knockback and a teleport end the walk.
- Follow (3), above.
- A right click on the ground (released without dragging the camera, and no unit under it) walks there (4).
- With `autoInteract` on, a right-click attack is the client's: the swing at once (mounted: only within reach, no
  dismount), then the turn (2) or the walk (10) and the swing again on arrival; the attack stays on. Without
  `autoInteract` the interim attack remains (it turns at once and walks after the unit, which the client does not).
- Not there: game objects (7), the ranged walk (11), action 8, the floor query under the unit (a unit on the
  ground stands on it already), the swim pitch, the drunk sway, the flying-mount takeoff at the end of
  `0x007317A0`.
- Checked live against AzerothCore (2026-11-11): a kobold's corpse 20.00 yards away, the walk, the stop 3.67 yards
  from it, `CMSG_LOOT`, LootFrame; and skinning (below). The loot walk is **not compared with the original client.**
- **The attack walk against the original** (2026-11-11, a `.npc add temp 12385` target dummy spawned at -9880 205,
  each client starting at -9895 220, 21.2 yards away; recipe in docs/TESTING.md "Click-to-move"): both swung at
  once (`SMSG_ATTACKSTART` before the first step) and stopped short of the expected 5.50 yards (both reaches + 4/3,
  less 4/3): the original at 5.47, openwow at 5.27, one frame of running further at our 30 frames a second. A place
  walk (5.86 yards, arrived) and a turn within reach were seen live in openwow only: the original's world clicks
  cannot be driven from Lua.

## Skinning

The dead-unit branch of `CGUnit_C_OnRightClick` (`0x00731260`), when the corpse cannot be looted and has
`UNIT_FIELD_FLAGS & 0x04000000`. Code: `Hud::rightClickSkin` / `skinUnit`, `ow::app::skinSpell` / `skinningValue`
/ `effectValue` (`spell_rules.hpp`), `ow::client::skinKind` / `skinningSkillNeeded` (`interact.hpp`).

1. **The spell**, `0x0053BCE0(target)`: for a player or a corpse object `0x00BE5D7C`; for a creature
   `g_skinSpells` `0x00BE5D6C[kind]`, the kind from the creature cache's type flags (`0x00715E50`): `0x100` -> 1,
   `0x200` -> 2, `0x8000` -> 3, else 0. `SpellBook_AddSpell` (`0x00542030`) fills them from each spell learned,
   by its **first** effect only: `0x5F` SKINNING -> `g_skinSpells[EffectMiscValue]`, `0x74` -> `0x00BE5D7C`;
   `0x0053FAD0` zeroes a slot when its spell is removed. In Spell.dbc: Skinning 8613, 8617, 8618, 10768, 32678,
   50305 (misc 0), Herb Gathering 32605 (1), Mining 32606 (2), Engineering 49383 (3), Remove Insignia 22027
   (`0x74`). No spell: nothing happens.
2. **A player's corpse** goes through the assist test `0x007293D0` (`CGUnit_C__CanAssist`; only a corpse we cannot assist goes on, T-0371) and then straight to the cast. Not
   reimplemented.
3. **The skill**, for a creature: the lowest value of the spell's first SKINNING effect (`0x008016C0`) against what
   the creature's level needs - below 11: 1; below 20: (level × 5 - 50) × 2; else level × 5. Lower: error `0xEF`
   `ERR_USE_LOCKED_WITH_SPELL_KNOWN_SI` ("Requires %s %d": the spell's name, the skill needed) and nothing else.
   The value (`0x007FF770`) is BasePoints + 1 + RealPointsPerLevel × level, where the level is
   `Spell_C_GetCasterSpellLevel` (`0x007FF070`): the player's vtable `+0x13C` (`0x006DC330`) divided by 5, less the
   spell's BaseLevel. `0x006DC330` is the player's value in the spell's SkillLineAbility skill line (`0x006DC2C0`:
   the slot's value with the permanent bonus, `0x0051A250`, plus the temporary one), capped at MaxLevel × 5 when the
   spell has one. The skinning spells have base points 0 and 5 points a level: 1 + 5 × (skill / 5). The spell
   modifiers `0x007FF770` applies last (ops 8, 3/12/23, 0/22, 2) and the replacement `0x006D4920` are not
   reimplemented.
4. **The cast**, `CGPlayer_C_SkinUnit` (`0x006D6F40`, target, rangeCheck, autoLoot): within the spell's maximum
   range (`0x00802C30`, 3D, 5 yards for all of them), or without the range check, `Spell_C_CastSpell` at the
   unit's guid (`0x0080DA40`); else click-to-move action 9, which arrives at 0.9 of that range (4.5 yards) and
   calls `SkinUnit(unit, 0, 0)`. With the autoLoot argument (the click, not the arrival) the player's auto-loot
   flag `+0x18E8` becomes this click's (`GameUI_AutoLootThisClick`), and a loot window already open is emptied
   (`LootFrame_TakeAll(0)`; that last part is not reimplemented).

Checked live against AzerothCore (2026-11-11, Owtwo with Skinning 75 and a Skinning Knife, a Mangy Wolf): looted
with auto-loot, then right-clicked again from 17.14 yards - `click-to-move ... (action 9) ... stopping 4.50 yards
from it`, `we cast 8613`, `casting Skinning (1500 ms)`, `loot window ...: 0 copper, 1 items`, taken by auto-loot.
Not checked: the "Requires Skinning" refusal, kinds 1 to 3. The recipe is in `docs/TESTING.md`.

## Before the right-click does anything

- **Dead**: with our `UNIT_FIELD_HEALTH` below 1 (a ghost has 1) `0x00731260` returns at once unless `0x006DD060`
  finds a unit: player `+0x1858 & 1`, the unit at `PLAYER_FARSIGHT`, and `0x004F7250` (it has `UNIT_FIELD_FLAGS &
  0x01000000` and its `UNIT_FIELD_CHARMEDBY`, or `CREATEDBY` when that is 0, is us). With `+0x1858 & 1` a click on
  anything but that unit skips to the end, an attack through `0x005D4620`. openwow: dead is nothing
  (`client::unitInteraction`); the possessed-unit exception is not reimplemented.
- `0x006D7AA0` (a vehicle seat test, player `+0x790`): not reimplemented.
- **Sitting**, before a loot: the player's vtable `+0x138` (`0x006D64E0`, our stand state at `+0x1920`) not 0 -
  with the `autoStand` cvar (`0x00BD08F8`, registered in `0x0051D9B0`, default `1`; read by `0x0071B090`)
  `CGPlayer_C_RequestStandState(0)`, without it error `0x8E` `ERR_LOOT_NOTSTANDING` and no loot. Reimplemented
  (`Hud::rightClickInteract`); not checked live.

## The moving tests around loot

- `CGPlayer_C_LootUnit` / `LootCorpse` send nothing while `MovementFlags & 0xC010FF` (moving, strafing, turning,
  pitching, falling, ascending, descending).
- `CGPlayer_C_HandleLootResponse` (`0x006D53B0`) closes the window it just filled when `MovementFlags & 0xC000FF`
  (the same without falling).
- The start calls for forward/backward (`0x0072E5D0`, move events 0/1), `0x0072E680` (3/4), `0x0072E730` (6/7),
  `0x0072E900` (0xE/0xF), the jump `0x0072E9B0` (0x10) and the pitch `0x0072EAD0` close the loot window while we
  loot (`LootFrame_Close(1, 1, 0)`); set-facing `0x0072EA50` (0x13) does not.

## The "loot delay" is the time of death

`CGUnit_C_CanBeLooted` (`0x00717B60`) tests `+0xAC0 == 0 || now - (+0xAC0) >= 0`. `+0xAC0` is when the client saw
the unit die: `0x0073BBD0` (a death animation starts: ids 1, 0x83, 0x1D4) and `0x007402B0` set it to now when it is
0, `0x0073FCC0` (a unit created dead) to its time argument; the constructor and `0x0073D530` (alive again) zero it.
The test holds from the moment of death, so there is no delay to wait out.
