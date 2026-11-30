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

### Forced collision height (T-0521)

`SMSG_MOVE_SET_COLLISION_HGT` (0x516) is a forced move like a speed change: packed guid, u32 counter, f32 height.
`Unit_HandleForcedMove` (`0x007307A0`) queues move event 0x3A (`0x006EE760`), `CGUnit_ApplyMoveEvent` stores it in
`CMovement +0xCC` (`0x006E9600`, the camera pivot floor and swim depth) and the event sends
`CMSG_MOVE_SET_COLLISION_HGT_ACK` (0x517): the same 41-byte layout as a speed ack — packed guid, counter,
`MovementInfo`, height. Ours keeps the height on `Session` and builds that ack with `buildSpeedChangeAck`; the
camera and collision code still use their own constants.

A vehicle becoming the active mover also sends `MSG_MOVE_HEARTBEAT` with Falling `0x1000`, flags2 2 and a zero-speed
jump block, then `MSG_MOVE_FALL_LAND` with flags 0 (`CGUnit_C_SetActiveMover` 0x00729010 -> move event 9
0x006ECCF0 -> 0x006EF860; the landing is 0x0073D4A0). Both name the vehicle, not our player, and carry no seat
transport block: 53 and 37 bytes in the Stampy capture.

### Compared with the original client (2026-10-13)

The original was driven through the hook's Lua channel (`MoveForwardStart()`, `JumpOrAscendStart()`,
`StrafeLeftStart()`, `TurnLeftStart()`, `ToggleRun()`, … — these work from `tools/orig-lua.sh`;
time a short action with an `OnUpdate` script, the channel itself has up to 200 ms latency) and its
packets captured. Our stream now matches it; the rules that came out of it:

- **Heartbeats** come 500 ms of client time after the previous movement packet, whatever it was,
  while moving or falling. **Turning on the spot sends none**: just `START_TURN_*` and `STOP_TURN`
  (with the new facing).
- **`fallTime` is sticky**: `MSG_MOVE_JUMP` has 0, packets in the air the time so far, `FALL_LAND`
  the whole fall (825 ms for a standing jump, i.e. 2 × 7.955547 / 19.2911), and **every later packet
  keeps that value** until the next fall. At login it is whatever the last fall was.
- A **standing jump** carries the facing's (cos, sin) and `xySpeed` 0; a running one `xySpeed` 7.
- **Walking off a ledge sends nothing** at the start of the fall: the next heartbeat (with Falling,
  zSpeed 0) or `FALL_LAND` reports it.
- When a key changes on the frame of a jump, the start packet goes first without Falling, then
  `MSG_MOVE_JUMP`.
- Releasing a key in the air sends `MSG_MOVE_STOP` with `Falling | 0x4000`: the original keeps its
  air momentum and marks the stop as pending (AzerothCore: `MOVEMENTFLAG_PENDING_STOP`). See "In the air".

## In the air (T-0060)

**The motion is frozen at take-off.** `CMovement_UpdateDirection` (0x00987EF0) is skipped while `Falling`, so the
direction of travel (+0x70/+0x74) and the speed (+0x8C, refreshed only on the ground) stay the take-off's. The
position is the fall start (+0x4C, `CMovement_BeginFall`) plus an offset for the time since (0x00987B50); while
falling that offset is a straight line, since its turning case requires `!Falling`. Turning in the air turns the
facing only.

**Keys in the air are noted, not obeyed** (start forward/backward 0x00988A20, strafe 0x00988B00, stop 0x0098C8D0, strafe
stop 0x0098BF9D):

| key change in the air | flags it sends | on landing |
|---|---|---|
| moving direction released (or forward + backward held) | the take-off's bits, `+ PendingStop 0x4000` (strafe: `0x8000`) | stops |
| another direction pressed while moving | `+ PendingForward 0x10000` / `Backward 0x20000` / `StrafeLeft 0x40000` / `Right 0x80000` | starts it |
| the same direction pressed again | the pending bit goes | — |
| any direction pressed after a **standing** jump (nothing moving) | applied at once: its bit, the jump block's direction = the facing, `xySpeed` = **walk speed** (`FUN_00987570(1)`), the fall time runs on | — |

The landing (0x006EB3B0) applies the pending bits in that order and clears `0x1FC000`; `MSG_MOVE_FALL_LAND`
carries the result. Captured from the original (`captures/2026-10-21-185848.owpk`, Owbot in Northshire,
`OnUpdate`-timed Lua, 60 fps):

```
A run, jump, release forward:  JUMP 0x1001  STOP 0x5001  HEARTBEAT 0x5001 (still moving)  FALL_LAND 0x0
B standing jump, then forward: JUMP 0x1000 xy 0   START_FORWARD 0x1001 xy 2.50 dir = facing
C run, jump, strafe left:      START_STRAFE_LEFT 0x41001 (straight on)   FALL_LAND 0x5
D run, jump, backward:         STOP 0x5001 (forward + backward = neither)  FALL_LAND 0x0
E run, jump, turn left:        START_TURN_LEFT 0x1011 o 334   STOP_TURN o 41, travel stays on 334
```

