# Dying, the corpse, the ghost and coming back

How our own death works in 3.3.5a (build 12340), as read out of `Wow.exe` and then checked against a
live AzerothCore. Our code: `src/net/death.{hpp,cpp}` (the packets), `ow::client::Session`
(`dead()`, `ghost()`, `releaseSpirit()`, the resurrect request), `PlayerController::setDead/setGhost`
and the interim HUD's prompts.

## The state is not a packet

There is no "you died" message. The client reads two fields of our own object, exactly as we do:

- `UNIT_FIELD_HEALTH` (0x18) == 0 is death, with `UNIT_FIELD_MAXHEALTH` (0x17) non-zero to tell a
  corpse-ish object from a unit that never had health;
- `PLAYER_FLAGS` (0x96) bit **0x10** is the ghost. AzerothCore calls it `PLAYER_FLAGS_GHOST`
  (`Player.h:463`), and the client's own `UnitIsGhost` (0x0060F580, the Lua registration) tests the
  same bit - the assert string next to it is `Player_C.h:0xa0`.

`Session::checkLifeState()` watches those two fields once per frame and queues an event when either
changes: `Died` (health went to 0), `Ghost` (the bit appeared) and `Alive` (we came back). The app
uses them; the log says `session: we died` / `we are a ghost` / `we are alive again`.

The sequence the server runs (AzerothCore, `MiscHandler.cpp:57`):

1. we reach 0 health -> `UNIT_FIELD_HEALTH` 0, the death animation plays, our avatar lies there;
2. the server creates a **CORPSE** object where we fell (`CORPSE_FIELD_OWNER`, 0x06, is our guid) -
   `Session::corpseGuid()` finds it;
3. `CMSG_REPOP_REQUEST` ("release spirit") -> `RepopAtGraveyard()`: we are teleported to the graveyard
   and `PLAYER_FLAGS & 0x10` is set;
4. a spirit healer (or an item) offers to bring us back with `SMSG_RESURRECT_REQUEST`; we answer
   `CMSG_RESURRECT_RESPONSE` and are alive again.

## The packets

| opcode | direction | payload |
|---|---|---|
| `0x15A` `CMSG_REPOP_REQUEST` | C>S | one byte, the client's "confirm" flag |
| `0x15B` `SMSG_RESURRECT_REQUEST` | S>C | **u64** healer guid, u32 name length, the name (terminator included), u8 resurrection sickness, optionally u32 delay |
| `0x15C` `CMSG_RESURRECT_RESPONSE` | C>S | **u64** healer guid, u8 status (1 accept, 0 decline) |
| `0x378` `SMSG_DEATH_RELEASE_LOC` | S>C | u32 map, f32 x/y/z (graveyard location; the client stores -1 when not on a map) |
| `0x269` `SMSG_CORPSE_RECLAIM_DELAY` | S>C | u32 delay in ms before reclaiming the corpse |
| `0x216` `MSG_CORPSE_QUERY` | both | client request has no payload; server reply is u8 found, then if found u32 map, f32 x/y/z, u32 corpse map and u32 unused |
| `0x426` `CMSG_ALTER_APPEARANCE` | C>S | reclaim the corpse - **not sent yet**, see below |
| `0x494` `SMSG_PRE_RESURRECT` | S>C | packed player guid; the client hides the ghost while resurrection starts |

### Death extras

`SMSG_DEATH_RELEASE_LOC` is dispatched by the opcode switch at `0x006E2E90` (case `0x378`), which reads
map then three floats. `Session::deathState().releaseLocation` retains that graveyard location.
`SMSG_CORPSE_RECLAIM_DELAY` (`0x00526530`, case `0x269`) is a u32 duration;
`Session::corpseReclaimDelay()` returns the duration and client clock when it arrived, so callers can
calculate the remaining wait. `MSG_CORPSE_QUERY` (case `0x216`) is sent empty by `Session::queryCorpse()`;
the response stores the found flag and, when present, map, position, corpse map and unused word in
`Session::corpseQuery()`. `SMSG_PRE_RESURRECT` (`0x00716D80`) reads a packed guid and stores it in
`Session::preResurrectGuid()`.

### `CMSG_REPOP_REQUEST`

`FUN_006D2950` builds it: `CDataStore::PutUInt32(0x15A)` then `FUN_0047AFE0(param)` - **one byte**.
Two call sites pass different values: `FUN_006DC0F0` pushes 0 (after checking unit flag bit 0x100000)
and the corpse-reclaim path at `0x0052841B` pushes 1. Before building anything it asks the player vtable
(`+0x128`, "can I do this?") and `FUN_00727860`, so the client itself refuses the action when the
state is wrong. AzerothCore just skips the byte (`read_skip<uint8>`), so either value works; we send 0.

### `SMSG_RESURRECT_REQUEST`

`FUN_006DBD00` reads it: `CDataStore_GetGuid64` (a **full u64**, not packed), `FUN_0047B3C0`
(`GetUInt32`), `FUN_0047B6B0` (a string of that length), then two bytes - and it stores the guid's two
dwords in `DAT_00C9EAB8/DAT_00C9EABC`, which is exactly what the answer below sends back.

AzerothCore's writer is `Spell::SendResurrectRequest` (`Spell.cpp:5389`):

```
data << unitCaster->GetGUID();      // full u64
data << uint32(sentName.size() + 1);
data << sentName; data << uint8(0); // so the length covers the terminator
data << uint8(unitCaster->IsPlayer() ? 0 : 1);   // resurrection sickness
data << uint32(0);                  // only for SPELL_ATTR3_NO_RES_TIMER (instant resurrect)
```

