# Transports: how the client moves ships, zeppelins and elevators

Read from the 3.3.5a (12340) client for T-0355. Reimplemented in `ow::world` (`transport_motion.hpp`):
`TransportPath`, `TransportAnimation`, `CatmullRomSpline`. Symbol rows: `re/symbols/functions.tsv`.

The server never streams a transport's position. A transport's create block carries UPDATEFLAG_TRANSPORT
(a u32 time) and the client moves the gameobject itself every frame from client data.

## The time

`CGGameObject_C_Ctor` (0x00714250) stores `GO+0x200 = transport time - now`, now being the local
`OsGetAsyncTimeMs` when the block was processed (create record +0x2C0). Every frame the handlers use
`GO+0x200 + now`, that is the server's time plus the time since the packet arrived. With AzerothCore the
time in every ship's create block is the server's world clock (the same value for all of them in one
packet); for Undercity's elevators it is another clock (14228 in the same packet).

## Gameobject handlers

`CGGameObject_C_Ctor` picks a per-type handler (at GO+0x1A0) by GAMEOBJECT_BYTES_1 byte 1:

| Type | Handler ctor | vtable | Setup | Per frame |
|---|---|---|---|---|
| 11 TRANSPORT (elevators) | 0x00713820 | 0x00A34808 | `Transport_Init` 0x00711F20 | `Transport_Place` 0x007139E0 (slot 35) |
| 15 MO_TRANSPORT (ships, zeppelins) | 0x007141D0 | 0x00A348C0 | `MoTransport_Setup` 0x00711B50 (slot 30) | `MoTransport_Place` 0x007134A0 (slot 35) |

The gameobject's world matrix lives at GO+0x1A8 (vtable +0xC4, 0x00712EE0); `Transport_GetMatrix`
(0x0074B430) fetches it by GUID for passengers (`Passenger_LocalToWorld` 0x004F4460 and back 0x004F4500).

Gameobject data ids go through `FUN_00746190(type, id)`: for type 15, 0x23 is data0 (TaxiPath id), 0x24
data1 (speed, yd/s), 0x2B data2 (acceleration, yd/s²), 0x63 data5 (TransportPhysics row), 0x80 data8
(can be stopped).

## The gameobject stats query at create (T-0520)

Every created gameobject asks for its `GameObjectStats.dbc` record, not just transports.
`ClntObjMgr_PostInitObject` (`0x004D63B0`) case 5 dispatches to `CGGameObject_C_PostInit` (`0x00712F30`),
which calls the gameobject cache `FUN_0067BD40` (`0x0067BD40`) with `OBJECT_FIELD_ENTRY` and the create
block's guid; `CGGameObject_C_ResolveStats` (`0x00713130`) repeats it on activation when `GO+0x1A4` is
unset. The cache is the same pattern as the creature cache (`DBCache_GetRecord` `0x0067D0D0`): an entry
already read returns its record, a missing one gets `CMSG_GAMEOBJECT_QUERY` through
`DBCache_SendQueryWithGuid` (`0x00668A20`), and later objects of that entry only add callbacks
(`FUN_00712AE0`, storing the answer at `GO+0x1A4` through `FUN_00712400`). So a create batch sends one
query per distinct entry, in block order, naming the guid of the first object of that entry. The
Lakeshire login capture has 39 such queries: 17 transports plus 22 ordinary gameobjects. Ours now does
the same in `Session::askForCreatedObject`; `tests/query_cache_test.cpp` covers the batch order and
cache dedup.

## Ships and zeppelins (type 15): TransportPath

`MoTransport_Setup` calls `TransportPath_Init` (0x007F92F0: path id, speed, acceleration, physics row),
which builds the path (`TransportPath_Build` 0x007F90F0), then `TransportPath_SetPeriod` (0x007F7FC0)
with **GAMEOBJECT_LEVEL**: the server's period replaces the computed sum and becomes the last segment's
end.

### Building

TaxiPathNode.dbc rows (0x2C bytes: +4 path, +8 index, +0xC map, +0x10 xyz, +0x1C flags, +0x20 delay
seconds, +0x24 arrival event, +0x28 departure event) are found with a lower-bound search on the path id
(0x007F7AD0; the file is sorted by path) and read in file order:

- A new **segment** (0x1E4 bytes) starts at the first node, at a node on another map, and after a node
  with flag 1 (teleport).