`PlayerController` keeps the take-off's velocity and direction bits (`MoveState::motion`); `MovementSender` puts
the motion's bits in the flags while airborne and derives the pending bits from keys against motion. `openwow
--keys` replays such a sequence online; ours matched A, B, C, D and E packet for packet (2026-10-21).

**FallingFar 0x2000** (FUN_0075CF80 for a free fall, 0x007617EA in the collision fall step): a fall without a jump
(zSpeed 0: walked off, teleported) once it has lasted 500 ms; a jump once it is more than 1/9 yard (0x00A1EA9C)
below where it started. Sticky until the landing. A teleport 60 yards up: heartbeats `0x3000` from fall time 500,
`FALL_LAND 0x0` at 2489.

**A rising jump that meets a ceiling restarts its fall** (T-0319). `CMovement_FallSweep` 0x00760FC0 has two out
flags: a walkable triangle the unit is over (`CMovement_IsWalkableContactUnder` 0x0075D340) lands it
(`CMovement_Land`), and the other restarts the fall: the motion going up, the time left to the jump's top
(`CMovement_TimeToJumpTop` 0x00986E80, zSpeed × −1/19.2911, less the fall time) not negative, the contact no further
than that time at the horizontal speed (+0x8C), and one of the sweep's contact planes the shape's top face
(`Collide_HasTopContactPlane` 0x0075DE40, n.z within 2^-20 of 1). `CMovement_FallMove` 0x007612B0 then (0x007617AB)
sets FallingFar, fall time 0, zSpeed 0 and the fall's start z here, drops the rest of the frame, keeps the
horizontal momentum, and sends `CMSG_MOVE_FALL_RESET` 0x2CA (0x006E9270 → `CGUnit_C_SendFallReset` 0x0071F2C0) when
the last movement packet it built had Falling (`+0xA30 & 0x80`, kept by `CGUnit_C_BuildMovePacket` 0x0071EF80) -
always the case after a jump or a knockback's ack. The original, 0.21 s and 4.5 yards up into a `.cast self 55473`
knockback under Northshire Abbey's entrance (capture 2026-11-10-095148, 77.213 s): flags 0x7001, fall time 0, the
jump block zSpeed 0, (−0.996, −0.091), 50; the next heartbeat 500 ms later, `FALL_LAND` at fall time 683. openwow
(2026-11-25, same spot and facing 3.233): the reset 0.17 s in at z 93.96 (93.82), 0x7001, fall time 0, zSpeed 0, the
heartbeat at 504, `FALL_LAND` at 715, z 89.32 (89.31); its momentum was already turned by a slide, (−0.914, 0.407) at
35.9 - the paths differ (T-0354). Ours applies FallSweep's gate as the client does (no test of the hit normal), on the ported sweep
(T-0548, T-0568; the abbey case is below and in docs/re/collision.md). `MovementSender` emits
`CMSG_MOVE_FALL_RESET` when `MoveState::fallReset` is set. openwow:
`PlayerController::moveInAir` / `restartFall`, `MoveState::fallReset`, `MovementSender` (sent after the jump
packets of the frame, and the heartbeat waits 500 ms after it).

**A turn starts from the facing before it**: `START_TURN_*` carries the facing the key was pressed at, `STOP_TURN`
the one reached.

Verified end to end on 2026-10-13: the server relayed all 70 packets of a bunny-hopping run from
`openwow` to the original client watching (`captures/2026-10-13-073557.owpk`), the original drew our
character where we were, and `openwow` ended with the original's character exactly where the
original's last packet put it.

## Server → our mover (needs an ack)

`NetClient_HandleForcedMove` `0x00732450` → `Unit_HandleForcedMove` `0x007307A0`:
`packedGuid, u32 counter`, then

| opcode | rest | our answer |
|---|---|---|
| `MSG_MOVE_TELEPORT_ACK` 0x0C7 | MovementInfo (the new position) | `MSG_MOVE_TELEPORT_ACK`: `packedGuid, u32 counter, u32 time` (byte-identical to the original's, 338.300 s in the capture above) |
| `SMSG_FORCE_RUN_SPEED_CHANGE` 0x0E2 | **`u8`**, float speed (the u8, when set, also stores the speed in `0x00CA11A4`) | `CMSG_FORCE_RUN_SPEED_CHANGE_ACK` 0x0E3: `packedGuid, u32 counter, MovementInfo, float speed` |
| `SMSG_FORCE_RUN_BACK_SPEED_CHANGE` 0x0E4, `SWIM` 0x0E6, `WALK` 0x2DA, … | float speed | the matching `_ACK` (opcode + 1) |
| `SMSG_FORCE_MOVE_ROOT` 0x0E8 / `UNROOT` 0x0EA | nothing | `CMSG_FORCE_MOVE_ROOT_ACK` 0x0E9 / `UNROOT_ACK` 0x0EB: `packedGuid, u32 counter, MovementInfo` |

**Rooted is a flag of our MovementInfo, not a session state** (T-0074). The client keeps it as Root (0x800) on its
mover: the root/unroot packets set and clear it, and after a map change it rebuilds the mover from our new create
block (SMSG_NEW_WORLD destroys every object), Root flag included. Session takes it from our create block too.
Measured 2026-10-21: Owtwo killed by Orgrimmar's guards (SMSG_FORCE_MOVE_ROOT on death), then `tele` to Goldshire -
the new create block came **without** Root and no unroot was ever sent for the old root, so a client that kept the
old state stayed frozen after it came back to life (the one-off of 2026-10-13).

A map change is `SMSG_TRANSFER_PENDING` 0x03F, then `SMSG_NEW_WORLD` 0x03E (`u32 map, Vec3,
float orientation`); the client loads the map and answers `MSG_MOVE_WORLDPORT_ACK` 0x0DC (empty),
after which the server sends every object again.

## Movement states the server imposes (T-0190)

**Our own mover** goes through the same dispatcher as root: `NetClient_HandleForcedMove` `0x00732450` →
`Unit_HandleForcedMove` `0x007307A0`. Each packet is `packedGuid, u32 counter` and nothing else; the state is the
opcode. The client sets or clears the flag on its mover, then acknowledges with its MovementInfo and a trailing
`f32` that is **1.0 when the state was applied and 0.0 when it was cleared** (AzerothCore reads it as a `u32`
`isApplied`; captured from the original in `captures/2026-10-11-185601.owpk`: the two set acks end `00 00 80 3f`,
all 45 clear acks `00 00 00 00`):

| opcode | effect on our MovementInfo | setter | our answer |
|---|---|---|---|
| `SMSG_MOVE_SET_CAN_FLY` 0x343 | set CanFly (0x01000000) | `0x006EF060` | `CMSG_MOVE_SET_CAN_FLY_ACK` 0x345, `packedGuid, u32 counter, MovementInfo, f32 1.0` |
| `SMSG_MOVE_UNSET_CAN_FLY` 0x344 | clear CanFly, Flying | `0x0098C240` | the same ack, `f32 0.0` |
| `SMSG_MOVE_WATER_WALK` 0x0DE | set WaterWalking (0x10000000) | `0x006EED70` | `CMSG_MOVE_WATER_WALK_ACK` 0x2D0, same layout |
| `SMSG_MOVE_LAND_WALK` 0x0DF | clear WaterWalking | `0x006EED70` | the same ack, `f32 0.0` |
| `SMSG_MOVE_SET_HOVER` 0x0F4 | set Hover (0x40000000), clear SplineElevation | `0x006EEEF0` | `CMSG_MOVE_HOVER_ACK` 0x0F6, same layout |
| `SMSG_MOVE_UNSET_HOVER` 0x0F5 | clear Hover | `0x006EEEF0` | the same ack, `f32 0.0` |
| `SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY` 0x33E | set flags2 0x4000 | `0x006EF150` (move event 0x38 in `0x006ED0F0`) | `CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK` 0x340, `packedGuid, u32 counter, MovementInfo, f32 1.0` |
| `SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY` 0x33F | clear flags2 0x4000 | `0x006EF150` (move event 0x39 in `0x006ED0F0`) | the same ack, `f32 0.0` |

The two flags2 packets (T-0465) are static RE only: `Unit_HandleForcedMove` 0x007307A0 → 0x006EF150 →
`CGUnit_ApplyMoveEvent` 0x006ED0F0 → `CGUnit_C_OnMoveEvent` 0x007413F0, with 0x340 in the same counter,
MovementInfo and trailing-float opcode sets as 0x345 (0x00990370 / 0x00990420 / 0x007151F0). AzerothCore never
sends them, so there is no capture; the ack layout is checked by doctest against the decompiled rules. See also
`docs/re/collision.md` for what flags2 0x4000 does to a flier's collision query.

The CMovement setters (flags at `+0x44`, flags2 at `+0x48`): flying `0x00989890` / `0x0098C240`, water walk
`0x009873F0`, hover `0x00987460`, feather fall `0x00987440`, root `0x0098C4F0` / `0x0098C550`, walk mode
`0x0098B0E0`, swim `0x00989660` / `0x0098BFF0`, gravity `0x0098B310`.

**Everyone else** (`NetClient_HandleSplineMove` `0x00741C30` → `Unit_ApplySplineMoveFlag` `0x00740BA0`) carries
**only the packed guid**: the client runs the matching CMovement setter on that unit (`net::splineMoveFlags`).
Masks below are read from the setters; PendingRoot is 0x00100000 (AzerothCore's `MOVEMENTFLAG_PENDING_ROOT`).

| opcode | effect |
|---|---|
| `SMSG_SPLINE_MOVE_ROOT` 0x31A / `UNROOT` 0x304 | already rooted: nothing. Falling and CMovement `+0xBC` == 0 (no active server spline, T-0297): set PendingRoot only. Else set Root and clear `0x00DFC0FF` (the keys, the pending key changes, PendingRoot, Ascending, Descending) / clear Root and PendingRoot |
| `SMSG_SPLINE_MOVE_FEATHER_FALL` 0x305 / `NORMAL_FALL` 0x306 | set / clear FallingSlow (0x20000000) |
| `SMSG_SPLINE_MOVE_SET_HOVER` 0x307 / `UNSET_HOVER` 0x308 | set (+ clear SplineElevation) / clear Hover |
| `SMSG_SPLINE_MOVE_WATER_WALK` 0x309 / `LAND_WALK` 0x30A | set / clear WaterWalking |
| `SMSG_SPLINE_MOVE_START_SWIM` 0x30B / `STOP_SWIM` 0x30C | set Swimming (+ clear Flying, SplineElevation) / clear Swimming, Ascending, Descending, and the pitch keys unless flags2 has AlwaysAllowPitching (0x20) |
| `SMSG_SPLINE_MOVE_SET_RUN_MODE` 0x30D / `SET_WALK_MODE` 0x30E | clear / set Walking |
| `SMSG_SPLINE_MOVE_SET_FLYING` 0x422 / `UNSET_FLYING` 0x423 | only with CanFly and no PendingRoot: set Flying (+ clear Swimming, Falling, FallingFar, SplineElevation) / clear Flying, Ascending, Descending, the pitch keys |
| `SMSG_SPLINE_MOVE_GRAVITY_DISABLE` 0x4D3 / `ENABLE` 0x4D4 | set / clear DisableGravity (0x400) |

### What CMovement `+0xBC` actually holds (T-0297)

It is a **pointer to the active server-spline state object**, not a transport flag. `FUN_009870F0` allocates it
through `FUN_0074B7B0` (`0x220` bytes, source `.\Movement_C.cpp:0xA7`, constructor `0x004D4EA0`) when the pointer
is null; `FUN_0074B7E0` destroys it (destructor `0x004D4F00`) from `0x0098B730`, `0x0098C670` and `0x0098C940`,
which store zero first. `FUN_0098C580` zeroes it on mover reset (caller `0x006EBD30`). `FUN_0098C770` fills its
`+0x20` (the spline's movement flags), `+0x24/+0x28/+0x2C/+0x30` (spline timing and id), spline data and the
`+0x204/+0x208` scales; it is called by `FUN_006EB680` (from `Unit_ApplyMonsterMoveSpline 0x0073C8E0`) and by
`FUN_0098C940` (which reallocates and copies the old state). `FUN_006F1520` (callers `0x0073C220`, `0x0073C260`,
applied movement blocks) allocates the state when the packet's flags have SplineEnabled `0x08000000`, and calls
`0x0098B730` to remove it otherwise.

Two readers tie it to the wire flag: `CMovement_FillMovementInfo 0x00987140` sets `0x08000000` only when
`+0xBC != 0 && (state+0x20 & 0x400) == 0`, and clears it otherwise; `CMovement_CurrentSpeed 0x00987570` takes the
spline's speed from `state+0x38 / state+0x2C` in the same case. OnTransport is a different flag (`0x200`) and is
written from the transport guid at CMovement `+0x8/+0xC` (`0x00987140`). Therefore `CMovement_SetRoot 0x0098C4F0`
means "root on landing only when the unit has no active spline", not "when it is off a transport".

`SMSG_DISMOUNT` 0x3AC (`0x00741A40`): `packedGuid`, nothing else. The handler does nothing unless the unit's
`+0x9C0` is set; then it clears that field, updates `+0xA30` and refreshes the unit. `+0x9C0` is the cached
`UNIT_FIELD_MOUNTDISPLAYID` (mount display, T-0297; see [stand-state.md](../re/stand-state.md)): a separate
vehicle kit at `+0xF5C` can hold the mount, in which case only `+0xA30 |= 0x10000000` is set. No movement flags
change. AzerothCore sends the packet from `Unit::Dismount`.

**In our client.** Session keeps the four states the server owns on our mover in one mask (`m_moverFlags`) and
merges it into every MovementInfo it sends (`MoverState::serverFlags`), so an ack and the next `MSG_MOVE_*` agree.
A new create block after a map change replaces the whole mask (`SMSG_NEW_WORLD` destroys every object, ours too).
Other units' flags change through `Object::applySplineMoveState`. For our own guid only the server-owned bits
are mirrored into the mask. `SMSG_DISMOUNT` is parsed and logged; `+0x9C0` is `UNIT_FIELD_MOUNTDISPLAYID`, which
`Session::mountDisplay` already reads, so no separate dismount state is kept and no movement flag changes.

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

### Our own mover on a server spline (T-0061)

When the guid is our own (Charge, a flight path) the server moves us. Captured from the original
(`captures/2026-10-21-203621.owpk`, Owshield charging a Young Wolf): two `SMSG_MONSTER_MOVE` for us
(spline ids 0x18C5B1 then 0x18C5B2 - the second replaces the first; type 0, flags 0, 449 ms, 4 points), **no**
movement packets while it runs, then at its end, in this order:

```
CMSG_MOVE_SPLINE_DONE 0x2C9   packed guid, MovementInfo, u32 splineId (the last one)
                              flags 0x1000 Falling, position = the path's last point, fallTime 0,
                              jump block zSpeed 0, (cos, sin) of the facing, xySpeed 0
