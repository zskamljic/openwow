# Targeting: the target, Tab, reactions and unit names

How the original client picks and keeps a target, and how openwow reproduces it
(`ow/app/targeting.hpp`, the interim HUD `src/app/hud.{hpp,cpp}`, T-0122). Addresses are Wow.exe 12340;
the symbol DB has every function and global named here.

## The target

The target lives in GameUI: `g_targetGuid` `0x00BD07B0`, the previous one in `g_lastTargetGuid` `0x00BD07B8`.
`GameUI_SetTarget` `0x00524BF0` changes it (refused while Lua is tainted; 0 clears via `GameUI_ClearTarget`
`0x005241B0`) and tells the server with **`CMSG_SET_SELECTION` (0x13D) `{u64 guid}`** (0 when cleared).
It also fills `g_lastEnemy` `0x00BD07C0` and `g_lastFriend` `0x00BD07C8` from the *new* target: `FUN_00729A70`
(hostility, which ends in `CGUnit_C__CanAttack` `0x00729740`) first, else `CGUnit_C__CanAssist` `0x007293D0`.
AzerothCore answers by setting our own `UNIT_FIELD_TARGET`, which is how a test sees that the server took it
(the HUD logs it at debug level: `hud: the server has our target as ...`).

A target that leaves the object manager (out of range, destroyed) is dropped; a dead one is kept.

## Tab: `TargetNearestEnemy`

`Script_TargetNearestEnemy` `0x00525AD0` → `GameUI_TabTarget(reverse, mode = 1)` `0x00524FC0`
(`TargetNearest` is mode 0, the friend/player variants 2..6; `GameUI_TabFilter` `0x00518E40`).

The Lua globals use exactly this cycle, with no key event (T-0532): `TargetNearest` `0x00525A90`,
`TargetNearestEnemy` `0x00525AD0`, `TargetNearestEnemyPlayer` `0x00525B10`, `TargetNearestFriend`
`0x00525B50`, `TargetNearestFriendPlayer` `0x00525B90`, `TargetNearestPartyMember` `0x00525BD0` and
`TargetNearestRaidMember` `0x00525C00` read their optional `reverse` with `FUN_00815500` `0x00815500`
(nil/table/function false, boolean as-is, number truncated non-zero, string by `xmlTrue`) and call
`GameUI_TabTarget(reverse, mode)`, `mode` being 0..6 in that order. `Script_TargetUnit` `0x00525A30`
reads its optional `exact` the same way. The mode's filter (`GameUI_TabFilter`, mode in `EAX`):

| mode | meaning |
|---|---|
| 0 | any unit (no filter) |
| 1 | `CanAttack`, not dead/dynamic flag `0x20`/stand state 7 — the Tab key |
| 2 | mode 1 and `OBJECT_FIELD_TYPE`'s player bit `0x10` |
| 3 | `CanAssist(unit, 0)` and health ≥ 1 |
| 4 | mode 3 and the player bit |
| 5 | self or one of the four party slots (`0x0052C680`) |
| 6 | party or raid (`0x00512A00`); openwow has no separate raid table |

All but party/raid clear the running macro's bit `0x20` after the call. Since `GameUI_TabTarget` itself
refuses tainted calls (`Script_SignalBlockedAction` with kind 0), these entries join the protected list in
`src/ui/src/lua_helpers.hpp`. `TargetLastTarget` `0x00525D70`, `TargetLastEnemy` `0x00525DF0` and
`TargetLastFriend` `0x00525E50` read the previous-target slots below; the last two only retarget a unit
that is still known.

**Candidates** (`GameUI_TabCollectCandidate` `0x00524440`, an object-manager visitor), measured from the active
mover (the player, or its vehicle):

- `distSq` = squared **3D** distance;
- the relative angle = `fmod(angleTo(mover, unit) - facing + 2π, 2π)`; within **±π/6** (`0x00A02D20`) of 0
  the unit is *in front* and in reach up to **41 yards** (1681 at `0x009FE7F8`), otherwise up to
  **10 yards** (100 at `0x009FE7FC`);