- A node with flag 2 is a **stop** (point index, delay × 1000), except on a segment's first point.
- Each segment's points become a catmull-rom spline (below); its first and last points only shape the
  ends, so the transport never visits them.

`TransportPath_BuildSegment` (0x007F8660) times the legs between stops, with v the speed, a the
acceleration, ramp time v/a over ramp distance v²/2a:

| Leg | Time (s) |
|---|---|
| segment start to the first stop (the transport arrives at full speed) | one ramp: d ≤ ramp distance: √(2d/a); else (d − ramp distance)/v + v/a |
| stop to stop | two ramps (0x007F7A60): d/2 ≤ ramp distance: 2√(d/a); else (d − 2 · ramp distance)/v + 2v/a |
| last stop to segment end | one ramp |
| a segment without stops | d/v |

Each leg is rounded to ms (FISTP). A stop's entry is {arrival time, distance, delay}; the list ends with
an entry for the segment end. A stop on the last point is dropped, but the list keeps its size (the
unfilled entries stay zero). Arrival and departure events go into a list at path +0x20 ({time, event id} pairs, count +0x1C, capacity
+0x18). None of Evaluate, Update, Place or the state-change slot reads it, and no TaxiPathNode row of the 30
transport paths in the world database (gameobject type 15 data0) has an arrival or departure event (T-0360), so
ours keeps nothing.
Segment start = the running total; total += the end entry's time; all stop times are made absolute.

### Evaluating

`TransportPath_Evaluate` (0x007F82B0), called by `MoTransport_Place` with `GO+0x200 + now`:

1. t = (time + path+0x38) % period (`TransportPath_WrapTime` 0x007F7840), or the stop time while a stoppable
   transport is halted (below, "Stoppable transports").
2. The first segment with t < its end (none: everything stays zero).
3. Over the stops: before a stop's arrival, that leg; inside its delay, stopped there (animation 0); else
   the next leg starts at its departure.
4. The leg's distance by its kind: the first leg (into a stop) `TransportPath_FirstLeg` 0x007F7660 (full
   speed 0xA3, then slowing 0xA4); a middle leg `TransportPath_MiddleLeg` 0x007F76F0 (speeding up 0xA2,
   cruise, slowing); the last leg after a stop, speeding up then cruising; no stops, constant speed.
   The cruise and slowing formulas use the full ramp time and speed even on legs too short to reach them.
5. The spline at distance / length, clamped; facing = atan2(−dy, −dx) of the direction there (FXCH
   before FPATAN at 0x007F85DA: the model faces backwards along the path).
6. With a TransportPhysics row (path +0) and both angle outputs, the rock (`TransportPath_Physics` 0x007F7DD0,
   below): the wave added to z, an x and a y rotation. The current speed it needs comes from the leg functions
   (their fifth argument): 0 at a stop, v cruising, a·elapsed speeding up, a·ramp − a·slowing slowing down.

`MoTransport_Place` then builds the matrix (translate, rotate z by the facing, then y by Evaluate's tenth argument
and x by its ninth, each multiplied onto the left in row-vector form: column form T·Rz·Ry·Rx),
packs the rotation, and plays the animation (0xA2..0xA4 are AnimationData ids) on the model. A pose on
another map than ours moves nothing. It stores the evaluated `GO+0x200 + now` at `handler+0x30`
(`param_1[0xc]`), after that map check; `handler+0x1C..+0x28` is the last position and `handler+0x40`
embeds the `TransportPath` itself (not a pointer: `0x007134F6 LEA ECX,[EDI+0x40]`).

### Original-client check (T-0356)

`OWGOAT <guid> <time>` (docs/re/hook.md) calls the original's `TransportPath_Evaluate` on that embedded
path at an exact time. Entry 181689 (path 737, guid `0x1fc000000000000b`, period 214543) is at map 571
through 103600 ms and map 0 from 103610 ms; the latter pose is (2306.9377, 554.0907, 134.0596). Its
samples at 109052 / 211554 / 1700010 ms are (2218.4438, 479.0909, 118.2234),
(2110.5178, 493.1816, 114.0481) and (2009.9175, 369.0672, 94.4157): our `TransportPath` matches them to
0.001 yd. AzerothCore's create at 103290 and its 211554 position (2114.5, 495.8, 114.9) are 320 ms and
4.8 yd off the client, so the wide bounds in `tests/transport_motion_test.cpp` are the server's error,
not ours. Entry 176231 (path 292) likewise matches to 0.001 yd in x/y; its z differed by up to 0.27 yd
until the TransportPhysics rock was reimplemented (T-0360, below), after which it matches to 0.0001 yd.

