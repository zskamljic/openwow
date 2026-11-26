# Vehicles and the active mover

How the 3.3.5a client (12340) takes over a vehicle, moves it and gives it back (T-0359). Reimplemented in
`ow::client::Session` (`src/client/src/vehicle.cpp`), the app's controller (`followActiveMover`, `src/app/online.cpp`)
and the Lua functions in `src/ui/src/vehicle_api.cpp`. Reference capture: the original entering, driving and leaving
Stampy (creature 28468, Vehicle 121, driver seat 1705 flags `0x6200080B`) at Brill, 2026-11-17 (`captures/
2026-11-17-175501.owpk`, 180.66 s to 198.33 s; not in git).

## The packets, as captured

Entering (a right-click on a unit with `UNIT_NPC_FLAGS & 0x01000000`):

| Dir | Packet | Payload |
|---|---|---|
| C | `CMSG_SPELLCLICK` 0x3F8 | u64 the unit (`0x006D2740`, from `CGPlayer_C_InteractNpc` `0x006DDBB0`) |
| S | `SMSG_MOVE_SET_COLLISION_HGT` 0x516 | packed guid, u32 counter, f32 height (95.230 s in the 2026-11-23 capture, 2.031 for the dismounting player) |
| S | `SMSG_FORCE_RUN_SPEED_CHANGE` 0x0E2 | packed guid, counter, f32 speed |
| S | `SMSG_ON_CANCEL_EXPECTED_RIDE_VEHICLE_AURA` 0x49D | empty |
| S | `SMSG_CLIENT_CONTROL_UPDATE` 0x159 | packed guid (the vehicle), u8 1 |
| S | `SMSG_PET_SPELLS` | the vehicle's bar (guid = the vehicle) |
| S | `SMSG_FORCE_MOVE_ROOT` | our player |
| S | `SMSG_MONSTER_MOVE_TRANSPORT` | our player onto the vehicle, seat 0, flag `0x00800000` (TransportEnter), 1 ms, the seat's attachment offset |
| C | `CMSG_MOVE_SET_COLLISION_HGT_ACK` 0x517 | packed guid, counter, MovementInfo, height: 41 bytes (0x006EF860 move event 0x3A) |
| C | `CMSG_FORCE_RUN_SPEED_CHANGE_ACK` 0x0E3 | the same layout with the speed in place of the height |
| C | `CMSG_FORCE_MOVE_ROOT_ACK` | our MovementInfo, flags `0x800` |
| C | `CMSG_MOVE_CHNG_TRANSPORT` 0x38D | our MovementInfo with flags `0xA00` and the seat's transport block |
| C | `CMSG_MOVE_SPLINE_DONE` | the same, the spline id |
| S | `SMSG_UPDATE_OBJECT` | our `PLAYER_FARSIGHT` = the vehicle, ... (45 ms after the seat acks in this capture) |
| C | `CMSG_FAR_SIGHT` 0x27A | u8 1 |
| C | `CMSG_MOVE_NOT_ACTIVE_MOVER` 0x2D1 | our packed guid and MovementInfo (still `0xA00`, the seat block) |
| C | `CMSG_SET_ACTIVE_MOVER` 0x26A | u64 the vehicle |
| C | `MSG_MOVE_HEARTBEAT` 0x0EE | the vehicle's guid, Falling `0x1000`, flags2 `0x0002`, jump block (53 bytes) |
| C | `MSG_MOVE_FALL_LAND` 0x0C9 | the vehicle's guid, flags 0, flags2 2, no jump block (37 bytes) |

Driving: `MSG_MOVE_*` with the vehicle's packed GUID and its MovementInfo (flags2 `0x0002`, which AzerothCore
sets for the vehicle; a jump key sent nothing).

Leaving with `VehicleExit()` (driver seat):