MSG_MOVE_STOP                 the same MovementInfo
MSG_MOVE_FALL_LAND            flags 0 (4 ms later: the ground is right there)
```

The client starts a fall where the spline leaves it, and AzerothCore uses SPLINE_DONE for a flight path's next
node. Ours: `Session` remembers a spline with our guid and holds back the movement stream while it runs; the app
puts `PlayerController` where our object's spline estimate is (`followServerPath`, the keys do nothing) and at
the end `endServerPath` starts the fall and `Session::finishServerSpline` sends the two packets. Compared
live (2026-10-21, our client as Owshield): the same packets, sizes and flags. Our `FALL_LAND` fall time counts
the landing frame (100 ms at the debug build's 10 fps; the original sent 0).

### Knockback (T-0205)

`SMSG_MOVE_KNOCK_BACK` 0x0EF goes through the forced-move dispatcher (`Unit_HandleForcedMove` 0x007307A0) to
`CGUnit_HandleKnockBack` 0x0072D1B0: `packedGuid, u32 counter, f32 cos, f32 sin, f32 horizontal speed, f32 vertical
speed` (the jump block's sign: AzerothCore sends `-speedZ`, so up is negative). Before reading it the client stops
click-to-move (0x007272C0) and, while looting, closes the loot window with the release (`LootFrame_Close(1, 1, 0)`).
It queues move event 0x22 (0x006ECC80); the event loop (0x006EF860) drops it while the mover has flag 0x200, but
not while rooted, and runs `CMovement_KnockBack` 0x006E9FF0:

- swimming stops (`CMovement_StopSwim`), else flying stops (`CMovement_StopFlying`);
- Root becomes PendingRoot (rooted again on landing: 0x006E9A60 -> 0x0098B540 sets Root and clears the keys);
- CanFly 0x01000000 is cleared (AzerothCore sends `SMSG_MOVE_SET_CAN_FLY` again for a unit with a flying aura);
- `CMovement_StartJump(vertical speed)`, the direction of travel = (cos, sin), the air speed = the horizontal
  speed, flags `&= ~Backward`, `|= Forward | PendingStop`.

Then `CMSG_MOVE_KNOCK_BACK_ACK` 0x0F0, `packedGuid, u32 counter, MovementInfo`, in the same frame. Captured from the
original (`captures/2026-11-10-095148.owpk`, Owshield, `.cast self 55473` "Jump!", xy 50 z 25):

```
30.829 S>C SMSG_MOVE_KNOCK_BACK      ctr 1  cos -0.9996 sin -0.0288 xy 50 z -25
30.829 C>S CMSG_MOVE_KNOCK_BACK_ACK  ctr 1  flags 0x5001 (Forward|PendingStop|Falling), the position before, fall time 0,
                                     jump block = the packet's four floats as sent (53 bytes)