### The rock (TransportPhysics, T-0360)

`MoTransport_Setup` (0x00711B50) looks the row up by data5 in TransportPhysics.dbc's id index (0 or a missing id:
none). Row fields (byte offsets): +4 WaveAmp, +8 WaveTimeScale, +0xC RollAmp, +0x10 RollTimeScale, +0x14
PitchAmp, +0x18 PitchTimeScale, +0x1C MaxBank, +0x20 MaxBankTurnSpeed, +0x24 SpeedDampThresh, +0x28 SpeedDamp.
The 3.3.5a file has rows 1 (nine ships, e.g. 176231), 21 and 61 (the Icecrown gunships and zeppelin).

`TransportPath_Physics` (0x007F7DD0; args speed, facing, distance, segment, 0, local time, position, x out, y out):
- Speed: ≤ 0 skips the turn estimate (turn 0). Else below 0.15·threshold (0x009F23D4) it counts as 0; up to
  0.3·threshold (0x009E2EBC) it fades in as f²·speed, f = (speed − low)/(high − low).
- Turn: from the facing, four points **behind** (distance − i·speed·0.45 for i = 1..4, 0x00A24020, clamped to 0,
  over the segment length, clamped to [0, 1]): the spline's raw tangent there (`0x004C3920` mode 1 → vtable slot 4
  `0x004C42C0`: SpanAt + Tangent, no chord fallback), atan2(−y, −x); each change previous − angle wrapped into
  [−π, π], times 20/9 (0x00A42050), summed; the sum times 0.2 (0x009E8D84).

`0x007F7B30` (time, damped speed, turn, position, x out, y out):
- Damping: speed < threshold → s = √(speed/threshold), damp = (1 − SpeedDamp)·s² + SpeedDamp; else 1.
- Each motion: period = trunc(6283.1855 / TimeScale) ms (0x00A4204C, FISTP with the truncating control word,
  skipped when |TimeScale| < kAngleEpsilon), phase = (time % period)·2π/period.
- z += sin(phase)·WaveAmp·damp. x rotation = (sin(phase + 0.5)·RollAmp + MaxBank/MaxBankTurnSpeed · turn clamped
  to ±MaxBankTurnSpeed)·damp. y rotation = sin(phase + 0.2)·PitchAmp·damp.

Ours: `TransportPath::rock`, the angles in `Pose::roll` (x) and `Pose::pitch` (y), drawn by
`ObjectPresenter::shipPose`. **Checked against the original (2026-11-30):** `OWGOAT 0x1fc0000000000004 <t>` at 35
times (13 + k·6577 ms across the period, both maps, both stops) match to 0.002 yd, facing 2e-5, angles 1e-4 (the
hook prints four decimals; `tests/transport_motion_test.cpp`); `OWGO`'s matrix at the used time 23581480 equals
T·Rz(facing)·Ry(y)·Rx(x) from the same time's OWGOAT.

### Stoppable transports (data8, T-0360)

Only the Icecrown Citadel / Isle of Conquest gunships (195121, 195276, 201580..201599, 201811, 201812, 201834)
set data8; none is reachable on the test server without spawning one (a world-DB change), so this part rests on
the decompile and doctests. Path state: +0x34 stop time, +0x38 time offset, +0x3C halt asked, +0x3D halted,
+0x3E cleared with them (not read here).

`MoTransport_Update` (0x007100D0, from the per-frame slot 34 `0x00710190` and from Setup), with data8 set,
time = GO+0x200 + now:
1. `0x007F8120` (time, GAMEOBJECT_DYNAMIC high u16 × 1/65535 (0x00A339E0)): target = round(period × progress)
   (FISTP, nearest); the offset is set so (time + offset) % period = target (`0x007F78C0` arithmetic). So the
   server's progress places the transport every frame.
2. GAMEOBJECT_DYNAMIC low u16 & 0x10: `0x007F80A0` halts at once, unless halted: stop time = the departure of the
   stop that local time − 1 is before; asked = halted = 1.