| Dir | Packet | Payload |
|---|---|---|
| C | `CMSG_DISMISS_CONTROLLED_VEHICLE` 0x46D | the vehicle's packed guid and MovementInfo |
| S | `SMSG_CLIENT_CONTROL_UPDATE` | the vehicle, 0; then our player, 1 |
| S | `SMSG_PET_SPELLS` | 8 zero bytes |
| S | `SMSG_FORCE_MOVE_UNROOT`, `SMSG_MONSTER_MOVE` | our player, off the vehicle |
| C | `CMSG_FORCE_MOVE_UNROOT_ACK` | flags `0x200`, still the seat block |
| C | `CMSG_STANDSTATECHANGE` | 0 |
| S | `SMSG_UPDATE_OBJECT` | `PLAYER_FARSIGHT` = 0 |
| C | `CMSG_FAR_SIGHT` 0, `CMSG_SET_ACTIVE_MOVER` (u64 us), `CMSG_MOVE_SPLINE_DONE` (no transport), `MSG_MOVE_FALL_LAND` | |

The transport time in the seat block was 4 in every packet while seated; what the client counts there is not known
(ours sends the milliseconds the transport spline took).

## Control and the active mover

- **`SMSG_CLIENT_CONTROL_UPDATE`** (`0x0072D0B0`): packed guid, u8. A unit not known yet keeps it pending
  (`0x00716060`, `DAT_00CA1248/4C/50`; a later one replaces it unless it would take a pending control of another unit
  away) for its post-init (`0x007402B0`). Otherwise `0x0072CCA0`: `0x0071C930` sets or clears the unit's control bit
  (`+0xA30` bit 10, read by `0x00714AC0`; losing it also applies a pending root), then
  - the unit the camera follows (`0x004F5960` is the active camera, `DAT_00B7436C + 0x7E20`; camera `+0x88` its
    unit): with control it becomes the mover; without, and being the mover, the mover goes to no one;
  - any other unit: only when it is the mover and lost control: the camera's unit when that is a unit we control,
    else no one.
