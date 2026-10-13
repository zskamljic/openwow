# Movement: what the client sends and how it moves other units

Covers our own movement stream (`ow::client::MovementSender`), the server's messages to our mover
(`ow::net::parseForcedMove`), monster splines (`ow::net::parseMonsterMove`) and how remote units
are placed between packets (`ow::object::Object::estimate`). The MovementInfo body itself is in
[update-object.md](update-object.md); opcode → handler mapping in [opcodes.md](opcodes.md).

## MSG_MOVE_* (both directions)

`packedGuid + MovementInfo`, nothing else. The server relays a player's packets to everyone
around with the same opcode. All ~37 opcodes the client registers with `NetClient_HandleMove`
(`0x00741B60`) have this layout (`net::opcode::isMoveOpcode`).

### Jump block

When `flags & 0x1000` (Falling) the MovementInfo carries, after `fallTime`:

| field | notes |
|---|---|
| `float zSpeed` | **downward is positive**: a jump starts at `-7.955547` (`0x00AA33DC`), `-9.096748` while swimming (`0x00AA33E0`); `CMovement_Jump` `0x009883F0` → `CMovement_StartJump` `0x00988370` stores it at CMovement `+0xB8` |
| `float cos` | direction of horizontal motion at take-off (CMovement `+0x70`, `CMovement_ComputeDirection` `0x00987E30`, rotated for strafes by `0x00987EF0`) |
| `float sin` | CMovement `+0x74` |
| `float xySpeed` | horizontal speed at take-off, 0 for a standing jump |

**cos comes before sin on the wire.** AzerothCore (and TrinityCore) call these `sinAngle, cosAngle`
in that order, which is backwards: a heartbeat from the original client while falling, facing
3.1415901, carries `-1.0` then `2.5e-6` (`captures/2026-10-11-185601.owpk`, 341.301 s).

### What we send (MovementSender)

| event | opcode |
|---|---|
| forward / backward pressed, released | `MSG_MOVE_START_FORWARD` 0x0B5 / `START_BACKWARD` 0x0B6, `MSG_MOVE_STOP` 0x0B7 |
| strafe | `START_STRAFE_LEFT` 0x0B8 / `RIGHT` 0x0B9, `STOP_STRAFE` 0x0BA |
| keyboard turn | `START_TURN_LEFT` 0x0BC / `RIGHT` 0x0BD, `STOP_TURN` 0x0BE |
| walk toggle | `MSG_MOVE_SET_WALK_MODE` 0x0C3 / `SET_RUN_MODE` 0x0C2 |
| jump | `MSG_MOVE_JUMP` 0x0BB (Falling, fallTime 0, zSpeed -7.955547) |
| walked off a ledge | `MSG_MOVE_HEARTBEAT` with Falling and zSpeed 0 |
| landed | `MSG_MOVE_FALL_LAND` 0x0C9 |
| mouse turn | `MSG_MOVE_SET_FACING` 0x0DA, at most every 100 ms, when the facing moved > 0.02 rad |
| anything moving | `MSG_MOVE_HEARTBEAT` 0x0EE every 500 ms (the original's interval in captures) |

`time` is the client's millisecond clock, the same one `CMSG_TIME_SYNC_RESP` reports (the original
uses `OsGetAsyncTimeMs`, time since boot; any monotonic clock works as long as both agree).
The start/stop details above are not yet compared against the original client walking (see the
open items).

## Server → our mover (needs an ack)

`NetClient_HandleForcedMove` `0x00732450` → `Unit_HandleForcedMove` `0x007307A0`:
`packedGuid, u32 counter`, then

