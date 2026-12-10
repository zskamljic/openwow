# Names over units (PlayerName.cpp)

T-0373. The names the client writes over units in the world: which units get one, the text, its colour, size and
place, and when the names are asked of the server. Reimplemented in `ow::ui` (`unit_names.hpp`: the rules) and
`ow::app::Hud::drawUnitNames` (the drawing, FrameXML mode only; `--interim-hud` keeps its own simpler names).

## The UnitName* CVars

`CVar_RegisterUnitNames` (`0x007E6150`) registers 13 CVars; each callback (`0x007E60E0`) sets or clears its bit in
`g_unitNameMask` (`0x00D380A0`) and marks every name entry for a rebuild.

| CVar | bit | default |
|---|---|---|
| UnitNameOwn | 0x1 | 0 |
| UnitNameNPC | 0x2 | 0 |
| UnitNamePlayerGuild | 0x4 | 1 |
| UnitNamePlayerPVPTitle | 0x8 | 1 |
| UnitNameEnemyPlayerName | 0x10 | 1 |
| UnitNameEnemyPetName | 0x20 | 1 |
| UnitNameEnemyTotemName | 0x40 | 0 |
| UnitNameFriendlyPlayerName | 0x80 | 1 |
| UnitNameFriendlyPetName | 0x100 | 1 |
| UnitNameFriendlyTotemName | 0x200 | 0 |
| UnitNameNonCombatCreatureName | 0x400 | 0 |
| UnitNameEnemyGuardianName | 0x1000 | 0 |
| UnitNameFriendlyGuardianName | 0x2000 | 0 (never tested) |

## Who gets a name: CGUnit_C vtable +0xD0 (`0x00729C70`)

`me` is the active player; the unit's owner is its UNIT_FIELD_CHARMEDBY, else its UNIT_FIELD_CREATEDBY. "Creeping" is
UNIT_FIELD_BYTES_1 byte 2 bit 0x2.

1. Not selectable (`0x0071A390`: UNIT_FIELD_FLAGS 0x2000000, unless it is the pet we created) -> none. While the UI
   shows (`0x00AC80A8`), a unit with a nameplate (+0xC38) has none.
2. Ourselves (or the unit we move, `CGUnit_C_ShowsName @ 0x0071FFC0`) -> bit 0x1. The target (`g_targetGuid`) -> always. The unit under
   the mouse is **not** special.
3. A player: `me` friend of it (`0x00729B30`: not the same, neither charmed, the same FactionTemplate group or one
   unknown, and `me` cannot attack it) -> 0x80; else 0x10 and not creeping.
4. No owner, or an owner that is not a player: creeping and attackable -> none; a critter (creature type 8) or
   non-combat pet (12) -> 0x400; else 0x2.