- **The `PLAYER_FARSIGHT` callback** (`0x006E2880`, descriptor `+0x770`): a far sight unit we know sends
  `CMSG_FAR_SIGHT 1` once (player `+0x1858 |= 1`), stops our combat (`CGPlayer_C_OnCancelCombat`), and makes that
  unit the mover when it is a unit we control, else our player when we control it, else no one; the camera follows
  the far sight unit (`0x004F6F50`). No far sight unit: `CMSG_FAR_SIGHT 0` when the bit was set, the mover is our
  player when we control it. So entering a vehicle the control update alone changes nothing (the vehicle is neither
  the camera's unit nor the mover); the far sight update makes the switch, as in the capture.
- **`SetActiveMover`** (`0x00729010`, mover GUID `DAT_00CA1238`): the old mover stops click-to-move, clears its
  `+0x7CC` bits; when it has no vehicle kit or its `Vehicle.dbc` flags have `0x400` it stops (`0x006EE920`), and when
  it was our player `CMSG_MOVE_NOT_ACTIVE_MOVER` goes out (`0x00724E70(0x2D1)`). Then `CMSG_SET_ACTIVE_MOVER` (u64)
  for any new mover but 0, and the input control is handed to it.
- At world entry the original sends `CMSG_SET_ACTIVE_MOVER` for our player after our create block, with no control
  update; openwow treats our player as controlled from its create block and runs the far sight callback then.

openwow keeps, per unit we control that is not the mover (our seated player), the server's movement flags and speeds
(`Session::m_parkedMovers`): a forced root, speed or flag change names its unit, and the ack carries that unit's
MovementInfo. The vehicle's own flags and flags2 come from its create block when it becomes the mover. Moves we send
for a vehicle are applied to its object too (the server does not echo them).

## Our seat

`SMSG_MONSTER_MOVE_TRANSPORT` for our player carries the vehicle, the seat and a path in the vehicle's frame. At the
spline's end the client sends `CMSG_MOVE_CHNG_TRANSPORT` and `CMSG_MOVE_SPLINE_DONE` with the seat's transport block
(flags `OnTransport`); every MovementInfo of our player carries the block until the spline off the seat ends.
openwow does not apply such a spline to our object (its points are not world positions) and finishes it itself
(`Session::startBoarding`/`finishBoarding`); the app does not follow it.

## Leaving

- **`VehicleExit`** (`0x005FB660`): with an active mover, `0x005FB560(0x02000000)` or GameError `0x30`
  (`ERR_SPELL_FAILED_S`, `SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW`), then `0x0074C7F0(mover)`: the mover being the
  vehicle our player sits on (player vtable `+0x40`, its transport GUID) goes to `0x005D46F0`: the pet bar's unit
  (`SMSG_PET_SPELLS`, `DAT_00C23500`) is the mover and our vehicle, the mover has a vehicle kit (`+0xF5C`) and our
  seat (`+0x7D2`, `0x00756EC0`) has flag `0x02000000` -> the dismiss move event (`0x0074BB20`; `CGUnit_RunMoveEvents`
  sends `CMSG_DISMISS_CONTROLLED_VEHICLE` with the vehicle's MovementInfo). Any other mover: `CMSG_REQUEST_VEHICLE_EXIT`
  (empty).
- `0x005FB560(mask)`: the mover exists, our player's passenger record (`+0xF60`) is in state 3, the mover is our
  vehicle or our player, and our seat's flags have `mask`.

## Lua

| Function | Client | Answer |
|---|---|---|
| `UnitInVehicle("unit")` | `0x006133D0` | 1 when the unit's passenger state (`+0xF60 +0x14`) is 3, else nil |
| `UnitUsingVehicle("unit")` | `0x006134A0` | 1 for any passenger state but 0 |
| `UnitHasVehicleUI("unit")` | `0x00613740` over `0x00613600` | the unit's seat record has flag `0x20000000` (boolean) |
| `CanExitVehicle()` | `0x005FB9C0` | `0x005FB560(0x02000000)` |
| `VehicleExit()` | `0x005FB660` | above |
| `"vehicle"` unit token | | our player's vehicle |

Out of sight, group members answer from the party data (`0x00513C30`, flag `0x200`); there is no group yet. Captured
in the vehicle: `UnitInVehicle` 1, `UnitUsingVehicle` 1, `UnitHasVehicleUI` true, `CanExitVehicle` 1,
`UnitName("vehicle")` Stampy, `UnitVehicleSkin` "Natural", `GetBonusBarOffset()` 5, `HasAction(121)` 1; after leaving
nil, false, 0.

Events the original fired entering: `UNIT_PET`, `PET_BAR_UPDATE`, `VEHICLE_ANGLE_SHOW`, `VEHICLE_POWER_SHOW`,
`UNIT_ENTERING_VEHICLE` (player, true, "Natural", "", true, 0), `VEHICLE_PASSENGERS_CHANGED`,
`UPDATE_BONUS_ACTIONBAR`, `VEHICLE_UPDATE`, `VEHICLE_ANGLE_UPDATE` (0.5, 0), `ACTIONBAR_SLOT_CHANGED` 121..132, and
0.6 s later `UNIT_ENTERED_VEHICLE` (same arguments); leaving: `UNIT_EXITING_VEHICLE` player, `UNIT_EXITED_VEHICLE`
player.

### Lua state and event details (T-0460)

Decompiled again into `/tmp/opencode/t0460-*.txt` (main checkout, 2026-11-22):

| Function / address | What it reads | Exact rule |
|---|---|---|
| `Script_UnitVehicleSkin` `0x006137D0` | `Script_GetUnitVehicleSeatRecord` `0x00613600` | No seat record: **no return value**; seat byte offset `0xB0` (VehicleSeat.dbc field 44) indexes `PTR_s_Natural_00ad8660`: 0 "Natural" (`0x00A2A34C`), 1 "Mechanical" (`0x00A2A340`), otherwise the empty string at `0x009E14FF`. |
| `Script_UnitInVehicleControlSeat` `0x00613700` | same seat | Boolean `*(seat + 4) & 0x800`; false without a seat. |
| `Script_UnitControllingVehicle` `0x00613570` | unit +0xF60 passenger record state 3 and the unit's transport GUID against the GUID cached at unit +0x34 | Lua boolean (`FUN_0084E4D0` = `lua_pushboolean`), true only when both hold. The earlier note that this compares the descriptor at +0xD0 was wrong; it is the unit field at +0x34. |
| `Script_UnitVehicleSeatCount` `0x00613830` | `FUN_0074C650` (the vehicle kit, walking nested vehicle GUIDs) and `FUN_00757470` | The number of **defined** seats: the eight words at kit +0x18..+0x34 are Vehicle.dbc seat ids, and the count is how many are nonzero (T-0511 correction: the earlier "occupied" wording was wrong; Stampy answers 2 with only the driver occupied), plus recursively for child vehicles (one seat is removed before recursing). 0 without a kit. |
| `Script_UnitVehicleSeatInfo` `0x006138C0` | `FUN_007579E0(index - 1, ...)` / `FUN_00757550` | 5 answers for every defined one-based seat (a seat with no passenger names the vehicle itself): seat type "None" when flags &0x800 are clear, else "Root" for the vehicle itself and "Child" for a nested vehicle (`0x00AD6734/38/3C`); the occupant's display name; **nil** (T-0511 live correction: the earlier "empty string" wording was wrong); `*(seat + 0xB4) & 0x20` and `*(seat + 4) >> 0x1A & 1` as booleans. |
| `Script_IsVehicleAimAngleAdjustable` `0x005F9F70` / `Script_IsVehicleAimPowerAdjustable` `0x005F9FE0` | controlled unit -> kit -> Vehicle.dbc Flags +4 | Bit `0x400` / `0x800` pushes the number **1**; otherwise one nil (`0x0084E280`), never `false` or zero results. Stampy's Vehicle.dbc 121 flags `0x4008E002` answer nil/nil (T-0511, live). |
| `Script_GetBonusBarOffset` `0x005A7F20` / `ActionBar_UpdateBonusBarOffset` `0x005A83C0` | `DAT_00C1E59C` / `DAT_00C1E5A0` | Any bit in `DAT_00C1E5A0` makes the offset 5; bit 0 is set by `PetInfo_UpdateActionBar` `0x005D4AD0` for a vehicle bar (the pet-bar unit is the vehicle and its seat has an indicator), bit 1 by a shapeshift form with preset spells (`0x005ABAC0`). Changing it signals `UPDATE_BONUS_ACTIONBAR` (0xB4). |
| `Script_IsPossessBarVisible` `0x005A8820` | `DAT_00C234E0`, the possess aura's spell record | False with no possess spell. `FUN_005D62A0` picks the first player aura whose Spell.dbc `Effect[0..2]` is 28 (`SPELL_EFFECT_APPLY_AURA`) with the mechanic record at `0x00AD4B58` having +4 == 3, or whose `EffectApplyAuraName[0..2]` is 2, 0x80, 6, or 0xEC while the player controls a vehicle. It is visible unless that spell's `EffectApplyAuraName[0..2]` includes 0xEC (`FUN_007FDE50` tests the three words at spell +0x17C = DBC byte offset 380). Stampy's aura is expected to contain 0xEC, so it shows the vehicle bar instead; a live check was not possible (see below). |

`FUN_00749650` signals the enter/exit events in flag order: bit 1 `UNIT_ENTERING_VEHICLE` (0x24B), bit 2
`UNIT_ENTERED_VEHICLE` (0x24C), bit 4 `UNIT_EXITING_VEHICLE` (0x24D), bit 8 `UNIT_EXITED_VEHICLE` (0x24E). The first
two use `FUN_00748810`'s format `%s%b%s%s%b%d`: the passenger's unit tokens, seat flag `0x20000000` as a boolean,
the skin, the name from seat record +0xA8 (empty in the capture), seat flag `0x800` as a boolean, and the passenger
word +0x90 (0 in the capture). Flags 1/2 come from passenger-state transitions 0→1 and 1→3 in `FUN_00749FB0`,
which is called by `FUN_0074AD70`; the latter also signals `VEHICLE_PASSENGERS_CHANGED` (0x24F). `FUN_00747F40`
signals `VEHICLE_UPDATE` (0x290). The event-name table base is `0x00C24EB0`, so each name is `+4 * id`.

Openwow's first slice (T-0460) implements the state-backed Lua functions, bonus bar 5, and these events in the
captured order. The session queues ENTERING when the boarding spline starts, ENTERED when it ends, EXITING when the
exit request goes out, and EXITED when the seat clears; the app expands ENTERED into PASSENGERS_CHANGED, then
`ActionWatch`'s UPDATE_BONUS_ACTIONBAR (the offset has become 5 by then), then VEHICLE_UPDATE and ENTERED. The two
phases around the action events keep that order; the exit's two unit events stay together. The known seat is only
our player's, so `UnitVehicleSeatInfo(1)` describes that seat; other passengers are not tracked yet.

**T-0511:** the kit's Vehicle.dbc seat-id list is loaded for both the player and the "vehicle" token, so
`UnitVehicleSeatCount` answers the defined seat count (2 on Stampy) and `UnitVehicleSeatInfo(2)` names the vehicle.
`MainMenuBar.lua:106` calls `VehicleMenuBar_SetSkin(VehicleMenuBar.skin, IsVehicleAimAngleAdjustable())` after showing
the bar; without the aim global the callback aborted before the skin was applied and the XML's art textures stayed
blank. Both aim globals now follow `0x005F9F70`/`0x005F9FE0` and return one nil on Stampy, so the natural no-pitch
art is set (FrameXML test and a live `--script` vehicle capture). `PetInfo_UpdateActionBar` `0x005D4AD0` ->
`FUN_005AB800` `0x005AB800` fills the possess bar's twelve action words with type `0x10` plus the pet-action index;
`GetActionInfo`'s 0x10 branch (0x005A8F10 -> `FUN_005A80E0` 0x005A80E0) reads the spell from SMSG_PET_SPELLS, so
slots 121..126 answer "spell", 0, "pet", 0 on Stampy's empty bar instead of no values.

Follow-ups outside this slice: the aim bar (`VEHICLE_ANGLE_SHOW`/`_UPDATE` values, preserved from T-0260), the vehicle
power bar, `VehicleMenuBar` art, seat changes (`UnitSwitchToVehicleSeat`), changes to the player frame's vehicle art
(FrameXML's `PlayerFrame_UpdateArt`), and occupant counts/seat info for passengers other than our player.

Live note (2026-11-22): our own original Wow.exe was started under Wine (`OW_RUN_DIR=/tmp/opencode/t0460-wine-run`)
with the hook and logged in as Owbot; `GetBonusBarOffset()` was 0 and `IsPossessBarVisible()` false outside a vehicle.
`ConsoleExec(".npc add temp 28468")` and `SendChatMessage(".npc add temp 28468", "SAY")` did not produce a target on
this account, so in-vehicle Lua was not re-checked; the 2026-11-17 capture remains the reference.

## The spell click

`CGPlayer_C_InteractNpc` (`0x006DDBB0`) tries the spell click after every other NPC branch (UNIT_NPC_FLAGS
`0x4000..0x800000` first): `0x0071C570` - flag `0x01000000`, not `UNIT_FIELD_FLAGS_2 & 0x2000`, and with
`UNIT_FIELD_FLAGS_2 & 0x1000` only for a unit of our party or raid (`0x0052C8C0`, `0x00573200`). T-0497 passes
`Session::isGroupMember(target)` into `client::unitInteraction`, including a charm/created-by fallback; the four
party slots stand in for a raid (openwow has no separate raid table).

## Checked in game (2026-11-17)

openwow as Owcastbar at Brill, `.npc add temp 28468`, `interact("Stampy")`: CMSG_SPELLCLICK, the vehicle became the
mover, Lua `1 1 true 1 Stampy`; held forward 2 s: Stampy went 16 yards with `MSG_MOVE_*` naming it (flags2 `0x2`);
`VehicleExit()`: the dismiss, our player the mover again, Lua `nil false nil`. T-0521 rechecked the same path with
a mount first (so the server sends the collision-height and speed changes at entry), `.re-cache/T-0521/ours-mounted.owpk`
against `captures/2026-11-23-170059.owpk`: ours now acks both 0x516s, sends the seat's `CMSG_MOVE_CHNG_TRANSPORT`
and `CMSG_MOVE_SPLINE_DONE` before `CMSG_FAR_SIGHT`/`CMSG_MOVE_NOT_ACTIVE_MOVER`/`CMSG_SET_ACTIVE_MOVER`, sends the
vehicle's heartbeat and fall land (53 and 37 bytes, flags `0x1000`/`0` and flags2 2), and no longer sends
`MSG_MOVE_STOP` after the exit spline. Still different: no `CMSG_STANDSTATECHANGE 0` after the unroot and the
transport time.

## Spells

A vehicle's spells are on its pet bar (`SMSG_PET_SPELLS`); pressing one while we drive the vehicle casts it with the
vehicle as the caster: `CMSG_PET_CAST_SPELL` (`0x005D4210` -> `Spell_C_CastSpell`). Most are missile trajectories,
aimed by the vehicle's aim angle and power (docs/re/spell-rules.md "The missile trajectory"). Checked on the
Antipersonnel Cannon (`.npc add temp 27894`, `pet(1)`: Rocket Blast) against the original.

## Passenger placement on a seat (T-0461)

Decompiled into `/tmp/opencode/t0461-*.txt` (main checkout, 2026-11-22); no Ghidra text went into `src/`. The client
keeps a passenger record at unit `+0xF60` (`+0x3D8` is the dword-indexed form). `FUN_0071FD80` `0x0071FD80` calls
`FUN_0074A7F0` `0x0074A7F0` and sets model flag `0x8000`; with that flag `FUN_007446C0` `0x007446C0` takes the model
transform (`model+0x124` through `model+0x28+0xC4`, `FUN_004C21B0` `0x004C21B0`) instead of the unit's vtable
position (`+0x2C`). The record's fields used below are flags `+0x10`, state `+0x14`, vehicle GUIDs `+0x20/+0x24`
and `+0x28/+0x2C`, seat `+0x30`, animation times `+0x34/+0x38`, blend `+0x48`, seat record `+0x54`, matrix
`+0x84..+0xAC`, scale `+0xBC`, arc/timing `+0xC4/+0xC8`, and seat offset `+0xCC/+0xD0/+0xD4`.

`FUN_0074A7F0` uses flag bit `1` for passenger states 2/5, state 3 for the seated-vehicle path, and blends world and
seat positions in the transitional states. `FUN_007493B0` `0x007493B0` and `FUN_00749E40` `0x00749E40` use the seat
path only with a loaded model and seat record; they map `VehicleSeat.dbc +8` through the 22 dwords at
`DAT_00A2D3F0` to the **M2 attachment id** on the vehicle model (not a bone index): `[0x14, 0x22, 0x13, 0x15,
0x16, 0x11, 0x17, 0x18, 0x19, 0x0F, 0x10, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0]`.
An id `>= 0x16` maps to `-1` and has no vehicle attachment pose.

`FUN_00748400` `0x00748400` reads the passenger attachment id at seat `+0x80` (an earlier note that it read `+8` was
wrong). `FUN_008273D0` `0x008273D0` checks validity and `FUN_00827460` `0x00827460` returns its bind position: on
success the passenger flags get `0x20|0x40` and the record stores `-attachment.position` at `+0xCC/+0xD0/+0xD4`;
otherwise `0x40` is cleared, `0x20` set, and the offset zeroed. `FUN_007488F0` `0x007488F0` clears the matrix and
that offset on detach.

`FUN_007490F0` `0x007490F0` builds the parent-local placement: `C44Matrix_RotateZ` `0x004C3380` with
`passengerFacing - vehicleFacing - seat+0x74`, then right-multiplies `FUN_004C3300` `0x004C3300` with seat `+0x7C`
(roll; builds Rx at `0x004C31B0`) and `FUN_004C3340` `0x004C3340` with `+0x78` (pitch; builds Ry at `0x004C3220`).
Right multiplication is `0x004C1F00`/`0x00407F80`; scaling is `0x004C1BF0`. With both passenger flags it transforms
the negated passenger attachment offset through that matrix, then adds the seat's own `+0xC/+0x10/+0x14` offset
scaled by the vehicle scale; the result is the passenger matrix translation at `+0x30/+0x34/+0x38`. The app slice
uses `-seatYaw` because the parent's drawn transform already contains the vehicle's facing.

`VehicleSeat.dbc` byte offsets used here (wowdev `DB/VehicleSeat`, checked against the decompiles): flags `+4`,
vehicle attachment id `+8`, offset `+0xC/+0x10/+0x14`, enter animations `+0x34/+0x38`, ride `+0x3C/+0x40`,
upper-body ride `+0x44/+0x48`, exit `+0x68/+0x6C/+0x70`, passenger yaw/pitch/roll `+0x74/+0x78/+0x7C`, and
passenger attachment id `+0x80`. Seat flag `0x200` is `VEHICLE_SEAT_FLAG_HIDE_PASSENGER`.

Animation selection: `FUN_00747B20` `0x00747B20` chooses the enter/ride/exit columns by passenger state,
`FUN_00748560` `0x00748560` and `FUN_007485B0` `0x007485B0` gate them from `CGUnit_C_ChooseAnimation` `0x00724500`,
and `FUN_0074B9C0` `0x0074B9C0` plays the result with `CGUnit_C_PlayAnimation(animation, 1)`. Exit columns need seat
flag `0x8000`, and `0x8` can add to that requirement, never replace it. Seat flag `0x10000` makes `FUN_00748620`
`0x00748620` copy the vehicle model's animation and key bones `0..0x22` to the passenger (animation ids via
`FUN_008266B0`/`0x00832AB0`); this slice does not implement that mirror.

`FUN_007489C0` `0x007489C0` records the vehicle GUIDs and seat on the state-3 transition; `FUN_00748230`
`0x00748230` clears passenger flag `0x200`, removes a vehicle/child GUID pair from kit `+0x60` via
`FUN_00756D70` `0x00756D70`, and calls `FUN_00747990` `0x00747990` when passenger `+0x60` is non-null. The exact
render-hide behaviour of seat flag `0x200` beyond that clear/remove path was not established; openwow skips drawing
the passenger and its name point but keeps the attachment.

Openwow's slice implements the seated ride path: `world::VehicleSeatPose` and the pure bone/offset/rotation/animation
rules in `src/world/include/ow/world/vehicle_seat.hpp`; `M2Renderer::attachExistingUnit`, `detachUnit`, the extra seat
branch in `placeChildren`, and the attachment-point query beside `unitNamePoint`; `World` wrappers; `Object`'s vehicle
GUID/seat from `SMSG_MONSTER_MOVE_TRANSPORT` and movement transport blocks; the `Vehicle.dbc`/`VehicleSeat.dbc` reader
in `src/app/vehicle_seats.cpp`; and self/other-unit wiring in `Scene::placePlayerUnit` and
`ObjectPresenter::syncObject`.

Slice limits (deliberate follow-ups): transitional enter/exit blending (`+0x48`, `+0xC4/+0xC8`), mirrored vehicle
animation (`0x10000`), animated scale (`0x1000`), the seat-flag-`1` state gate for non-ride phases, nested vehicle
kits and the GUID cleanup path, exact `0x200` hide semantics, passenger seat state from create blocks (only movement
is retained here), and live visual verification.

## No jumping (T-0462)

Decompiled into `/tmp/opencode/t0462-*.txt` (main checkout, 2026-11-22); no Ghidra text went into `src/`.

`CMovement_Jump` `0x009883F0` is the client's single jump request: the key (param 1, `Script_JumpOrAscendStart`
`0x005FBF80` -> `CGUnit_C_Jump` `0x0072EB80` -> `CGUnit_QueueJump` -> move event), and the queued swim jump-out
share it. Its movement flags are at `CMovement +0x44` (a u32) and its **MovementFlags2 at `+0x48` (a u16)** —
`CMovement_FillMovementInfo` `0x00987140` copies that word straight into the outgoing MovementInfo (at `+5*4`), and
`CMovement_IgnoresLiquid` `0x006E9AD0` reads the same word for flag `0x4`.

The exact rule, after the state gates (Hover `0x40000000` unless Swimming `0x200000`, the transport at `+0xBC`
with flags `+0x20`, and the root/transport mask `0x2001800` in `+0x44`):

- `flags2 & 0x4` with `CMovement_IgnoresLiquid() != 0` -> refuse.
- **`flags2 & 0x2` (NoJumping) -> refuse** (`if ((flags2 & 2) == 0)` is the only path to the jump). Otherwise
  `CMovement_StartJump` `0x00988370` runs with `-7.955547` (`0x00AA33DC`) or the swim speed `-9.096748`
  (`0x00AA33E0`), sets Falling `0x1000` in `+0x44`, clears the pitch bits unless flags2 `0x20`, and stores the
  speed at `+0xB8`.

A refusal sets none of that: no Falling flag, no jump block and no `MSG_MOVE_JUMP` — this is the "a jump key sent
nothing" from the 2026-11-17 Stampy capture, where the vehicle's create block carried flags2 `0x0002`. The `NoJumping`
bit is the server's, not a fixed table entry: it travels in the create block / `SMSG_MOVE_SET_*_FLAGS2` and is kept
per mover by `Session::m_moverFlags2` (`setActiveMover`, `moverNoJumping()`).

Openwow's slice: `net::movement_flag::NoJumping2` (`0x0002`), `PlayerController::noJumping` gating the key's jump
in `PlayerController::update` (the same point the client refuses before StartJump), and `applyServer` copying
`Session::moverNoJumping()` into it. Doctests cover the refusal, walking being unaffected, clearing the flag on exit,
and a vehicle create block with flags2 `0x2` reaching the accessor. Static RE + doctests only; no live comparison
was run for this slice.

Slice limits (explicit follow-ups, not part of this change): the queued **swim jump-out** is a separate call site in
our `PlayerController` (`swimJump` from `updateSwim`/`moveSwimming`); the client's `CMovement_Jump` would refuse it
with the same flag, but a swimming vehicle was not observed, so it is left as-is. The other 0x2-adjacent gate
(`flags2 & 0x4` through `CMovement_IgnoresLiquid`) is likewise only documented here.

## Not done

The vehicle UI (the events above, `UnitVehicleSkin`, the seat count/info, the vehicle action bar slots 121..132
from `SMSG_PET_SPELLS`, `GetBonusBarOffset` 5, the aim predicates and `VehicleMenuBar` art now work; the aim/power
**bar values** and angle/power setters remain), other units' full passenger state (create blocks, nested vehicles),
the controller's shape for the vehicle, a vehicle mount (our player as the vehicle, `SMSG_PLAYER_VEHICLE_DATA` is
only kept), seat changes, a knockback for a vehicle we drive, and the placement follow-ups listed above.