- `angleTo` (`Math_AngleTo` `0x004F5130`) is `atan2` in the horizontal plane, except that a unit straight
  above or below (|dx| < 2⁻²²) is a quarter turn (π/2, or 3π/2 when dy < 0) — so it is never "in front".
- also skipped: units whose model is hidden (`model+0x25`) and a lookup at `0x0065C290` with flag 1
  (not reproduced; unknown).

**Order** (qsort comparator `0x005131D0`): in-front units first, then by `distSq`.

**The cycle** (`0x00524FC0`): state is the sorted list `g_tabList` `0x00BD0C04` (16-byte entries
`{guid, distSq, inFront}`), its index `0x00BD08C8`, when it was built `0x00BD08CC`, the last press
`0x00BD08D0` and the mode `0x00BD08D4`.

1. The list is rebuilt (index 0) when there is none, **3 s** have passed since the last press, or the mode changed.
2. Otherwise, if the current target is the listed one, a press steps forward (Shift: back). Stepping past the
   end wraps to 0, and when the list is **≥ 1 s** old it is rebuilt instead (so standing still and tabbing
   round keeps one order, but a full turn after moving looks again). A target picked some other way leaves the
   index alone.
3. From the index on, the first entry that still passes the filter becomes the target.

**The enemy filter** (mode 1): `CGUnit_C::CanAttack(player, unit)` `0x00729740`, not dead (vfunc `+0x128`:
`CGUnit_C_IsDead` `0x00716490`, signed health ≤ 0; `CGPlayer_C_IsDead` `0x006DAC10` also a ghost), not
`UNIT_DYNAMIC_FLAGS & 0x20`, and vfunc `+0x138 != 7` (unknown). CanAttack rejects target `UNIT_FIELD_FLAGS`
`0x2 | 0x80 | 0x10000 | 0x100000 | 0x2000000`, and then:

- NPC vs player: not when the target is in a sanctuary (`UNIT_FIELD_BYTES_2` byte 1 `0x8`), otherwise when the
  player is **not friendly** to it (`IsFriendlyTo` `0x00514050`: reaction ≥ 4) — neutral units can be attacked;
- player vs player: PvP (`BYTES_2` byte 1 `0x1`), FFA (`0x4`) and duel/group rules.

openwow's `app::canAttack` (T-0379) asks the same question from either unit, so name colours and
`UnitCanAttack` work when the *other* unit is the attacker. In the client's order it rejects target
`NoAttack` flags and both immunity pairs, then: neither unit player-controlled ⇒ hostile from either
side; one player-controlled ⇒ sanctuary and `!IsFriendlyTo`; both ⇒ friendly refusal, the shared duel
arbiter/team, FFA (`0x4`), the duel flag (`0x2`) and sanctuary (`0x8`). The self's `PLAYER_FLAGS`
bit 19 (`0x80000`) and a ghost target (`0x10`) also refuse. Group/arena walks and the +0xf5c
vehicle restriction are still unmodelled (the state is not kept yet).

Note on the unit descriptors in these functions: `obj+0xD0` points at update field **6** (the first unit
field), so `+0xD4` is `UNIT_FIELD_FLAGS` (0x3B), `+0xC4` `UNIT_FIELD_FACTIONTEMPLATE`, `+0x124`
`UNIT_DYNAMIC_FLAGS`, `+0x1D1` byte 1 of `UNIT_FIELD_BYTES_2`.

## Reactions