5. Owned by a player: attackable and creeping -> none; created (not summoned) with UNIT_FIELD_FLAGS 0x200, a critter
   or a non-combat pet -> 0x400; a totem (11) -> 0x40 if attackable, else 0x200; CREATEDBY with no CHARMEDBY and no
   SUMMONEDBY (`0x0071B600`) -> 0x1000 friend or foe; `me` friend of it -> 0x100; a charmer that controls it (its
   +0x790 is this unit; openwow reads the charmer's UNIT_FIELD_CHARM) and is `me` or `me`'s friend -> 0x100; else 0x20.

Creature type (`0x0071F300`): the shapeshift form's (SpellShapeshiftForm.dbc byte 80, from UNIT_FIELD_BYTES_2 byte 3)
when above 0, else the creature cache record's, else the race's (ChrRaces.dbc).

## The text: vtable +0xCC (`0x006E6FA0` -> `0x0072D4F0`)

`prefixes + name[ + "\n" + PVP_MEDAL<n>] + lines`, the lines count kept for the placement:

- Prefixes (CGPlayer_C vtable +0x108..+0x114; units have empty ones): CHAT_FLAG_AFK (PLAYER_FLAGS 0x2, or us while the
  client's AFK flag `0x00BCEFEC` is up), CHAT_FLAG_DND (0x4), CHAT_FLAG_GM (0x8 without 0x8000), `<Dev>` (0x8000).
- The name (`0x0072A290`): CGUnit_C_GetDisplayName, UNKNOWNOBJECT while the cache has none. With bit 0x8 and a
  PLAYER_CHOSEN_TITLE: the CharTitles row whose mask id (byte 144) is that (`0x00719900`), its format (byte 8; the
  female one at byte 76 for gender 1 unless empty; enUS 3.3.5a repeats the male text in every row) filled with the
  name; no such row gives an **empty** name. A PvP medal (PLAYER_BYTES_3 byte 2) adds a line.
- A player with bit 0x4: `\n<Guild>` from the guild cache (PLAYER_GUILDID, `0x006DB6A0`). FOREIGN_SERVER_LABEL after a
  name with a realm part.
- A creature: `\n<subname>` from its cache record when UNIT_FIELD_PETNUMBER is 0; then `\n<...>` from `0x0061E830`
  for an owned unit: UNIT_CREATED_BY_SPELL's SUMMON (28) effect's SummonProperties Title (0: no line; -1 or no
  effect: UNITNAME_SUMMON_TITLE1 for a beast, 3 otherwise), filled with the owner's name (its owner's, if it has one).
- With UNIT_FIELD_FLAGS_2 (+0xF42) 0x80 an aura 0x117 (clone caster) names the caster instead (not done).

## The colour: vtable +0x78 (`0x00718AC0` -> `0x00521BF0` with its name flag 1)

The swing target (+0xA30 bit 0x10, set by `0x0073DAB0` while we auto-attack a target we may attack) is
`0x00ADAA98`: red with a green byte that ramps 0..128 and back every 500 ms. Otherwise, with `me` the unit we see
through:

| unit | colour (r, g, b) |
|---|---|
| NPC, health <= 0 or dynamic flag 0x20 | 7F 7F 7F |
| NPC | by unit.UnitReaction(me): FF0000 hated/hostile, FF8000 unfriendly, FFFF00 neutral, 00FF00 friendly+ |
| player-controlled, it can attack me and I it | FF0000 |
| ... it can attack me, I not it | 6060FF |
| ... I can attack it, it not me | FFFF00 |
| ... in my party (with a group) | AAFFAA if PvP, else AAAAFF |
| ... in the friend list (`0x00C79F98`, 0x006B3510) | 53C9FF |
| ... both PvP-flagged, no FFA, not a sanctuary (`0x00BEA570` 4) | by reaction, as an NPC |
| ... otherwise | 6060FF |

T-0497 draws both: `GameWorld::isGroupMember` answers Party_IsSelfOrMember with the party table, and
`GameWorld::isFriend` stands in for the friend list at `0x00C79F98` (openwow keeps no contact list, so the
default is false). The PvP test is the target's bit 1, neither side's sanctuary bit 8, and battlefield type
not 4 (that state is not kept). Since T-0379 both `canAttack` questions use `CGUnit_C::CanAttack`
(0x00729740) from the unit named in the call, not just from the player, so an enemy attacking us now turns
its name red even when we are not the attacker.

Live check (2026-12-04, private hooked original): Owgrpa and Owgrpb formed a party; from Owgrpa the hook
command `ConsoleExec("OWNAMECOLOR " .. UnitGUID("party1"))` printed
`argb=ffaaaaff r=170 g=170 b=255 a=255` for Owgrpb, i.e. `AAAAFF`, the non-PvP party colour. The same
command on Owgrpa itself printed `ffaaaaff` too. openwow's `unitNameColor` returns `kParty = AA AA FF` for a
group member without PvP (tests/ui_unit_names_test.cpp), so the live original matches it.

## UnitSelectionColor: the same function with its name flag 0 (`0x0060DA00`, T-0344)

TargetFrame colours its name background by `UnitSelectionColor("unit")`. The Lua entry resolves the token
(`0x0060ABF0`; text that is no token leaves guid 0) and calls `0x00521BF0` with flag 0, which differs from the
names' flag 1 in three places:

- no dead grey: a dead NPC keeps its reaction colour (the test is `flag == 0 || alive`);
- no group colours (party AAFFAA/AAAAFF, the list's 53C9FF are flag 1 only);
- its blue is `0x00BD0C8C[0]` = 0000FF, where names get `[1]` = 6060FF.

A guid with no unit object (none, no target, a group member out of sight) takes the member's stats record
(`0x00513C30`: party `0x0052BEE0`, then `0x005727B0`, then `0x005497C0`): status (+8, the u16 of
SMSG_PARTY_MEMBER_STATS) bit 0x2 (PvP) gives 00FF00 (`0x00BD0CA4`), anything else the blue.

The four results are each byte times the float `0x009EAD78` = `0x3B80806E`, a little under 1/255. Red goes from the
FPU straight into the Lua double; green, blue and alpha are stored as floats first (`0x0060DA81..0x0060DACE`). So a
full red is 0.9999978030100465 and a full green, blue or alpha 0.9999977946281433. In the original on 2026-11-24
(Owcastbar, GM mode off at Fargodeep Mine and Goldshire): Kobold Tunneler (hostile) `0.99999780301005 0 0
0.99999779462814`, Wild Turkey (neutral) yellow, Stormwind Guard (friendly) green, `player`/`none`/a bogus token
0000FF. openwow gives the same digits for each (`ow::ui::unitSelectionColor`, `game_api.cpp`). With AzerothCore's
GM mode on, every NPC there answers neutral (reaction 4): turn it off (`.gm off`) before comparing colours.

## Place and size (`0x007E5640`)

World text in UNIT_NAME_FONT (`PlayerName_Init` `0x007E64D0`, size 0.99). A line is 0.2 yards, times
`0x007E5420`'s scale: a unit whose model is over 4 yards tall (CreatureModelData GeoBox MaxZ - MinZ times its scale)
writes `height * 0.375` bigger. The point is vtable +0x20 (`0x0071FEF0`): the model's attachment 0x12 posed (0x1D
when mounted), without a model the position plus scale * (+0x98) * 1.25. The point is raised by the block's height
(lines x line) and the block written above that, so its last line ends one block over the point. There is no
distance limit beyond the unit being drawn; the text shrinks with distance.

`0x0071FEF0` in detail (T-0380): `0x00824F00(0, 0)` first requires a loaded model. Then `+0x9C0 > 0` and
`+0xA30 & 0x10000000 == 0` (mounted) make it try attachment `0x1D` (`0x008273D0`, placed by `0x00831330`); it falls
back to `0x12` when that attachment is absent. With no model it reads the unit's vtable +0x2C position (or
`0x007446C0` for a transport) and adds `*(float*)(unit+0xAC) * *(float*)(unit+0x98) * 1.25` to z; `0x007E5420`
reads that same product for the "above 4 yards" test (T-0235 saw it as the unit height). openwow computes it as
`OBJECT_FIELD_SCALE_X * CreatureDisplayInfo scale * (CreatureModelData GeoBoxMaxZ - MinZ)`. It does not draw mounts,
so it reads attachment `0x1D` from the mount display's M2 (RidingElekk, display 17063: local
(1.33094, 0, 3.08995), geobox height 4.54715 - a height guess would put the name about 2.6 yards too high), turns
it by the unit's facing and scales it by the unit and display scales. The mount's bind pose is used because no mount
pose is kept. A model-less unit's name now falls back to position + 1.25 x model height instead of being dropped.
Raid target icons (`0x007E5340`, `Interface\\TargetingFrame\\UI-RaidTargetingIcons`) are in the same code but openwow
keeps no raid targets yet.