### Follow-ups from T-0462 (needs its own evidence / RE)

T-0521 closed the enter heartbeat/fall-land and exit-spline differences above (the client's call site is
`CGUnit_C_SetActiveMover` 0x00729010 -> move event 9 at 0x006ECCF0 -> 0x006EF860; the FALL_LAND sender is
0x0073D4A0). Each item below is a distinct leftover; none is implemented here:

- **`CMSG_STANDSTATECHANGE` 0** after the unroot, which ours omits.
- **Transport time 4** in the seat block (ours sends the spline's milliseconds); what the client counts is unknown.
- **Controller collision shape** for the vehicle's model.
- **Click-to-move stop on `SetActiveMover`**: `0x00729010` stops the old mover's click-to-move (ours only stops it in
  the HUD while our player is the mover).
- **Vehicle knockback `0x0072D1B0`**.
- **Seat changes**: `CMSG_CHANGE_SEATS_ON_CONTROLLED_VEHICLE`, `CMSG_REQUEST_VEHICLE_SWITCH_SEAT`.
- **Vehicle mount**: our player as the vehicle (`SMSG_PLAYER_VEHICLE_DATA`, `Vehicle.dbc` flag `0x400` in
  `SetActiveMover`).
- The accept criterion's Stampy stream comparison (enter, drive with a jump key, leave) needs the original client
  run and observed live. It was **not** run for this slice: static decompiles + doctests only.