3. Else `0x007F8000` (time, state == 1): nothing if the request is unchanged. With the request set: stop time =
   the departure of the stop ahead of (offset + time). Cleared while halted: the departure ahead of stop time − 1
   becomes now (offset moved, `0x007F78C0`). Either way halted = 0 afterwards.
4. `MoTransport_Place` (slot 35) with window 0: `TransportPath_WrapTime` halts when local time is in
   (stop time, stop time + window] (`0x007F77D0`; equal ends match only themselves), so with window 0 only at
   exactly the stop time.

"The stop ahead" (`0x007F7D30`): the first segment whose end is after the time and that has stops, its first stop
whose departure (arrival + delay) is after it; none: segment 0's first entry. The type's state-change slot 12
(`0x007101C0`, old and new state) calls `0x007F8000` with handler+0x30 (the last placed time) and new == 1 (twice,
toggled, when old == new). Ours: `TransportPath::followProgress`, `stopNow`, `requestStop`, `latchStop`,
`localTime`, run from `ObjectPresenter::stopShip` (the state change seen at the next frame).

### The spline

vtable 0x009E2F28, at segment +4; 25 points inline then on the heap (+0x13C), count +0x144, span lengths
+0x148, smooth flag +0x1C0 (always 1 for ship paths, set at 0x007F8FA0).

- Basis 0x00AC37B8 (per control point j, ((b0 t + b1) t + b2) t + b3): {−½, 1, −½, 0}, {1½, −2½, 0, 1},
  {−1½, 2, ½, 0}, {½, −½, 0, 0}; its derivative at 0x00AC37F8.
- Span k (points k..k+3, running from point k+1 to k+2) is measured as a 20-step chord sum (0x004C3B10,
  step 0.05). AzerothCore uses 3 steps (`Spline.h` STEPS_PER_SEGMENT).
- `CatmullRomSpline_NodeDistance` (0x004C3720): the spans before node − 1.
- `CatmullRomSpline_Evaluate` (0x004C43B0): arc length to span and t (0x004C3BD0); the position; the
  direction is the unit tangent when its dot with the chord p[k+1]→p[k+2] is at least ½, else the chord.

### Checked against the server