Checked against the original (Northshire, Owshield about 19 yards ahead, 1920x1200): text width / body height
0.45 (ours 0.456), the gap from the head to the text 0.24 of the body (ours 0.23), colour 6060FF both.

## The name queries

CGPlayer_C's post-init (`0x006E8280`) calls the unit's (`0x0073FCC0`) and then CGUnit_C_GetDisplayName, so a
player's CMSG_NAME_QUERY goes out as its create block is handled (ours too), whether or not it is on screen.

Creatures are asked for in the constructor: `CGUnit_C` (`0x0073F660`, called by `ClntObjMgr_ConstructObject`
`0x004D3FF0`) calls `CGUnit_C_ResolveDisplay` (`0x0072D940`), which reads the object fields at `unit+8`
(guid, guid+2, `OBJECT_FIELD_TYPE`, `OBJECT_FIELD_ENTRY`). When the type field is 9 (`OBJECT|UNIT`, not the
player's `0x19`), it gets the entry's record from the creature cache (`0x0067B6A0`) with the callback
`0x0072CDE0` that stores the record at `unit+0x964`. The generic `DBCache_GetRecord` (`0x0067D0D0`) sends
CMSG_CREATURE_QUERY on the first get for an entry and only registers callbacks on later gets, so the create
batch carries one query per new entry, in block order, with that block's guid (T-0378). The Northshire capture
has 13 queries for 13 distinct entries in the create frame; an owbot capture of 42 unit creates with 8 distinct
entries has 8, each naming the guid of the first unit of its entry. Ours does the same in
`Session::askForCreatedObject`; `tests/query_cache_test.cpp` covers the batch order and the dedup until an answer
arrives. Gameobjects use the same cache pattern at create (`docs/re/transports.md`), and entering the world
also asks for the seven Stationery.dbc item entries (`docs/re/mail.md`, T-0520).