The name is empty when the resurrector is not a player (an item or an NPC spell), and that is also how
the client tells the two apart: an empty name sends it through `FUN_0067D770` instead of showing a
message. The optional delay is why our parser only takes the tail when it is there.

### `CMSG_RESURRECT_RESPONSE`

`FUN_006D1D30`: `PutUInt32(0x15C)`, `CDataStore::PutUInt64(guid)`, `FUN_0047AFE0(status)`, then it
clears the stored guid. AzerothCore's `HandleResurrectResponseOpcode` reads `recv_data >> guid >>
status` and resurrects only when `status == 0` is *not* the case and the request came from that guid -
so 1 accepts, 0 declines.

## What we do with it

- **Dead**: `PlayerController::setDead(true)` - the death pose (`anim::kDeath`, a one-shot that holds
  its last frame), no input moves us, the swing clock stops with us, and the HUD takes the target, the
  attack and Tab away. The unit's own death pose for *other* units was already there (T-0059).
- **Ghost**: `setGhost(true)` plus `Scene::setGhostLook` -> `World::setUnitGhost` ->
  `M2Renderer::setUnitGhost`, and the ghost's speeds come from our own object's `MoveSpeeds` (the
  server sends the halved ones). The look is a tint in `m2.frag`: there is no ghost model and no
  `GhostModel.dbc` in the 3.3.5a client data, so the client draws the character's own model
  translucent, and so do we.
- **Release**: the HUD shows `You are dead - press R to release your spirit` and sends
  `Session::releaseSpirit()`, which checks the state first (as the client does) and then the one byte.
  The real client's button lives on the unit frame, which we do not have yet (T-0114), so the key is
  ours and documented as such.
- **Resurrect**: `Session::takeResurrectRequest()` hands the request to the HUD, which shows who is
  offering and reads Y (accept) / N (decline) -> `answerResurrect`.

## Verified live (2026-10-17, AzerothCore)

`openwow --login owtest:owtest --char Owtwo --attack-after 3 --release-after 40`, in Westfall (a level
3 character against level 13 Defias Trappers), with a capture:

```
[DEBUG] session: our own state at login: 98/98 health, PLAYER_FLAGS 0x0 (alive)
[INFO ] session: we died                                      <- a hit emptied the bar
[DEBUG] session: our corpse is 0xf101000000000005             <- a CORPSE object (guid type 0xF101)
[DEBUG] session: released our spirit                          <- CMSG_REPOP_REQUEST, one byte
[INFO ] session: our health is back (with ghost bit)
[INFO ] session: we are a ghost (release spirit done, at the graveyard)
[INFO ] session: the ghost bit is gone, we are back           <- after `revive` from the console
```

- We lie in the death pose (`anim::kDeath`; the HUD says "Dead" and "You are dead - press R to
  release your spirit"), and our corpse object is drawn there too: `LookResolver::of` reads
  `CORPSE_FIELD_DISPLAY_ID` as a creature display and the presenter holds it in the death pose where
  the owner fell.
- After the release we are at the graveyard (our position moves - the server teleports us) drawn
  translucent, with "You are a spirit" on the HUD (capture `/tmp/opencode/ghost4.png`, corpse
  `/tmp/opencode/corpse.png`).
- `0xF101` in the corpse guid is `HIGHGUID_CORPSE`, and `CORPSE_FIELD_OWNER` is our own guid.

`--release-after S` is the R key's stand-in for unattended runs, next to `--attack-after`; the
client's own button lives on the unit frame (T-0114).

## Bones (T-0163)

The server turns a corpse into **bones** when its owner comes back some other way (a spirit healer, a
`revive`, dying again) or after 3 days: the same CORPSE object with `CORPSE_FIELD_FLAGS` bit 1 set and
the items cleared (AzerothCore `Map::ConvertCorpseToBones`; bones last an hour). The client draws no body
for them: `CGCorpse_C_GetModelPath` @ `0x00705670` (CGCorpse_C_BuildModel's model path) loads
`World\Generic\PassiveDoodads\DeathSkeletons\<Race><Gender>DeathSkeleton.mdx`, the race being
ChrRaces' clientFileString for `CORPSE_FIELD_BYTES_1` byte 1 (`Human`, `Scourge`, ...) and the gender
`Male`/`Female` from byte 2 (the table at `0x00AD6628`). The model brings its own texture
(`DEATHSKELETONSKIN.BLP`). Ours: `LookResolver::bonesModel`, drawn as a `Look::Kind::Model`.

Verified live (2026-10-21): Owtwo drowned in Lake Everstill, released, and `revive Owtwo` from the
console **while it was online** (an offline revive does not make bones until the next login) left
bones at the lake bed; swimming back there, `-v` logs `corpse 0xf101...: ...\HumanMaleDeathSkeleton.mdx` and the
skeleton lies on the bed.

## Not done

- **Reclaiming the corpse** (`CMSG_ALTER_APPEARANCE`, 0x426) needs the corpse loot window (T-0116).
- **No healer interaction**: `SMSG_RESURRECT_REQUEST` only arrives from a spirit healer's spell, and
  gossip (using the healer) is T-0124/T-0114. The packet is parsed and answered (unit-tested with the
  writer's exact bytes), but nothing in our own session can produce one yet.
- **Death by falling, drowning, taxi and the other death kinds** are the same state as far as we are
  concerned; only the reason differs.
- The ghost look is our approximation of the client's (verified by eye, not against captures).