`tests/transport_motion_test.cpp` takes AzerothCore's create blocks from our captures (`owtool pkt
gameobjects`, which prints the transport time, GAMEOBJECT_LEVEL and the gameobject query data). Nine of ten
routes put the transport within 0.01–2.2 yards of the server's position at the block's time, and the
computed periods are within 0.3% of GAMEOBJECT_LEVEL. The Undercity–Vengeance Landing zeppelin (path 737,
short and curved in 3D, never at full speed) disagrees: the server's map change comes 320 ms before ours.
AzerothCore's 3-step span lengths account for about 70 ms of that, and it times legs with its own keyframe
model. Which one matches the original client is open (T-0356).

## Elevators (type 11): TransportAnimation

`Transport_Ctor` (0x00713820) takes the gameobject entry's TransportAnimation.dbc rows (0x1C bytes: +4
entry, +8 time ms, +0xC xyz offset, +0x18 sequence) and TransportRotation.dbc rows (+4 entry, +8 time,
+0xC quaternion x, y, z, w), both by lower-bound search (0x0070C8C0, 0x0070C930). In the 3.3.5a data
every entry's keys start at 0 and rise (82 entries), and both files are sorted by entry.

- Time (`TransportAnimation_LocalTime` 0x00710640): with GAMEOBJECT_LEVEL 0, `time % last key time`. With
  any other value it is a stop-driven elevator (T-0360, reimplemented): GAMEOBJECT_LEVEL is the stop's
  time and GAMEOBJECT_DYNAMIC's high u16 / 65535 the progress the server has already reached.
- Offset (`TransportAnimation_Offset` 0x0070DAA0): linear between the keys spanning the time (the search
  goes forward from the key used last, +0x48), turned by GAMEOBJECT_PARENTROTATION (`Matrix3_FromQuaternion`
  0x004C5100, rows the rotated axes). A new key's sequence starts that animation on the model.
- Rotation (`TransportAnimation_Rotation` 0x0070DC10): fewer than 2 keys, the gameobject's own; else a
  slerp (0x00982460) between keys, where a key wrapping to key 0 ends at the translation's period. The
  call passes the parent rotation as a fifth argument the slerp does not read; unconfirmed.
- `Transport_Place` puts the gameobject at its position plus the offset. When more than 250 ms passed
  since the last frame it first sets the last position (handler+0x20..+0x28) to the pose 250 ms back (or the
  stop time when a stop-driven elevator is still before it) and clamps dt to 250; both only feed the passenger
  sweep `Transport_SweepPassenger` (0x00760720), which is not ported, so neither is the step back (T-0592).

### Stop-driven elevators (T-0360)

A type-11 gameobject with a nonzero GAMEOBJECT_LEVEL waits at one end of the animation and moves only
when its GO state changes. The type-11 handler keeps three fields: `+0x38` the state its clock was
started for, `+0x5C` the transport time of that start, and `+0x60` a nonzero resume while a change is
under way.

- `Transport_Init` 0x00711F20 stores the create state at `+0x38`, then `FUN_007105D0` 0x007105D0 sets
  `+0x5C = time − ROUND(progress / 65535 × legTime(state))`, progress being GAMEOBJECT_DYNAMIC's high
  u16. `FUN_00710570` 0x00710570 gives `legTime`: 0 without keys, the last key time with level 0,
  `level` in state 0, and `lastKeyTime − level` otherwise (u32 wrap). A negative leg time has 2^32
  added before the float multiply (`0x009E23AC`, `0x00A339E0`).
- `TransportAnimation_LocalTime` 0x00710640: with `t = time − +0x5C`, add `+0x60` when the current
  state equals `+0x38`, otherwise use `+0x60 − t` when `t < +0x60` and 0 when it is not. State 0 clamps
  to `level` (the far end); other states add `level` and zero the time at the last key (the near end).
  Each resting state therefore holds an end of the animation.
- The state-change callback `FUN_00710820` 0x00710820 (type-11 vtable 0x00A34838, slot +0x30) measures
  how much of the old leg has run via `FUN_00710780` 0x00710780. Below 0.95 (`0x00A0FF44`) it keeps
  `+0x38`, sets `+0x5C = now` and `+0x60 = ROUND(legTime × fraction − 0.5)` (`0x00ADA96C`), running
  that part of the leg back; from 0.95 it starts the new state's leg at `now`.
- `TransportAnimation_Pose` 0x007106D0 sees the reversed leg reach its end (local time `level` in state
  0, 0 otherwise) and calls `FUN_0070DA40` 0x0070DA40: it stores the new state at `+0x38`, clears
  `+0x60` and rests the clock at that end.

`Transport_LocalTime` 0x00713990 (slot +0xA4) passes the current GO state to the local-time function;
that is the time our movement packets carry while riding.

Reachable instance: Ulduar's Tram, entry 194675 (spawn guid 34057, map 603). Its template pauses for
66000 ms, its DBC animation lasts 128333 ms (the far end at local 66000), and the create block captured
2026-11-26 sends state 1, transport time 0, level 66000, dynamic 0xffff0000. Full progress rests it at
key 0; activating it (state 0) starts the 66000 ms leg to the far end. `tests/transport_motion_test.cpp`
checks the arithmetic with synthetic keys and the tram's create values against the client data.

Undercity's elevator 20649 (create z 14.7) runs from z −40.8 to 55.7, the city's two floors where the
server places the other cars; its create blocks use level 0, so it takes the looping branch above.

## Drawing them (T-0357)

`ow::app::ObjectPresenter::transportPose` places both kinds every frame: type 11 at its position plus the
animation's offset, with the rotation keys' rotation or its own; type 15 at the path's point, turned about z by
the facing (no physics pitch or roll). A WMO display (ships, zeppelins) is a movable WMO
(`World::addMovableWmo`): its doodads (set 0) move with it and stay out of the collision queries until riding
is done (T-0358); the WMO's own collision moves with it. Its group liquids are not drawn (none seen). An M2
display (Undercity's cars and gates) goes through the gameobject model path. A type-15's path comes from its
GameObjectStats record (CMSG_GAMEOBJECT_QUERY asked as the transport is created; when the client sends that
query is not read yet).

**The time is the packet's arrival time.** `NetClient_HandleUpdateObject` (0x004D73A0) hands its time argument
(the time `NetClient::HandleData` got) to `ClntObjMgr_ReadUpdateBlocks`, and that is the `now` the gameobject
constructor subtracts. Using the time the handler ran instead put our Undercity elevators 3-7 s behind the
original after a debug world load (the packets wait in the queue meanwhile). Checked 2026-11-13: the gate
20650 (the 4.65-yard lift in front of 20649's car at the ruins landing) up from phase -0.1 to 4.15 s in ours,
-0.5 to 4.0 s in the original at the same moments (14 frames, 2 s apart). The Orgrimmar zeppelin (164871)
seen docked at the Tirisfal tower for its 60 s stop and leaving (ours only).

## Riding them (T-0358)

A unit's `CMovement` keeps its transport GUID at `+0x8` (seat `+0x4A`); while it is set, the position `+0x10` and
facing `+0x20` are in the transport's frame (the gameobject's matrix GO+0x1A8). `Passenger_LocalToWorld` (0x004F4460)
gives the world position, `FUN_004F42A0` the world facing (the transport's facing, `FUN_0074B590`, plus ours,
normalized by `FUN_004C5090`).

**Collision.** `CMovement_GatherMoveCollision` (0x0075FF90) on a transport turns the position and the motion into the
world, queries the world there, and turns the cache's triangles back into the transport's frame (the inverted matrix
`FUN_004C2FC0`); the moves run in that frame. The cache (0x00ADBA34) keeps a GUID per triangle beside it (`+0x18`,
0x00ADBA4C): a map object's triangles get the WMO def's GUID (`+0x148`, by `FUN_00782740` from `FUN_007A55E0`), a
doodad's the M2 def's (`+0xB8`, `FUN_007A4AF0`); the static world's are 0.

**Boarding and leaving.** `CMovement_UpdateTransport` (0x006EC7B0) acts for the mover the client controls only
(`DAT_00CA1238`) and not in a vehicle seat. Given GUID 0 while on a transport it asks the transport's type handler
(GO vtable +0xF0 `0x00712E90` -> handler slot +0x6C `0x0070B360` -> `0x0077FFB0`) whether the position is inside it,
and stays when it is: for a WMO (`0x007AEA10`) inside means behind every plane of the root's **MCVP** chunk
(CMapObj+0x15C, count +0x198 = size / 16, read at 0x007D76DB; no planes is inside, a model not loaded is outside);
for an M2 it is the model's bounding box, reaching lower by 1.64 + 1/72 yards. Otherwise it calls
`CMovement_SetTransport` (0x006EC400; guid, seat 0xFF, force 0). Its callers:
- `CMovement_GroundStep` (0x007620F0) at its end, with the GUID of the triangle its last contact was against (the
  ground under the unit): walking onto a deck boards the ship, walking onto the dock (GUID 0) leaves it;
- `CMovement_FallStep` (0x007618B0) first of all while on a transport, with 0: a jump or fall leaves unless still
  inside, and then the step ends there;
- `CMovement_FallMove` (0x007612B0) with the GUID of the floor a fall lands on, only when it is not 0;
- `CMovement_SwimStep` (0x00760B40, swimming and flying) first of all while on a transport with 0, and the step ends
  if it left; `CMovement_HoverStep` (0x00762980) at its end with its ground's GUID, only when it slid along nothing
  (T-0081).

`CMovement_SetTransport` (string `CMovementData_C::ForceSetTransportInt()`) refuses an unknown GUID
(`FUN_0074B3F0`); leaving converts the position and facing back into the world, boarding into the new frame
(`FUN_0098BA20`); boarding also stops swimming (`CMovement_StopSwim`) and, when switching from one transport straight
to another, marks the previous transport time for the next packet (ClntObjMgr+0x134); with Ascending/Descending
(0xC00000) set it begins a fall. No packet goes out for it: the next movement packet carries the change.

**The packets.** `FUN_00987140` fills the MovementInfo a movement packet carries (`FUN_006E90E0` masks
0x77FFFDFF out of the flags first): the position and facing up front are the **world's**; with a transport GUID it
sets OnTransport 0x200 and the block: GUID, local position and facing, the transport time (ClntObjMgr+0x130), the
seat, and once, when +0x134 is set, `time2` = the previous time (+0x138) with MovementFlags2 0x400. `FUN_006E8F70`
sets the times (+0x138 = +0x130, +0x130 = t); `MoTransport_Place` calls it each frame while the active mover rides
that transport (0x0071355A) with the handler's `+0x3C`, which is its slot +0xA4 of the transport's time: for a ship
`FUN_007F7810` (`(time + path+0x38) % period`, 0 without a period; the stoppable pause +0x3D/+0x34 overrides it),
for an elevator `TransportAnimation_LocalTime`. The elevator's place (`0x00760720`, called from
`Transport_Place`) also sweeps its passenger along its motion and drops them off it at a contact.

### A create block on a transport, and a map change (T-0423)

`SMSG_TRANSFER_PENDING`'s handler (`FUN_00401480`) reads the destination map and, when the transfer is by a
transport, its GUID and an instance id; `FUN_0040AD50` looks that transport up, reads its TaxiPath id
(`FUN_00746190(data, 0x23)`) and uses its nodes to pick the loading screen. `SMSG_NEW_WORLD` (`0x00403D10`) clears
the world and gives the position on the new map; the server then creates us again with a MovementInfo whose
OnTransport block is **local** to that map's transport. `CGUnit_C_PostInit` (`0x0073FCC0`) calls `FUN_006EA520`
first: `FUN_009872C0` copies the create record's local position/facing (`+0x18..+0x24`) and seat (`+0x16`) into
`CMovement` before `FUN_006EA1D0` sets its transport GUID. The time comes from the transport's own place handler
each frame, not from the create block.

openwow (`ow::app::Passenger`): `CollisionTriangle::owner` is a movable WMO's id (`World::addMovableWmo`; doodads of
a moving WMO are not in the collision yet), `PlayerController::transportContact` reports what each move would hand
`CMovement_UpdateTransport`, and `Passenger` keeps the GUID with the local position and facing. Our controller moves
in world space; each frame after the move `Passenger::afterMove` boards or leaves and takes the local position from
the world one, and after `ObjectPresenter::sync` moved the transports `Passenger::carry` puts the controller back at
the local position on the transport's new pose (our camera turns with us). With the transport turning only about z
the world-space moves are the client's local-space moves; since T-0360 a ship also rolls and pitches slightly, and
`Passenger::toWorld` turns by the full rotation, as `Passenger_LocalToWorld` uses the full GO matrix. `MovementSender` adds the block and judges facing changes
by the facing on the transport. `Session` keeps our own create block's transport block until the new map's
transport is shown (`Passenger::boardFromServer`, T-0423), since the create block arrives before the transport;
boarding uses the server's local coordinates, not a conversion of the world position.

**Checked in game (2026-11-13).** Owcastbar `.go xyz -3905.2 -585.8 12 0` onto the Menethil-Theramore ship (176231,
TaxiPath 292, period 230246 ms) while it lay at the Menethil dock (its own time ~30-92 s): the fall landed on the deck
and boarded it (local (-0.55, 0.29, 8.88), facing 4.60); after a jump the server's `.gps` said "Transport offset:
-0.55, 0.29, 8.88, 4.60"; we stayed on the deck (local z 8.879) as it left and sailed until the end of its map-0
segment, where the server moved us to Kalimdor with it (SMSG_TRANSFER_PENDING) and we came back in the sea (T-0423).

**Checked in game (2026-11-22, T-0423).** A crossing started at the ship's own time 38 s: the server sent
SMSG_TRANSFER_PENDING/SMSG_NEW_WORLD at 79.211 s (map 1) and 190.659 s (map 0); our own create blocks after both
reloads had the transport block `(-0.52, 0.28, 8.89)` facing 4.13, and `Passenger::boardFromServer` put us back on
the deck before `afterMove` could drop us. `MSG_MOVE_SET_FACING` at 82.830 s and 196.531 s carries flag `0x200`,
the ship's GUID `0x1fc0000000000004`, that local offset and seat `0xFF`; the final `.gps` at 220.656 s was
`X -3904.637 Y -585.8032 Z 8.886864` (the ship had returned to the dock), not in the sea.

## Not done

Riding: the swim and hover steps' UpdateTransport, an M2 transport's collision (Undercity's cars), a
moving WMO's doodads in the collision, the elevator's passenger sweep (0x00760720), a knockback on a transport
(0x006E9FF0's rotation), the move-event drops while 0x200 is set (0x006EF860), a separate capture of a teleport
or worldport onto a transport (the create-block path is shared with the checked map change; T-0423),
SMSG_MONSTER_MOVE_TRANSPORT for units; vehicles (docs/re/vehicles.md), the 250 ms
step back for passengers (with the sweep, T-0592), which doodad set a gameobject WMO shows. See the tasks filed
from T-0355.