31.341 C>S MSG_MOVE_HEARTBEAT        0x5001, 25.0 yards on, z +10.09, fall time 500 (every 500 ms after)
33.031 C>S MSG_MOVE_FALL_LAND        flags 0 (the pending stop applied), fall time 2198
```

No `MSG_MOVE_JUMP`. The server relays the ack to everyone else as `MSG_MOVE_KNOCK_BACK` 0x0F1: the MovementInfo and
the same four floats, which the client reads (0x007187F0) and queues as the same event on that unit (0x006F0E30).

**Ours.** `Session` handles 0x0EF for our guid: it closes the loot window, moves Root to PendingRoot, drops CanFly
and holds the knockback; the app throws the player (`PlayerController::knockBack`: a jump with the packet's speeds
along its direction, Forward as the air motion) and `Session::finishKnockBack` sends the ack from that state and
resumes the movement stream without a jump packet. The jump block carries the packet's floats unchanged
(`MoveState::launch`). Landing with PendingRoot sets Root. For `MSG_MOVE_KNOCK_BACK` we place the unit from its
MovementInfo, which already carries the jump. Compared live (2026-11-10, Owcastbar, same spell): the same ack (53
bytes, 0x5001, the server's floats), heartbeats with 0x5001 and the jump block, 20.0 yards and z +8.46 at fall
time 400 (as the original's 50 yd/s, 25 up, gravity 19.29), FALL_LAND flags 0. Not done: a knockback for a unit
we do not control (the client makes it the active mover first, 0x00729010: vehicles); the forced pending stop
while forward is held (ours keeps running on landing, the client's stops; untested on the original); the click-to-
move stop (we have none). The fall restart the original showed there was a ceiling's
(above, T-0319); our abbey side-wall stall was T-0354.

Like-for-like repro (2026-11-26, T-0354): keep GM on (casts at an NPC work; casts at a player fail with
`SPELL_FAILED_BM_OR_INVISGOD`), teleport a temp creature to (-8849.51, -186.02, 89.31), target it, pin it with
`.npc set movetype stay`, stand at (-8848.54, -189.90, 89.31), re-target it and cast `.cast back 26230` (no `trig`;
`.revive` first if the character is a ghost). Both clients sent the same `SMSG_MOVE_KNOCK_BACK` floats, cos `8d 4a 78 3e` = 0.2425 and sin
`4e 5c 78 bf` = -0.9701, xy 50, z -15 (up). The original (capture `captures-orig/2026-11-26-161001.owpk`, 274.990 s)
sent `CMSG_MOVE_FALL_RESET` at 276.001 s from (-8848.63, -190.13, 89.97) and landed at 277.011 s at
(-8851.78, -189.29, 89.31). Our fixed client (capture `ours-pyramid.owpk`, knockback at 27.259 s) slides past the
door instead of stalling: heartbeat at 28.015 s (-8860.60, -195.12, 90.09), land at 28.091 s (-8861.84, -194.67,
89.31).
The old projection slide ended at the first zero-distance contact. The remaining gap is the ceiling contact: ours
never sends `CMSG_MOVE_FALL_RESET`, while the original resets at 276.001 s. Our guard requires -normal.z >= cos50
for a top-plane contact; the client's FallSweep (0x00760FC0) has no normal test, only the top-plane, rise-time and
contact-distance checks (trace: a top face at z 92.51 with normal.z +0.001). That divergence is left for a separate
task rather than tuned here. T-0548 traced the original's sweeps (2026-11-30, hook `OW_TRACE_SWEEP`): the cause was the sweep itself, which
T-0568 ported (docs/re/collision.md "The client's sweep, as ported"). The restart is the box's top meeting the abbey's
wall candelabra; it depends on the frame time (at 250 ms at (-8848.632, -190.128, 89.965) after 45 ms, at 1 ms at once
where the unit stands), and ours reproduces the original's sweeps up to it and the 1 ms run end to end.

## Placing remote units between packets

The client doesn't wait for packets to move things (`ow::object::Object::estimate`):

- **Spline**: the position along the path at `now - arrival`, linear by distance (TODO: the
  client's own evaluator, `FUN_006EB680`, for catmull-rom paths); facing = direction of travel,
  or the final facing angle once finished.
- **MovementInfo with direction flags** (players): dead reckoning from the packet's position by
  the flags and the unit's speeds (walk/run/back/swim, turn rate), for at most 2 s. Heartbeats
  every 500 ms correct it.
- The app snaps walking units to the ground it draws (`openwow`'s `UnitPresenter`).

## Swimming (T-0125)

Verified live on 2026-10-18 against the live server: walking into a lake sends
`MSG_MOVE_START_SWIM` (0x0CA) and walking out of it sends `MSG_MOVE_STOP_SWIM` (0x0CB), with
`SwimIdle`/`Swim`/`SwimBackwards` (AnimationData rows 41, 42, 45) playing in between.

**Where the water is.** `LiquidGrid` (`src/world/liquid_grid.{hpp,cpp}`) keeps what
`LiquidRenderer` throws away - the ADT MH2O instances of the loaded tiles (chunk origin, cell mask,
the height grid) and the WMO MLIQ grids with their placement. `surfaceAt(x, y)` answers with the
higher of the two candidates, interpolated bilinearly between the four vertices around the point -
the same interpolation the renderer builds its mesh from, so the two cannot disagree. The geometry
is the client's own: an MH2O vertex (r, c) sits at
`(chunk.x - (y + r) * kUnitSize, chunk.y - (x + c) * kUnitSize)` with `kUnitSize` 4.1667 yards
(`CMapChunk_CreateLiquids` @ 0x7C5690 for the ADT side, `CMapObjGroup_InitLiquidPositions` @
0x7C8C60 for the WMO side; see docs/re/liquids.md).

**The state machine** (`PlayerController::updateSwim`) is ours, from what the client does with the
answer:

| State | When |
|---|---|
| `Land` | no liquid, or the surface below the feet (a bridge over a lake) |
| `Wade` | the surface above the feet, but less than 1.9 yards above them (slower the deeper it is) |
| `Surface` | deeper: swimming, within 1/3 yard of the surface's ceiling (0.75 H under it, below), where rising jumps out |
| `Under` | swimming deeper (Space rises and the crouch key sinks, both at the swim speed, 4.72 y/s) |

Entering and leaving swimming use the client's two thresholds (0x00730D10, T-0236): with `depth` the liquid level
above the feet and `H` the unit's height (+0x854; we use the collision height, 2.031 for a human), swimming starts
at `depth > 0.75 H` (0x009E9EE4; 1.523) and stops at `depth < 0.75 H - 1/36` (0x00A3F854; 1.495). Starting calls
0x00721210, stopping 0x00721290 (not while flying, 0x2000000); crossing `0.4 H` (0x009F98D8) plays the splash
(0x0071CBA0 sound 0xC9). A swimmer then stays at the depth it has: there is no floating depth (T-0319, below).

**The packets.** `MovementInfo` carries `Swimming` (0x200000), `Ascending` (0x400000) and `Descending`
(0x800000) - AC's bits, `UnitDefines.h:378` - and, while swimming, the pitch float (radians, positive up).
The swim state has start/stop packets of its own, sent on the transition like every other direction:
`MSG_MOVE_START_SWIM` 0x0CA / `MSG_MOVE_STOP_SWIM` 0x0CB. The swim pitch comes from the view while steering
with the mouse (cameraDive, [camera.md](../re/camera.md#diving-cameradive-t-0237)) and goes out as
`MSG_MOVE_SET_PITCH` 0x0DB, throttled like `MSG_MOVE_SET_FACING` (the original sends one when steering
starts, captures/2026-10-14-130051.owpk at 766.854 s). `PitchUp` (0x40) / `PitchDown` (0x80) and
`MSG_MOVE_START_PITCH_UP` 0x0BF / `START_PITCH_DOWN` 0x0C0 / `STOP_PITCH` 0x0C1 belong to the pitch keys,
which we do not bind; until T-0237 we sent them from guessed view thresholds. Rising and
sinking are *not* packets: they ride along in the next heartbeat. Swimming counts as "moving" for
the heartbeat rule - without that the server never learns our depth.

**The swim motion is the client's** (T-0155): `CMovement_SwimStep` @ 0x00760B40 sweeps the unit
shape along the frame's whole motion, horizontal and vertical together; at a contact it moves up to
it, slides the rest along the contact plane and pushes off it by 0.001 (0x009E1134), and gives up
after five contacts. `CMovement_ExecuteMove` @ 0x00762E00 picks it when `CMovement_MovesVertically`
@ 0x0075EE00 says so (movement flags `& 0x2200000`, Swimming or Flying, via 0x0075EDA0); otherwise it
drops the motion's z. `PlayerController::moveSwimming` does the same, so the lake bed and walls stop
a swimmer. There is no lower depth limit: a dive ends on the bottom. There is no buoyancy either: the swim step
moves vertically only for Ascending/Descending and the pitch (forward along `(cos p cos f, cos p sin f,
sin p)`, `CMovement_ComputeDirection` @ 0x00987E30), so with no key held a swimmer stays
at its depth, near the surface too. The original (2026-11-25, Owcastbar in Lake Everstill, level 56.16) idled 3 s at
54.09 after rising there and 4 s at 54.56 after falling back in from a jump out (`START_SWIM` at 54.56), and swam on
at the same z both times; openwow now does the same (54.56 through 5 s and 3 s idle). Until T-0319 we settled a
swimmer near the surface 1.6 yards under it and computed a bob that nothing drew.

**The surface is a ceiling, and rising into it jumps out** (T-0318). While Swimming, `CMovement_GatherCollision`
0x0075F0A0 and `CMovement_GatherMoveCollision` 0x0075FF90 fill a second triangle cache (0x00ADBA54) with the world
query's liquid flag 0x20000 alone - every liquid: each chunk's MH2O instances (0x007A5A60 -> 0x007A3CF0) and the
WMO groups' MLIQ (map objects for flags & 0x30000) - and negate every plane, so the surfaces face down.
`CMovement_Sweep` 0x0075F9D0 sweeps a swimmer against that cache with its height times 0.75 (0x009E9EE4): the
surface stops the swimmer with the swim-start depth under water, feet at `level - 0.75 H`. `CMovement_SwimStep`
tries it only while the move has touched no world triangle yet (the decompile's `local_20`) and not for the states
0x006E9AD0 names (DisableGravity 0x400, flags2 0x4, a transport's flags); a liquid contact with Ascending set calls
`CMovement_Jump(1)`, any other slides along the surface like a wall.

The jump usually comes before that contact: `CGUnit_C_UpdateSwimState` 0x00730D10 (each frame, after the move),
for the active mover (0x004D43C0) swimming with Ascending, jumps once `depth - 0.75 H < 1/3` (0x00A12098) - through
`CGUnit_C_Jump` 0x0072EB80 (which closes the loot window; a mounted unit standing still sends
`CMSG_MOUNTSPECIAL_ANIM` 0x171 instead), `CGUnit_QueueJump` 0x006ECC20 (move event 10), `CMovement_Jump` at the swim
jump speed -9.096748. For Owtwo in Lake Everstill (level 56.16): `56.16 - 1.523 - 0.333 = 54.30`; the original
jumped at 54.33 and 54.31. On the way up the swim test can't restart swimming: 0x00986EA0 says a jump is still
rising (Falling, a jump speed, fall time under `zSpeed / -19.2911`), and the start waits for the fall back
(`START_SWIM` at 54.63 and 54.58, `level - 0.75 H` = 54.64). The key held through the jump doesn't ascend again (the
ascend starts on the key press); letting it go sends `MSG_MOVE_STOP_ASCEND` with Swimming alone.
`MSG_MOVE_JUMP` carries the take-off position: the client's jump runs between frames, before the next frame moves
the jumper (openwow: `MoveState::takeoffPosition`; at 30 fps our frame's air move had put it 0.3 higher).

openwow: `PlayerController::updateSwim` (the third-of-a-yard jump, no swim start while a jump rises),
`moveSwimming` (the ceiling, `World::liquidCollisionTriangles`), `swimJump`; `MovementSender` (the jump out is
`MSG_MOVE_JUMP` alone, the fall back in `MSG_MOVE_START_SWIM` alone, `ascendReleased`).

**What is ours.** The wading slowdown and the camera lift. The swim test itself is the client's (above). `Script_IsSwimming` @ 0x006124A0 reads the flag the test
sets, at `Player_C + 0xA30` (0x00730D10 writes it at `+0xA30`, `[0x28C]`). The two agree on the packets, which is
what the server sees. The server side is `UNIT_FLAG_SWIMMING` = 0x8000 in `UNIT_FIELD_FLAGS` (AC's
`Unit::SetSwim`), which we do not read yet - our depth is computed locally.

## Swimming and flying against the original (T-0203)

Captured 2026-11-02 from the original (`captures/2026-11-02-204223.owpk`, Owtwo, `owtest`; Zangarmarsh for flying,
Lake Everstill for swimming; 142 fps).

**Swimming.** Forward, rising and sinking all go at the swim speed (4.72 yards/s; 2.36 per 0.5 s heartbeat),
backward at the swim-back speed. Rising and sinking are packets of their own: `MSG_MOVE_START_ASCEND` (0x359,
Ascending 0x400000) and `MSG_MOVE_START_DESCEND` (0x3A7, Descending 0x800000); either ends with
`MSG_MOVE_STOP_ASCEND` (0x35A) - there is no stop-descend opcode. Idle in the water, at the surface or under it,
the original sends **no heartbeats**. Entering the water sends `MSG_MOVE_START_SWIM` alone (no ascend start,
even with the key held). Holding rise up to the surface **jumps out**: `MSG_MOVE_JUMP` straight from swimming
(no `STOP_SWIM`, no `STOP_ASCEND`) with z speed -9.10 (the swim jump speed, `CMovement_Jump` 0x009883F0) about
1.85 yards below the surface, and `MSG_MOVE_START_SWIM` again on falling back in (no `FALL_LAND`); why there, see
"The surface is a ceiling" above. openwow online (2026-11-16, debug build at ~30 fps, Owtwo at -9331.6 -2235.2 50,
held rise 3.5 s, sink 1.2 s, rise 3 s): `START_ASCEND`, `JUMP` at 54.36 and 54.41 with flags 0x1000 and the jump
block -9.0967 / the facing / 4.7222 as the original's, the heartbeat at 56.43 and 56.47 (the original 56.46, 56.45),
`START_SWIM` at 54.56 without `FALL_LAND`, `STOP_ASCEND` on letting go. Our jump heights differ by up to a frame's
rise (0.16 at 30 fps; the original ran at 142).

**Flying.** `.gm fly on`: `SMSG_MOVE_SET_CAN_FLY` -> `CMSG_MOVE_SET_CAN_FLY_ACK` (CanFly 0x1000000, float 1.0).
The jump key then takes off: `CMSG_MOVE_SET_FLY` (0x346; Flying 0x2000000, the pitch field present) and
`MSG_MOVE_START_ASCEND` in the same instant. Flying stays set in the air with nothing held (hovering: no
heartbeats). The speeds are the flight speeds: up and down 7.0, forward 7.0, backward 4.5. Keys combine into one
3D direction at that speed: forward with ascend (or descend) is 45 degrees, 4.95 + 4.95 yards/s. The pitch tilts
forward: at 0.218 rad the climb is 7 sin(pitch) = 1.51 yards/s. A descend with forward held stops as
`MSG_MOVE_STOP` then `MSG_MOVE_STOP_ASCEND`; a start as `START_DESCEND` then `START_FORWARD`. `.gm fly off` in the
air: `SMSG_MOVE_UNSET_CAN_FLY` -> the ack with Falling (0x1000, zero jump data), `MSG_MOVE_FALL_LAND` 0.3 s
later. Flying moves through `CMovement_SwimStep` as swimming does (`CMovement_MovesVertically` 0x0075EE00).
On foot it flies with the swim animations: `CGUnit_C_MoveAnimation` 0x00717050 gives the Swim set for Swimming or
Flying, and the chooser's fallback 0x0071E340 SwimIdle (41) for either - hovering, rising or descending
(openwow online 2026-11-16: 41 rising and hovering, 42 forward, 0 after `.gm fly off`; from the decompile, not
compared with the original's frames).

**Mouse steering (xdotool on the original's window).** Pressing the right button sends `MSG_MOVE_SET_PITCH` with
the camera's pitch (-0.175) when flying or swimming. A drag sends `MSG_MOVE_SET_FACING` at most every 100 ms (in
0.157 rad steps at 20 px per 50 ms), the pitch `MSG_MOVE_SET_PITCH` likewise; openwow's `MovementSender` uses the
same 100 ms interval.

**openwow online** (2026-11-03, `--keys` on land at Lakeshire, Owtwo, relwithdebinfo): the same take-off
(`SET_FLY` 0x03000000 + `START_ASCEND` 0x03400000 at one time), 7.0 up, 7.0 forward, 4.4-4.5 backward, the
descend/forward starts and the stop order as above. Our descent ends on the ground (66.18, where an offline player
lands), as the original's does: the 0.59 yards T-0203 noted were water. At (965.92, 8500.92) in Zangarmarsh the
original's descent stopped at 18.27 still descending, and after `.gm fly off` it fell to 17.37: the MH2O there is
at 18.3, and a flier's query takes the liquids as floors (`CMovement_CollisionQueryFlags` 0x0075E3D0 | 0x20000,
T-0081/T-0465; T-0319). The mouse cadence is the sender's (unit tests), not run
online with a mouse.

openwow: `PlayerController::updateFlight` (canFly from the session, the flight and swim speeds from the server),
`MovementSender` (CMSG_MOVE_SET_FLY, the ascend/descend packets in this order, no idle heartbeats).

## Open items

- `CMSG_MOVE_TIME_SKIPPED` (0x2CE): the original sends it every second under Wine (frame hitches);
  we don't.
- Swimming and flying are in (see above), with the jump out at the surface and the flying animations (T-0318).
  The swim animations are the decompile's (T-0318, `CGUnit_C_MoveAnimation` 0x00717050); the original's frames at
  Lake Everstill show the upright SwimIdle at the surface, but its playing animation is behind the model
  (`CGUnit_C_CurrentAnimation` 0x00717260) and was not read back.
- Transports for our own mover (T-0355); vehicles: docs/re/vehicles.md (T-0359). Knockback and our own mover following a server spline
  (Charge, a flight path) are in (above).
