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
| S | `SMSG_ON_CANCEL_EXPECTED_RIDE_VEHICLE_AURA` 0x49D | empty |
| S | `SMSG_CLIENT_CONTROL_UPDATE` 0x159 | packed guid (the vehicle), u8 1 |
| S | `SMSG_PET_SPELLS` | the vehicle's bar (guid = the vehicle) |
| S | `SMSG_FORCE_MOVE_ROOT` | our player |
| S | `SMSG_MONSTER_MOVE_TRANSPORT` | our player onto the vehicle, seat 0, flag `0x00800000` (TransportEnter), 1 ms, the seat's attachment offset |
| C | `CMSG_FORCE_MOVE_ROOT_ACK` | our MovementInfo, flags `0x800` |
| C | `CMSG_MOVE_CHNG_TRANSPORT` 0x38D | our MovementInfo with flags `0xA00` and the seat's transport block |
| C | `CMSG_MOVE_SPLINE_DONE` | the same, the spline id |
| S | `SMSG_UPDATE_OBJECT` | our `PLAYER_FARSIGHT` = the vehicle, ... |
| C | `CMSG_FAR_SIGHT` 0x27A | u8 1 |
| C | `CMSG_MOVE_NOT_ACTIVE_MOVER` 0x2D1 | our packed guid and MovementInfo (still `0xA00`, the seat block) |
| C | `CMSG_SET_ACTIVE_MOVER` 0x26A | u64 the vehicle |
| C | `MSG_MOVE_HEARTBEAT`, `MSG_MOVE_FALL_LAND` | the vehicle's guid, flags2 `0x0002` |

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

## The spell click

`CGPlayer_C_InteractNpc` (`0x006DDBB0`) tries the spell click after every other NPC branch (UNIT_NPC_FLAGS
`0x4000..0x800000` first): `0x0071C570` - flag `0x01000000`, not `UNIT_FIELD_FLAGS_2 & 0x2000`, and with
`UNIT_FIELD_FLAGS_2 & 0x1000` only for a unit of our party or raid (`0x0052C8C0`, `0x00573200`; none in openwow).

## Checked in game (2026-11-17)

openwow as Owcastbar at Brill, `.npc add temp 28468`, `interact("Stampy")`: CMSG_SPELLCLICK, the vehicle became the
mover, Lua `1 1 true 1 Stampy`; held forward 2 s: Stampy went 16 yards with `MSG_MOVE_*` naming it (flags2 `0x2`);
`VehicleExit()`: the dismiss, our player the mover again, Lua `nil false nil`. Differences left from the original's
stream: our far sight switch went out before the seat's `CMSG_MOVE_CHNG_TRANSPORT` (the update arrived in the same
frame; the original's came 45 ms later), so our `CMSG_MOVE_NOT_ACTIVE_MOVER` had no seat block; an extra
`MSG_MOVE_STOP` after the exit spline; no `CMSG_STANDSTATECHANGE 0` after the unroot; no heartbeat and fall land for
the vehicle as it becomes the mover; the transport time.

## Spells

A vehicle's spells are on its pet bar (`SMSG_PET_SPELLS`); pressing one while we drive the vehicle casts it with the
vehicle as the caster: `CMSG_PET_CAST_SPELL` (`0x005D4210` -> `Spell_C_CastSpell`). Most are missile trajectories,
aimed by the vehicle's aim angle and power (docs/re/spell-rules.md "The missile trajectory"). Checked on the
Antipersonnel Cannon (`.npc add temp 27894`, `pet(1)`: Rocket Blast) against the original.

## Not done

The vehicle UI (the events above, `UnitVehicleSkin`, the vehicle action bar from `SMSG_PET_SPELLS` and
`GetBonusBarOffset` 5, the aim and power bars), our player drawn on the seat's attachment point with the seat's
animations, the vehicle's flags2 `NoJumping` (the client's check not found), other units' passengers
(`SMSG_MONSTER_MOVE_TRANSPORT` for them), the controller's shape for the vehicle, a vehicle mount (our player as the
vehicle, `SMSG_PLAYER_VEHICLE_DATA` is only kept), seat changes, a knockback for a vehicle we drive.