| opcode | rest | our answer |
|---|---|---|
| `MSG_MOVE_TELEPORT_ACK` 0x0C7 | MovementInfo (the new position) | `MSG_MOVE_TELEPORT_ACK`: `packedGuid, u32 counter, u32 time` (byte-identical to the original's, 338.300 s in the capture above) |
| `SMSG_FORCE_RUN_SPEED_CHANGE` 0x0E2 | **`u8`**, float speed (the u8, when set, also stores the speed in `0x00CA11A4`) | `CMSG_FORCE_RUN_SPEED_CHANGE_ACK` 0x0E3: `packedGuid, u32 counter, MovementInfo, float speed` |
| `SMSG_FORCE_RUN_BACK_SPEED_CHANGE` 0x0E4, `SWIM` 0x0E6, `WALK` 0x2DA, … | float speed | the matching `_ACK` (opcode + 1) |
| `SMSG_FORCE_MOVE_ROOT` 0x0E8 / `UNROOT` 0x0EA | nothing | `CMSG_FORCE_MOVE_ROOT_ACK` 0x0E9 / `UNROOT_ACK` 0x0EB: `packedGuid, u32 counter, MovementInfo` |

A map change is `SMSG_TRANSFER_PENDING` 0x03F, then `SMSG_NEW_WORLD` 0x03E (`u32 map, Vec3,
float orientation`); the client loads the map and answers `MSG_MOVE_WORLDPORT_ACK` 0x0DC (empty),
after which the server sends every object again.

## SMSG_MONSTER_MOVE (0x0DD) and _TRANSPORT (0x2AE)

A spline, **not** a MovementInfo. `NetClient_HandleMonsterMove` `0x0073F590` reads the guid
(for 0x2AE also the transport's packed guid and a u8 seat), a u8 (always 0 in captures), and hands
the rest to `Unit_ApplyMonsterMoveSpline` `0x0073C8E0`:

```
Vec3   start
u32    splineId
u8     type         0 normal, 1 stop, 2 facing spot, 3 facing target, 4 facing angle
       [type 2: Vec3 | 3: u64 guid | 4: float angle]
-- nothing below for type 1 (stop) --
u32    flags        0x800 parabolic, 0x2000 flying, 0x40000 catmull-rom, 0x80000 cyclic, 0x200000 animation
       [flags & 0x200000: u8 animation, u32 start time]
u32    duration     ms for the whole path
       [flags & 0x800: float vertical acceleration, u32 effect start time]
u32    count
points
```

Points: with `flags & 0x42000` (flying or catmull-rom), `count` full Vec3s. Otherwise the
**destination** as a Vec3 followed by `count - 1` packed offsets for the intermediate points,
in path order. `Spline_UnpackOffset` `0x007152B0`: `x` = bits 0..10, `y` = 11..21, `z` = 22..31,
each sign-extended and multiplied by 0.25 (`0x009E8CE4`); the point is
`(start + destination) / 2 - offset`. Verified on a real packet (`tests/movement_test.cpp`).

The same spline can arrive inside a LIVING update block (`readSpline`): there the point list is
the whole path, start included, with `timePassed`.

## Placing remote units between packets

The client doesn't wait for packets to move things (`ow::object::Object::estimate`):

- **Spline**: the position along the path at `now - arrival`, linear by distance (TODO: the
  client's own evaluator, `FUN_006EB680`, for catmull-rom paths); facing = direction of travel,
  or the final facing angle once finished.
- **MovementInfo with direction flags** (players): dead reckoning from the packet's position by
  the flags and the unit's speeds (walk/run/back/swim, turn rate), for at most 2 s. Heartbeats
  every 500 ms correct it.
- The app snaps walking units to the ground it draws (`openwow`'s `UnitPresenter`).

## Open items

- Capture the original client walking, strafing, jumping and steering with the mouse, and diff
  its packet stream against ours (opcode order, `fallTime` on `FALL_LAND`, Falling vs
  Falling|FallingFar for ledge falls, `SET_FACING` cadence).
- `CMSG_MOVE_TIME_SKIPPED` (0x2CE): the original sends it every second under Wine (frame hitches);
  we don't.
- Swimming, flying, transports, vehicles, knockback (`SMSG_MOVE_KNOCK_BACK`), our own mover
  following a server spline (taxi, charge).