`CGUnit_C::UnitReaction(this, other)` `0x007251C0` returns 0..7 (Lua's `UnitReaction` adds one): self is 4;
player-controlled pairs go through duel/group/FFA rules; everything else is
`CGUnit_C_ReactionByTemplate(this template, other)` `0x0071F770`, which for the active player first consults
forced reactions (`SMSG_SET_FORCED_REACTIONS`, `0x005D15D0`, looked up by `0x005D06A0`) and reputation
standings, and otherwise the template test `FactionTemplate_Reaction(a, b)` `0x00715440`:

1. `a.enemyGroup & b.factionGroup`, or `b.faction` in `a.enemies[4]` → **1** (hostile);
2. `a.friendGroup & b.factionGroup`, `b.faction` in `a.friends[4]`, `b.friendGroup & a.factionGroup`, or
   `a.faction` in `b.friends[4]` → **4** (friendly);
3. else **1** if `a.flags & 0x1000`, otherwise **3** (neutral). The lists stop at the first 0.

An unknown template is neutral (3). The record offsets are in `db::schema::FactionTemplate`.

**Direction matters.** The caller is the viewer: CanAttack asks the *player's* reaction to the target. A
kobold (template 25: group 8 "monsters", no enemies) is neutral to everyone by its own side, but hostile from a
human player's side (template 1, enemy groups 4|8) — and red in the client. openwow asks
`reaction(player template, unit template)` for template rules. For the active player's reaction it first looks
up the target template's Faction.dbc id and applies the server's forced reaction for that id, matching the
client's table at `0x00C23494`. `0x005D06A0` scans that table; `0x0071F770` and the player branch of
`0x007251C0` use it when a reaction involves the local player. This path feeds HUD nameplate colours and the
attackability check. T-0466 adds the reputation part: `Factions::reactionFromPlayer` returns unfriendly while at
war and friendly otherwise for a faction with a reputation index, and `Factions::reactionToPlayer` returns the
viewer faction's rank through `Session::reputationRank`; both still let a forced reaction win. T-0379 adds the
two-player branch of `CGUnit_C::UnitReaction`: opposing sides of one duel are hostile, one side or the same
team friendly, and two FFA units hostile. T-0497 adds the group walk: when the controller the local player
sees through is ours and the other controller is in the party, or the reverse, `0x00725322` calls
`ReactionByTemplate` on the two templates and skips the FFA result. Its forced-reaction/rank half
(our `Factions::reactionToPlayer`) only applies when the unit passed as `other` is controlled by the local
player; an ordinary party member gets the plain template reaction; `Session::isGroupMember`
walks CHARMEDBY/CREATEDBY (0x0052D310, 0x005726F0). The arena walk (0x00725322's other branch, which needs
arena teams) and the +0xf5c vehicle restriction remain unimplemented. The packet layouts and state are in
[login-state.md](../protocol/login-state.md).

## Unit names

The in-world name CVars are registered in `0x007E6150`. Defaults: `UnitNameOwn 0`, `UnitNameNPC 0`, the
player and pet names (`UnitNamePlayerGuild`, `...PVPTitle`, `...EnemyPlayerName`, `...EnemyPetName`,
`...FriendlyPlayerName`, `...FriendlyPetName`) 1, guardians/totems/non-combat creatures 0. So by default the
client names other players, not NPCs and not us; the targeted unit is named too (the one under the mouse is not).
Which units, the text, colours and sizes: [unit-names.md](unit-names.md).

Names come from the DBCache queries: `CMSG_NAME_QUERY {u64 guid}` for players and
`CMSG_CREATURE_QUERY {u32 entry, u64 guid}` for creatures; layouts in docs/protocol/world.md. openwow caches
them per session (`ow::client::Session::playerName` / `creatureName`; asked once, answered later).

## What the interim HUD approximates

- **Picking** is a ray against the unit's model box for its *current animation* (the M2 sequence bounds; the
  header's 0xA0 box covers every animation and is far too big for a person). Terrain and WMOs don't occlude it.
  The client's own pick (CGWorldFrame) is not reversed.
- **The selection circle** is an outline as wide as that box; the client draws a projected decal.
- Name plates hang 0.4 yards over the box top, within 100 yards. The client's name position and distance
  come from the model and CVars not reversed here.
- Colours: FrameXML's `PowerBarColor` for power; reaction colours red / orange / yellow / green, friendly
  players blue.
