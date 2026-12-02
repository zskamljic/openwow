# Unit collision (movement)

Implementation:
- `src/world/include/ow/world/collision.hpp` and `src/world/src/collision.cpp`: the unit shape and the sweep;
- `World::collisionTriangles` (plus `WmoRenderer`/`M2Renderer::collisionTriangles`): the triangles near a unit;
- `PlayerController` (`src/world/src/player.cpp`): walking, stepping, sliding, falling and the camera.

Original counterpart: `Collide.cpp` (0x75B000..0x763200), working on the unit's `CMovement`. Its fields:
`+0x10` position, `+0x44` movement flags, `+0xC8` radius, `+0xCC` height, `+0xD0` step height.

## Size
`CGUnit_C_UpdateCollisionBox` (0x006D78C0) reads CreatureModelData collision width (@0x38) and height (@0x3C).
A model with either one zero logs `NOCOLLISIONBOX` and keeps the old size. `CMovement_SetCollisionSize`
(0x006E9570) then sets:
- radius = width × scale / 2;
- height = height × scale;
- `+0xD0` = a scale ratio, at least 1.

`CMovement_StepHeight` (0x006E8FC0) returns `+0xD0` for the unit the client controls and 2.0 (0x00A4040C)
for everyone else. A human male is 0.6111 wide and 2.031 high, so his radius is 0.306.

## Shape
`CMovement_BuildCollisionShape` (0x0075CA80) builds a convex shape with 9 vertices. Its tip is at the feet.
Above the tip is a square of ±radius at z + radius × 1.8494 (0x00A32830), and a second square at
z + height. So the shape is a box standing on a pyramid. The pyramid's faces rise at about 62°, which lets
a unit ride onto low edges and gentle slopes without a separate step.

## Triangles
`CMovement_GatherMoveCollision` (0x0075FF90) fills a triangle cache at 0x00ADBA34 once per move. Each
0x34-byte entry holds a plane and 3 vertices. The cache covers the swept box, widened by 1/720 and by the
step height (× tan 50° forward). The query is `World_QueryCollision` (0x00783910) →
`CMap_QueryCollision` (0x007A5F20), which collects the map objects (WMO and M2) and then the terrain chunks.
On a transport, the triangles are rotated into the transport's frame.

**Game objects (T-0548).** A game object's M2 collides through its `CMapEntity` (vtable 0x00A3FD90; GUID at +0x98,
model +0x34, world box +0x48..+0x5C, flags +0x7C with 0x2000 for a dynamic entity) linked into the map chunks /
WMO groups (`CMapEntity_LinkDynamic` 0x007C2E70). `CMap_QueryMapObjCollision` (0x007A55E0) walks a group's
entity list with `FUN_007A5240` (query flags 0xF00000): per entity a callback (`DAT_00CE04B0`, set to
`0x004F6560` by `WorldFrame_Update`) finds the object by GUID and returns its model (vtable +0xD4), a box and its
world matrix (vtable +0xC4, `GO+0x1A8`); `FUN_007A4B80` appends the model's collision mesh through that matrix
(0x0082EC30: stored normals rotated, not recomputed) with the GUID per triangle. Static doodad defs go through
`FUN_007A50C0` instead: def flag +0xC & 0x80 picks the mesh (`Collide_AppendDoodadTriangles` 0x007A4AF0),
otherwise 12 triangles of the model box's world AABB (`FUN_007F9430` then `FUN_007A3E40`, GUID 0). Checked live
on the Wooden Bench (GO 26742, display 603 INNBENCH.MDX) beside the abbey's upper door: matrix, entity box and the
10-vertex/16-triangle mesh read from memory equal ours. openwow collides with no M2 game object (only movable
WMOs): a gap, filed as a task.

openwow gathers the same three sources:
- **Terrain:** each cell is split into 4 triangles around its inner vertex, the same split `terrainHeight`
  uses. Holes are skipped.
- **WMO:** triangles from the BSP leaves (MOBN/MOBR) inside the box.
- **M2:** the doodad collision meshes.

**WMO face filter (T-0082).** A unit collides with every WMO face **except the detail faces** (MOPY 0x04),
whatever its other flags, and with nothing in a group whose MOGP flags have 0x80:
- the query flags (`CMovement_CollisionQueryFlags`, 0x0075E3D0: 0x100111, 0x102111 for units the client doesn't
  control; water walking and flying add bits that do not change the mask) go through `CMapObj_IntersectFaceMask`
  (0x007AE140), which gives **0x84**; the group query (0x007CB7B0) adds 0x80, the walk's visited bit;
- the BSP walk's face test (0x007C9B10) skips a face whose MOPY byte has any bit of the mask, then sets 0x80 on it;
- the map object's group loop (0x007AEF00) skips groups that are not loaded or whose MOGP flags
  (`CMapObjGroup+0x30`, the word the chunk reader 0x007D7C30 tests) have 0x80. The camera's query goes
  through the same loop (its flags have 0x10 too), so it skips those groups as well.

openwow: `WmoGroup::collides`, `wmoGroupFlag::kNoCollision` (`collisionTriangles`). The rule used before, 0x08 or
0x20 without 0x04, gives the same faces on every face of Northshire Abbey, Ironforge and Stormwind (1.08 million);
the difference is Stormwind's two 0x80 groups (12 faces).

**Winding.** Collision is one-sided, so every triangle must face outward. The winding
`(v1 − v0) × (v2 − v0)` points outward for more than 97% of Northshire Abbey's WMO faces (checked against
MONR) and of the M2 collision triangles in tile 32_48 (checked against the M2's face normals at 0xE8).
`tests/collision_test.cpp` checks this.

## Sweep
`CMovement_Sweep` (0x0075F9D0) moves the shape along a direction and returns the earliest contact, its
triangle and the contact planes.
- **The client:** the shape has 9 planes (`CMovement_BuildShapePlanes`, 0x0075C8F0): the −x, +x, +y and −y
  sides, the top, then the four pyramid faces (n.z = −0.4756366, 0x00A37F30). Each face that faces the
  motion (n·d > 0) is swept on its own against the triangles (`Collide_SweepFace`, 0x0075C5A0): planes 0..4
  in `CMovement_Sweep` itself, the pyramid's in `Collide_SweepPyramidFaces` (0x0075CD70). Only triangles whose
  normal faces against the motion count (n·d ≤ −1e-5).
- **Contact planes:** every face whose own sweep touches within the skin of the earliest contact is listed,
  with its plane (up to 6; a new earliest one more than the skin sooner starts the list again). They are the
  shape's faces, never the triangle's.
- **openwow (T-0568):** `sweep()` ports CMovement_Sweep face by face for the unit shape (below); the separating-axis
  test is kept only for shapes without faces (`ConvexShape::cube`/`ray`, the camera's and the water probes').
- **Overlap at the start:** a shape that starts less than 0.01 deep in a triangle is in contact. Rounding
  leaves a unit standing on the ground that far inside it, and ignoring it made the player fall through the
  terrain. Deeper overlaps are ignored, so a unit can leave geometry it was placed inside.

**The client's sweep, as ported (T-0548, T-0568).** Found by decompiling the functions again and tracing
`CMovement_Sweep` and `Collide_SweepFace` live (hook `OW_TRACE_SWEEP`, `OW_TRACE_SWEEP_CACHE`, `OW_TRACE_SWEEP_FACES`,
docs/re/hook.md), and replaying the original's own collision cache through ours until every sweep matched:
- There is **no separating-axis test**. The distance is the earliest face's from `Collide_SweepFace`, in yards along
  the unit direction, nothing subtracted (a result below the skin becomes 0). The pyramid's faces run first, then the
  box's, each with its own best starting at the full length.
- `FUN_0075C0B0`: a clipped vertex below the best so far sets it to that distance **or 0 when it is not positive**
  (0x0075C15C..0x0075C16D): a polygon reaching behind the face is a contact now.
- `FUN_0075B710`: with no vertex more than the skin **outside** (min ≥ -1/720) the polygon is kept whole. Otherwise no
  vertex a skin inside empties it; a crossing point is inserted only from a vertex deeper than the skin.
- `Collide_SweepFace` keeps a triangle **no later** than its best (`t < best != (t == best)` at 0x0075C68B is `<=`):
  of triangles sharing the contact vertex the last one wins. The triangle out-parameter is shared by all faces, each
  restarting at the full length, so the sweep reports the **last** face's best, which FallSlide and the landing use.
  `FUN_0075B560` swaps a new earliest plane with the first.
- **Arithmetic.** The game thread runs the x87 at double precision (live: Lua `1/3` prints 0.33333333333333331), and
  in world coordinates the skin decisions turn on one float ulp, so ours sums in double and rounds where the client
  stores: `FUN_0075BE80` takes `(v + motion) - v` as exactly the motion, normalizes in double, stores the normal as
  floats but takes d from the **unrounded** normal (0x0075BFA6..0x0075BFBB); the pyramid normals are the constants
  0.87964189 / -0.4756366 (0x00A37F28..0x00A37F34, `CMovement_BuildShapePlanes` 0x0075C8F0), not normalized at run
  time. The opcode bytes, not Ghidra's listing, tell `D8 CD` (ST0 *= ST5) from `DC CD` (ST5 *= ST0).
- **World vertices.** A WMO placed by its MODF entry gets the client's own float matrix (0x007BF460: translation
  17066.666 - z, 17066.666 - x, y; `RotateZ(rot.y * deg + pi)`, y by rot.x, x by rot.z, each 4x4 product stored as
  floats, 0x004C1F00 / 0x004C3290 / 0x004C3220 / 0x004C31B0; points by 0x004C21B0): `Placement::client`,
  `CollisionTriangle::world`, identical to the original's cache to the bit. Doodads and terrain are not yet.
Abbey knockback: with the original's sweep inputs, our sweeps on our own triangles return what the original's did, up
to the fall restart under the wall candelabra (tests/scene_collision_test.cpp). Its outcome depends on the frame time:
at 250 ms the restart comes at (-8848.632, -190.128, 89.965); at 1 ms the box's top touches the wall at once and the
fall restarts where it stands, which ours reproduces end to end. A 250 ms step of ours still differs from the original's
in the last ulps of its motion (the move's timing chain, `CMovement_ExecuteMove` / `CMovement_MoveToOffset` /
`CMovement_OffsetAt`, is not reproduced to the bit).

**A face's swept prism, not two flat polygons (T-0544).** `Collide_SweepFace` (0x0075C5A0) clips a cached
triangle by the four side planes `FUN_0075BE80` builds for one shape face. Each plane is
`cross(face edge, motion)` through the edge (the vertices are absolute — feet plus the shape offset), flipped
so the previous face corner lies on its negative side. `FUN_0075BE80` returns 0 for the whole face when any
cross product's squared length is below 2^-20 (0x009F1224, read at 0x0075BF5F): that is the client's
edge-on rule. `FUN_0075B710` zeroes the polygon when a clip keeps fewer than three vertices or no vertex is
at least the contact skin (1/720) inside the plane. `FUN_0075C0B0` then divides `dot(n, vertex) + d` by
`dot(n, direction)`, using the earliest positive time; a triangle wholly behind the face plane (all times
at or below -2^-20, 0x00A37F24) is clipped by the shape's other eight planes and rejected if it is still
deeper than 1/36 yard (0x00A37F20). For the unit shape's top face the area test only fires when the move is
almost horizontal (an x-edge's cross product is ~2 × radius × rise): a steep rising contact may list the top face.
`CMovement_FallSweep` 0x00760FC0 restarts on that plane without testing the selected hit normal (T-0548). The
synthetic full-height box in `player_test.cpp` reports the top plane and restarts. Applying that gate to the abbey
door fixture restarts at its initial wall contact, while the original capture resets later in the jump; the current
native contact-plane list therefore still needs comparison against the original (T-0548).

## Moving
`CMovement_ExecuteMove` (0x00762E00) splits the move and dispatches on the movement flags:

| Mode | Function |
|---|---|
| swimming | 0x00760B40 |
| falling (0x1000) | 0x007618B0 |
| hover (0x40000000) | 0x00762980 |
| ground | `CMovement_GroundStep` 0x007620F0 |

**Ground step (0x007620F0)** (T-0216 read the whole of it):
1. Sweep along the move.
2. Ask `CMovement_IsWalkable` (0x0075D1C0) about the contact triangle:
   - **walkable** (normal z > cos 50°, 0x00A37F0C; cos 80° for units the client doesn't control). It also
     ends a climb in progress once the unit stands over the triangle (inside its edge planes, 1/12 yard
     of slack, `FUN_0075D0A0`);
   - a steep face pointing up, or one that doesn't touch the top of the unit's box (none of the box's four
     top corners on its plane within the skin, `FUN_0075CFE0`): walkable **only while climbing**;
   - otherwise a face touching the top of the box: during a climb, the climb ends and the unit **falls**.
     Such a face counts as walkable only if it is a ceiling.
3. If the contact counts as walkable, climb along its plane (`CMovement_ClimbOffset`, 0x0075E0C0). The rise
   is −(n·d)·length / n.z, capped at the step height left (the move is shortened to match) and at −1 step
   height. During a climb a downward rise becomes a straight climb of what is left. **Riding an edge:** where
   the triangle is steep (n.z ≤ cos 50°) and the contact planes are all pyramid faces
   (`Collide_PyramidContactNormal`, 0x0075DE80: one face as it is; two as their sum × 0.638556, 0x00A37F5C; of
   three the one alone on its axis; four none), the plane climbed is that face turned inward: the unit rides a
   ledge's edge up its own pyramid at 1.85 × the move, instead of climbing the face straight up.
4. Otherwise, ask `CMovement_StepUp`. If it starts (or continues) a climb, climb along the face (riding an edge
   as in 3); if a climb was already going, fall; else slide along the face horizontally
   (`CMovement_WallSlide`, 0x0075E250): out of the face by as far as the move went into it **plus 0.001**
   (0x009E1134), no longer horizontally than the step has left. The push-off is what lets a unit pressed into
   a corner creep along it.
5. A climb never goes past `+0x88` + the step height (with nothing left of the move there, it falls:
   `StartJump(0)`). A step whose contacts are used up (5 short ones), whose time is used, or whose move left
   is under 0.001 **ends where it is, with no ground follow**: only `CMovement_BeginFall(0)`, which resets the
   fall-start fields and is not a fall (it is what sends the original's runs of `MSG_MOVE_FALL_LAND` against
   walls and corners). The rise budget's cut does not end the loop either: the contact is still handled, and
   later climbing sub-moves get nothing.
6. After 5 short moves, give up.
7. Only when a sweep meets nothing: follow the ground down by the frame's **whole step length** × 1.8494, so slopes up to 61.6° are followed.
   With nothing below, the unit falls; during a climb it is just lowered by that much. Walkable ground below
   ends a climb. Steep ground below is a fall, unless a climb is going into it (its normal · the move
   direction ≤ −1e-5, 0x00A34EEC).

**Step-up (`CMovement_StepUp`, 0x00761B00)** decides whether a wall can be climbed; it moves nothing:
1. For a steep face (0 < n.z < cos 50°), probe into the face (−n.xy). If that meets the same plane, the step
   goes that way; otherwise along the move.
2. Sweep up by the step height left (`CMovement_StepHeightLeft`, 0x006E9520: the step height less what a
   climb in progress has risen above `+0x88`). Nothing to climb clears the flag.
3. Sweep forward by max(radius + 1/720, step height × 1.1918), the latter being tan 50° (0x00A37F78). If
   it stops on walkable ground, climb along it for the rest.
4. If it got past the radius (or met nothing), sweep down. With nothing below, walkable ground, or a steep
   landing that a simulated fall (`FUN_007619C0`) carries on along the move (within 10°, 0x00A37F88), set
   flag 0x4000000 (with `+0x88` = the start z, the first time). Otherwise clear it. Either way the unit
   goes back to where it was.

openwow does all of this (`PlayerController::moveOnGround`, `stepUpProbe`, `walkableContact`,
`climbOffset`, `wallSlide`, `endOnContact`), with these differences:
- the steep landing's simulated fall is approximated: its downhill direction must be within 10° of the move.
  The client (`CMovement_StepLandingCarriesOn`, 0x007619C0) falls from the landing for as long as a fall of its
  height takes (rounded to ms), moving one yard along the move direction meanwhile, through
  `CMovement_FallMove`, and accepts a fall that ends at least a radius from the start within 10° of the move.
  A plain sweep-and-slide stand-in for FallMove put the T-0216 route further from the original (max 0.92
  against 0.55 yards). T-0450 built the faithful simulation (ms from `sqrt(2 drop / g)`, scratch
  FallMove with FallSweep/FallSlide contacts and the 0.5 ms/6-contact stuck rule, no state changes): with
  it the 200 fps T-0216 route diverged by 57 yards, while the downhill approximation stays within 0.65,
  so the approximation is kept. FallMove's slide and fall-time accounting were ported instead;
- the step-up's landing is the client's: nothing below, a walkable **triangle** (`Collide_TriangleIsSteep`
  0x0075B690 reads only the triangle's normal), or a steep landing that carries on;
- a climb that got nowhere horizontally in a frame ends in a fall. The original falls there too (the rock
  at y = -119, below), through its step-height cap, which our probes do not reach the same way;
- the steps count contacts (5) rather than the client's milliseconds (any number of contacts that each use a
  millisecond or more, 6 shorter ones in a row).

**The frame's rise budget (T-0238).** `CMovement_GroundStep` starts each frame's contact loop with a budget
of `length / radius` (`[+0xC8]`) and takes every sub-move's `dz` from it (a drop gives some back). A sub-move
that would rise more is cut to what is left, and later climbing sub-moves get nothing. At running speed and 60 fps that is about 0.38
yards a frame: the same 50-degree walkable limit, but a ledge a unit meets cannot be climbed in one frame. It
is what keeps the client off the 0.26-yard plinth by the abbey door (it slides past). T-0216 had stood in a
"face-on landing" rule for it; with the budget and the client's landing test, the doorway run ends on the
original's position, and every point of the T-0216 route is where it was at 60 fps (at 200 fps the rock at
y = -118.6 moves 0.78 yards and the drop at y = -21.6 0.5 yards, within T-0216's 0.85). Without the budget
and without the face-on rule, ours climbs the plinth and sticks there.

**Differences from the client (deliberate or not yet RE'd):**
- **Not loaded yet:** where the terrain tile isn't loaded, the player keeps its height. The client falls
  when its cache is empty, but it never runs before its tiles are in.
- **Not implemented:** the actual swim↔fly transition once a flier is submerged (T-0465 only removes the liquid
  from the query; it does not swap the movement mode). Other
  units' walkable limit (cos 80) and step height (2.0) are not used: openwow moves only its own player with
  collision; the server places the rest.
- **Camera:** the client's camera collision is in [camera.md](camera.md) (T-0080): rays up to the pivot
  and back along the view, a frustum pull-in, and a 1/9-yard margin.

**Ported as the client runs it (T-0568).** `PlayerController::moveOnGround` follows `CMovement_GroundStep` in the
frame's milliseconds: each contact's progress is its share of the segment's ms, six contacts in a row under 1 ms stop
the step, a segment that meets nothing with time left starts again along the step's own direction, and only the last
one follows the ground down (length × kPyramidHeight); a step that ends on a contact stays there, and when it was cut
short only the fall start is reset (`CMovement_BeginFall(0)`). `stepUp` is `CMovement_StepUp` with its landing test
the real `CMovement_StepLandingCarriesOn` 0x007619C0 (a FallMove from rest for √(2h/g), on saved and restored state).
Ours alone: a unit standing still still checks the ground just below (transports, water walking). Live check
(2026-11-30): walking from the two rightmost Mudsprocket lab starts the original climbs the first step's riser to its
step height and stays there, climbing, while the key is held - at (-4592.423, -3169.312, 35.175) at 60 fps and
(-4592.490, -3169.090, 35.182) at 250 ms steps - as ours does (tests/mudsprocket_lab_test.cpp).

**The hill above the abbey stalls at 200 fps (T-0598, live 2026-12-01).** Running up the T-0216 hill facing +y, a climb
(0x4000000) up a terrain face just too steep to walk (n = (-0.527, -0.559, 0.640)) reaches `+0x88` + the step height
at about (-8945.68, -7.30, 108.71), and from then on each ground step's `CMovement_ClimbOffset` has no height left, so
its move is 0 and `CMovement_GroundStep` ends at the < 0.001 test (`BeginFall(0)`). The hooked original at 200 fps,
teleported to (-8945.5227, -10.6943, 106.6453), does exactly that: 2882 frames (14.4 s) on one spot, flag 0x4000000
and `+0x88` 107.699 throughout, until the key is released (then it falls, flags 0x5000, and slides 0.15 yard). Given
its frames, ours is within 0.005 yard of it on every frame (tests/scene_collision_test.cpp). From the route's own
start the original never gets there at 200 fps: what T-0216 called "the rock at y = -118.6" is
`ElwynnWoodFence01.M2` (MDDF in Azeroth_32_48 at (-8950.49, -119.05)), and the original slides along its face
n = (0.095, -0.993, -0.070) at about 0.003 yard a frame for the whole 45 s run; ours does the same since T-0600 (below,
"The client's arithmetic").
Traces: `.re-cache/t0598-*`.

**The fall step, ported (T-0548, T-0568).** `PlayerController::moveInAir` follows `CMovement_FallMove` 0x007612B0
contact by contact: FallSweep's landing, restart or slide (`fallSlide` with `FUN_0075E760`'s steep normal, itself on
`FUN_0075D740` / `FUN_0075D890` / `FUN_0075D4B0`); `CMovement_FallContactTime` 0x0075EB00 (the fall time at the contact
from the drop below the fall's start, `CMovement_FallTimeFromDrop` 0x00988280 with `FUN_0075E040`'s way-up root,
shrinking x and y when the horizontal share of the frame says more time than that); the rest of the motion along the
same direction plus the slide; the momentum turned along the whole slid motion. The fall clock is the client's: the
initial zSpeed (+0xB8) and the time since the start (+0x80) beside the start z (+0x84), the step's z from them
(`CMovement_FallStep` 0x007618B0, `FUN_00986F00`), the direction the motion times the float 1/length. A restart runs the
frame's leftover time (`CMovement_ExecuteMove` 0x00762E00), and a frame is at most 250 ms (`FUN_006EA550`; the client
goes on in further 250 ms steps, ours does not yet). g is the client's float 19.2911053 (0x00A32F74).

## Wedged in a fall (T-0475)

`CMovement_FallMove` (0x007612B0) has no cap on a frame's contacts. It counts contacts that spend no fall time
(at most 0.0005 s, 0x00A25098; the time of a contact's motion comes from its drop, `CMovement_FallContactTime`
0x0075EB00). Six in a row (the last contact that did spend time counts as the first) and it sets the horizontal
speed (+0x8C) to 0 and goes on straight down with what is left of the motion; six more, or no horizontal motion
left by then (`CMovement_TimeLeft`), and it lands where it is (`CMovement_Land` 0x00988490 clears Falling and
FallingFar). A unit falling into a crease of two steep faces therefore comes to stand in it.

The case: the Mudsprocket goblin lab (Dustwallow, where Brogg stands; GOBLINLAB.WMO, unique id 1441549). Walking in
up the outside steps (from -4590.1, -3168.6 at 202.5 degrees) the unit drops onto the door sill between faces with
normals (0.762, 0.136, 0.633) and (0.800, -0.199, 0.566), both just too steep. The original (capture, 2026-11-18)
sends MSG_MOVE_FALL_LAND at (-4599.94, -3173.19, 38.30) there and walks on, sliding down the inside of the sill
in short falls to the floor (34.81 at x -4616.8). Ours slid from one face to the other with a 4-contact cap and
stayed airborne at (-4600.0, -3173.9, 38.4) for good at most frame rates. With the stuck exit
(`PlayerController::moveInAir`) it lands on the sill and reaches the floor at 34.815 by x -4616.6
(tests/mudsprocket_lab_test.cpp). A contact's time is ours approximated as its share of the frame's motion, and the
slide is still the plane projection on those pyramid faces; for box faces, T-0354 ports the client's
`CMovement_FallSlide` (0x0075E9C0), which pushes out horizontally only and keeps the fall's z (T-0450). Still different afterwards: walking on, the original climbs onto the side of the
inner stairs at (-4619.67, -3175.78) and stays there; ours slides past it.

T-0450 replaced both approximations: `CMovement_FallContactTime` 0x0075EB00 gets a contact's time from the
drop below the fall start (`FUN_00988280`, 0x00988280; terminal speed 0x00B2D9E8 = 60.1480026) with the
horizontal share of the frame's time as its floor. T-0354's port of `CMovement_FallSlide` 0x0075E9C0
pushes out horizontally on box contacts, keeping the fall's z; on its steep contacts the crossed-plane normal
can have no horizontal part at all (the hill's wall face at `-8945.98 -119.04`, planes 2, normal
`0.061 -0.998 -0.009`), which pins the fall for the rest of the 200 fps trace. T-0450 falls back there to the
hit triangle's face normal; pyramid faces keep T-0354's projection so the sill still lands. With the sweep's
separating axis instead of the face, both T-0317 routes get worse and the doorway's plinth pins the fall.
`FallMove`'s momentum turn uses the whole post-slide horizontal motion (`LAB_007614be`) less the 0.001-yard
penetration correction; using only the push-out lost the doorway's ~2 yd/s +x momentum at 200 fps, while
including the correction creeps a wall slide 0.07 yard off the wall (T-0317 wall test).

### The abbey door's plinth (T-0553)

T-0450's guess (our `stoppedClimb` falls where the original holds) was wrong: the original's own ground-step
trace (hook `OW_TRACE_SWEEP_GROUND`, below) shows it ending its climbs on the plinth's near-vertical face
(n.z -2.8e-6) with `CMovement_IsWalkable` 0x0075D1C0's stopped-climb flag and falling, exactly as ours. All 285
of its ground and fall sweeps there replay identically through our `sweep()` on its own cache. What differed was
around the sweep:

- `CMovement_IsWalkable` runs the box-top test only for n.z < 0 (Ghidra's `0.0 < f == (f == 0.0)` is f < 0), and
  a ceiling counts when -n.z > cos 50, strictly.
- `CMovement_ExecuteMove` 0x00762E00 loops while milliseconds are left, and `CMovement_GroundStep` returns all of
  them even after `CMovement_StartJump(0)`: a fall the ground step starts makes no fall step that frame. Only an
  empty cache (count 0 at 0x00ADBA38) returns 0, and FallStep then takes the whole frame. Ours ran a full air move
  in the same frame.
- `CMovement_StartJump` 0x00988370 copies the position the step has reached (+0x18) to the fall start (+0x84).
  `update()` overwrote it with the frame's starting z (a T-0060 leftover), so the first fall frame dropped 0.13
  yard where the original drops 0.002.
- `CMovement_FallSlide` adds 0.001 (0x009E1134 = 0x3A83126F), not the 1/720 skin (0x00A37F14).
- `CMovement_FallSweep` lands through `CMovement_IsWalkableContactUnder` 0x0075D340: walkable **and**
  `CMovement_IsOverTriangle` 0x0075D0A0 (triangle in EAX, the point position + motion in ESI, 1/12 yard at
  0x00A37F38). T-0568 had dropped the second half, so the box's side touching the plinth top edge-on landed.
- `CMovement_FallMove` 0x007612B0's sixth stuck contact goes straight down unless `local_1c`, the horizontal length
  of the motion as last slid, is 0 (`CMovement_TimeLeft` against 0). Ours tested the contact's own motion, 0 at
  distance 0, and landed in mid-air.

With these the 200 fps walk is within 0.088 yard of every capture point (master 0.77; test "walking into
Northshire Abbey's front door"). The plinth is a knife edge: whether the box's -y face is within the skin of the
face (2 contact planes, a climb straight up by the rise budget) or not (1 pyramid plane, a ride up the pyramid) is
decided by a few ulps of position (y -0x1.2e00fap+7 against -0x1.2e00f4p+7), and the frame length decides whether
a climb clears the top edge. Two live 60 fps runs of the original miss the capture's plinth points by 0.35 and 0.41
yards. At a constant 16.667 ms ours loops there (climb 0.56, stopped climb, six stuck contacts on the top edge,
straight down) as the capture's five `MSG_MOVE_FALL_LAND`s at (-8912.16, -150.32) show the original doing for a
while. Since T-0597 ours steps whole milliseconds as the client does, and given the frames of two of the original's
60 fps runs it ends where each did (below).

### Whole milliseconds (T-0597)

The client moves its units on an integer millisecond clock:

- `World_UpdateUnits` 0x006F1490, the world's per-frame callback (`World_LoadPending` 0x00403B70 registers it with
  `0x0047D790(6, fn)`), takes `now = OsGetAsyncTimeMs()` (0x0086AE20 → 0x0086ADC0: `GetTickCount`, or
  `QueryPerformanceCounter` scaled to ms) and does nothing while `now - last` (the object manager's +0x128) is not
  above 0. Otherwise it calls `World_UpdateMovers` 0x006F13E0 `(now, last)`, which runs `CMovement_Update`
  0x006F09F0 for every unit, and sets +0x128 and +0x12C to `now`.
- `CMovement_Update` moves `d = now - last` milliseconds, at most 250 (0xFA): above that it moves `last` on by
  `d - 250`, so the rest is dropped, not caught up. (`CMovement_UpdateStepped` 0x006EA550, which goes on in further
  250 ms steps, is only called from 0x006EB730, the handling of other units' move packets.) It may cut `d` at the
  unit's next move event (+0x140) and, for the active mover, at the next heartbeat time, sending
  `MSG_MOVE_HEARTBEAT` (0xEE) from there.
- `CMovement_MoveFrame` 0x006EAC40 loops until those milliseconds are used: each pass takes the motion of the
  milliseconds left (`CMovement_OffsetAtTime` from the move's start, so the keys' direction and speed) and calls
  `CMovement_MoveToOffset` 0x006E9E20 → `CMovement_ExecuteMove` 0x00762E00, which gathers the collision afresh.
  `ExecuteMove` ends with the step that lands (Falling 0x1000 cleared: `goto LAB_00763137`), and
  `CMovement_FallMove` 0x007612B0 returns the time the fall used, `ROUND((float)(seconds * 1000))` (x87, to
  nearest). The next pass ground-steps the rest from the landing. In the traces this is a `fstep ... used=4` of a
  5 ms frame followed by a `gstep ... ms=1`.

So at 60 fps the client's steps are 15, 16 or 17 ms (16.667 never), at 200 fps mostly 5 (4-6). `PlayerController::
update()` runs a microsecond clock from the frame's seconds and steps the whole milliseconds it crosses (1/60 s
frames step 16, 17, 17), at most 250, dropping the rest; the frame's leftover after a landing is a second `move()`
at the keys' velocity.

The knife edges the frame lengths decide are real in the original too. From the Mudsprocket lab's k = 1 start one
live 60 fps run (2026-11-30) climbed the first step's riser and stayed, two others (2026-12-01, maxFPS 200 and 60)
walked in; ours at constant 15, 16 or 17 ms walks in, at 18 ms or {17, 16, 17} it stays. At the abbey door one of
three live 60 fps runs hovered on the plinth for about five seconds. The tests therefore replay the original's own
frames (`tests/mudsprocket_k1_frames.hpp`, `tests/abbey_door_frames.hpp`, generated from the hook's `gstep`/`fstep`
lines): ours follows each run (Mudsprocket: within 0.44 and 0.18 yard frame by frame; the door: within 0.40 yard of
its path, the two original runs being 0.385 off each other's) and ends 0.15 / 0.14 (Mudsprocket) and 0.002 yard
(door) from where it did. The 2026-11-30 Mudsprocket run's frames were not kept; ours given the 200 fps run's frames
before the leftover ground step was ported hung on an edge at z 36.3 inside the door.


### The client's arithmetic (T-0600)

The movement code runs on the x87 stack at double precision (the client sets the FPU so; extended precision changes
nothing measured here) and stores floats only where the code does. Its skin-sized decisions (1/720 yard against world
floats of a few thousand) follow those roundings, so a replay of a live run (the hook's frames, `OW_TRACE_MOVE`) only
stays on the original's path when ours rounds where it does. With what is below, ours replays twelve live runs into
the Mudsprocket lab at 30, 60 and 200 fps (one of them letting go of forward mid-climb) to the bit against the hook's hex
traces (`OW_TRACE_SWEEP_CACHE`), and nine at the abbey door at 200 fps and the hill stall to the trace's printed
millimetre on every frame, as do two fence runs along `ElwynnWoodFence01` (one of them, 4708 frames, bit-exact against
its hex trace). Each item names the code it comes from.

- **The position is three world floats** (+0x10) and every sub-move is added to it there; the move chain
  (`CMovement_MoveFrame` 0x006EAC40, `CMovement_MoveToOffset` 0x006E9E20, `CMovement_OffsetLinear` 0x009876B0: start
  + dir * float(ms * 0.001) * speed, the step float((start + offset) - position)) restarts at BeginFall (0x009881D0),
  Land and key or direction changes. When a step restarts it mid-frame, `CMovement_ExecuteMove` (0x00762E00,
  0x00763108..0x0076311C) puts the milliseconds the step left on the new move's clock: a ground step with an empty
  collision cache starts a fall that uses none, so the new move's clock starts at the whole frame.
- **Normals.** Terrain planes (FUN_007D8840) and WMO planes (0x00782740) are made unit with RSQRTSS (`clientNormal`);
  the terrain's chunk corners are float(17066.666f - 33.333332f * index) (FUN_007C3C60 / 007C64B0); a WMO placement's z
  angle is rounded once (0x007BF50B). The per-triangle box outcodes (WMO FUN_007C7230 in model space, terrain
  FUN_007A61D0 with 0.019444 slack) drop a triangle whose three outcodes share a bit; the WMO BSP walk (FUN_007CA920)
  visits the positive child first and each face once.
- **An M2 doodad's triangles** (`Collide_AppendDoodadTriangles` 0x007A4AF0, FUN_0082EC30): each collision vertex
  through the doodad's float matrix (FUN_007BECD0 from its MDDF entry, built as a WMO's, then scaled by FUN_004C1BF0;
  FUN_004C21B0), per-vertex box outcodes (a triangle whose three share a bit is dropped), and the plane from the M2
  file's own face normal (0xE8) turned by the matrix's rows made unit (0x0082ED99, 0x0082F04A), not from the
  vertices. Ours with the vertices' cross product was 10 ulps off on the fence's end, enough to miss a walkable face
  and let the original's height creep where ours stayed.
- **The cache is gathered again.** `CMovement_Sweep` (0x0075F9D0) as the ground, climb and fall steps call it (no start
  point) first runs `CMovement_GatherCollision` (0x0075F0A0): the unit's bounds where the sweep starts
  (`CMovement_CollisionBounds` 0x0075CD00), moved by dir * max(length, 1/36), must lie inside the box the cache was
  gathered for (0x00CA1660, `CAaBox_ContainsPoint` 0x0075B5B0 with the bounds included); else the cache is queried
  again for that moved box grown by 1/6 yard (0x00A33B7C) joined with the old box (FUN_00715130), which is the box from
  then on. GroundStep copies the hit plane and GUID right after each sweep (0x007624C6, 0x00762317), since StepUp's
  sweeps may replace the cache.
- **A sweep moves nothing under the skin**: its distance is 0 below 1/720 yard even with no contact, and GroundStep and
  StepUp move by that distance (FallSweep does not use it without a contact).
- **IsOverTriangle** (0x0075D0A0) extrudes the triangle's edges straight up ((0, 0, 1) at [EBP-0x10], not the
  triangle's normal): a point-in-triangle test in x and y, within 1/12 yard (0x00A37F38), in world floats.
- **The fall** (`CMovement_FallMove` 0x007612B0): FallSweep's unit direction is the motion times 1/(float length);
  FallMove keeps its own, times 1/length on the x87 stack (stored as a float on entry, unrounded after a slide), and
  the next motion is that direction times (length - moved) plus the slide, stored as floats.
  `CMovement_FallContactTime` (0x0075EB00) and `CMovement_FallTimeFromDrop` (0x00988280, FUN_00988220) run on the x87
  stack with the client's stored constants (1/g 0x00A37F8C, 2/g 0x00AA33D4, 2g 0x00AA33D8, g/2 0x00AA33AC); the scaled
  length comes from the unrounded products; on the way-up root FallTimeFromDrop returns the earlier root or, when it is
  negative, 0 (0x00988351 pops the later one first). The fall clock (+0x80) is whole milliseconds: it gains
  FISTP(float(seconds * 1000)) and is read back as float(ms * 0.001f) (0x00761582, 0x007612E8). The time spent is
  added to the frame's on the x87 stack (0x00761467).
- **Slide normals**: FUN_0075E760's two-plane edge normal is made unit by FUN_004C35D0 (1/length unrounded,
  (y^2 + z^2) + x^2); FUN_0075DB00 keeps its first edge's unit direction unrounded on the x87 stack (the second and
  third are stored and reloaded as floats when they win) and the nearest distance as a float.
- **Letting go of forward or backward** (`CMovement_RequestStop` 0x0098C8D0) ends a climb (+0x44 0x04000000) and,
  unless FUN_006EABA0 says the unit cannot fall, starts a fall from rest (`CMovement_StartJump(0)`); falling, the stop
  waits for the landing (PendingStop 0x4000), so the fall keeps the held motion and momentum.

### Porting the client's fall slide (T-0354)

Our old slide projected the rest of a fall onto the contact plane. At Northshire Abbey's side door the shape starts
a frame already touching a wall (contact at distance 0, normal (-0.9304, 0.3665, -0.0013)), so that projection
pressed straight back into it: every frame spent no fall time, and the landing packet came from where the knockback
began. `CMovement_FallSlide` (0x0075E9C0) instead picks a normal and pushes **horizontally** out of the contact:

- `FUN_0075D2D0` sends a walkable contact (n.z > cos50) or a ceiling to `FUN_0075DB00`, which takes the nearest of
  the triangle's three infinite edge lines, crosses it with the face normal and flips it to face the motion.
- Steep faces go to `FUN_0075E760`: one pyramid contact plane is negated, two non-pyramid planes are crossed and
  oriented against the first; two pyramid planes and other counts fall back to the contact normal. `FUN_004C4DF0`
  is a two-float copy, not a normalise.
- The offset is `normalize(n.xy) * ((length - moved) * (-n . dir) / (n.xy . normalize(n.xy)) + 0.001)`, with
  0.001 = `0x009E1134`. The fall's z motion is untouched.

`ow::world::fallSlide` now ports that formula and is checked directly by `tests/scene_collision_test.cpp`.
`moveInAir` lands on `CMovement_IsWalkableContactUnder`'s rule (0x0075D340: the contact **triangle's** normal above
cos 50, not the sweep's separating axis or the sign of the vertical speed) and then calls the port for contacts whose
planes are all box faces. The abbey door's contacts have two or five non-pyramid planes (traced from the regression);
the V of steep faces in T-0475 and the pyramid climb in T-0238 touch pyramid faces, and keep the old plane
projection plus FallMove's stuck exit — substituting the port there pushed a climbing unit off its toe. The abbey
regression runs both knockback directions from live captures; without the port's horizontal push-off the old slide
stayed at the first zero-distance contact, with it the unit clears the door. `moveInAir` also has FallMove's other
exit (0x007614FA): from the second contact on, if the frame's slide has carried the unit further than both the
frame's horizontal motion and 1.18666613 times its vertical motion (0x00A37F84), it lands.

Live like-for-like (docs/protocol/movement.md, 2026-11-26): with the same knockback packet the original resets its
fall at z 89.97 and lands at (-8851.78, -189.29); ours now slides past the door and lands at (-8861.84, -194.67)
instead of stalling at the first contact. Our trace shows an upward contact at z 92.51 with a shape top plane, but
its `-normal.z >= cos50` guard rejects the contact (normal.z +0.001), so no `CMSG_MOVE_FALL_RESET` is sent.
FallSweep's restart (0x00760FC0) has no such normal test; that divergence is left for a separate task rather than
tuned here.

T-0450 decoded that capture's MovementInfo payloads directly (ACK at byte 17, FALL_RESET and FALL_LAND at byte 13):
(-8848.5400, -189.9000, 89.3100), (-8848.6318, -190.1281, 89.9654) and (-8851.7754, -189.2930, 89.3144). The
original lands 3.29 yd from the start with y +0.61 and has no packet at the six-frame mark, so the T-0354 test's
`moved.y < -3` / `length > 4` were tuned to our own six-frame output, not to the client's. That test now bounds the
six-frame state by 3.32 yd from the decoded FALL_RESET point (the original's own reset-to-land travel is 3.317 yd)
and keeps the reset delta's signs: T-0450 is 2.74 yd from that point, T-0354's slide about 10.5 yd. This is a
regression bound, not a claim of a match: T-0450's full offline knockback still lands at (-8857.17, -197.69,
89.31), 10.9 yd from the original's landing, and the FallSweep restart gap above remains open.

## Water walking (T-0464)

`CMovement_CollisionQueryFlags` (0x0075E3D0) adds query flag 0x10000 to the ground collision query when
`flags & 0x10000000` (WaterWalking, SMSG_MOVE_WATER_WALK) is set, `flags & 0x200000` (Swimming) is clear, and
either the movement's pitch at `CMovement+0x24` is strictly above the constant at 0x00A37F60
(-0.6457718f, about -37 degrees; bytes `bf 25 51 4d`) or `flags2 & 0x200` is set. The flag is rejected while
swimming or when the pitch gate fails; there is no live-water check on the unit in that function.

The flag alone does not make every liquid solid. `CMap_QueryCollision`'s liquid step filters instances by
LiquidType.dbc: `CMap_QueryTerrainLiquidCollision` (FUN_007A5A60, per ADT chunk, before
`CMapChunk_QueryLiquidCollision` 0x007A3CF0) and `CMapObjGroup_QueryLiquid` (0x007C94B0, per WMO group) both read
the type row (table base 0x00AD4074, rows 0x00AD4084, row count at 0x00AD4070, looked up by 0x0065C290 with the
descriptor 0x00AD407C) and keep an instance only when `byte[+8] & 0x4` is set. Query flag 0x20000 (a swimmer's
or flier's liquid surfaces) skips that filter and takes every liquid; that is why the flight path is untouched here.

openwow: `waterWalkAddsLiquids` is the pure gate above; `OnlineContext` copies `Session::moverWaterWalk()` and
`moverFlags2()` onto `PlayerController::waterWalking` / `moverFlags2`, and `gatherWaterWalkCollision` adds
`World::waterWalkCollisionTriangles` to the ground sweep (turning our down-facing liquid triangles face up).
`LiquidGrid` stores the flag-4 bit per ADT/WMO liquid instance when the tile is loaded. `CGUnit_C_UpdateSwimState`
(0x00730D10) has no WaterWalking-movement-flag gate: it still uses `Unit_GetLiquidLevel` (0x0077F1E0) depth, so
the swim-state decision is left alone. This is static RE plus doctests; no live two-client `.aura 546` comparison
was attempted.

## Hover (T-0081)

`CMovement_HoverStep` (0x00762980) runs for Hover (0x40000000, SMSG_MOVE_SET_HOVER) when not falling. The hover height
`h` is `CMovement+0xB4`; CMovement sits at `CGUnit_C+0x788`, so this is the unit's `+0x83C`, which
UNIT_FIELD_HOVERHEIGHT's callback (0x0071CA10) and PostInit set from the field (AzerothCore sends 1.0 for players;
the constructor's default is 1.0 too).
1. **Probe** (0x0075F520): the shape swept straight down by `2h`. With no hit there is nothing to hover over and the
   step becomes a fall (`CMovement_StartJump(0)`, then the fall step). A non-walkable face closer than `h` counts as
   `h` away; closer than the skin, as 0.
2. **Vertical:** `h - distance`, clamped to ±3.5 yards a second (0x00A37F90), plus the motion's own z (none on the
   ground), so a hover rises or sinks to its height over a few frames.
3. **Sweep** of the whole motion, as the swim step does: a walkable contact (`CMovement_IsWalkable(i, 0)`) slides the
   rest along its plane with the 0.001 push-off, any other goes through `CMovement_WallSlide`. A contact that took
   under a millisecond of the move counts as short; six in a row, or the move's time running out, end it.
4. **Transport:** only a step that slid along nothing calls `CMovement_UpdateTransport` with the last contact's GUID,
   else the probe's ground's.

The jump key does nothing while hovering (`CMovement_Jump` 0x009883F0: Hover without Swimming refuses it).
openwow: `PlayerController::moveHovering` and `hoverGround`, `hover` and `hoverHeight` from the session.

## Flying (T-0081)

Flying moves with the swim step, so it slides along what it meets. `CMovement_CollisionQueryFlags` (0x0075E3D0) adds
two kinds of triangles to a flier's query:
- **0x20000, the liquids' surfaces**, as the query returns them (facing up; the swim ceiling negates the same
  triangles). A flier coming down on water stops on its surface and flies along it, as on the ground. The decompiled
  branch is exact (0x0075E3D0): for `flags & 0x2000000` (Flying) the function returns `base | 0x200` when
  `flags2 & 0x4000` is set, and `base | 0x20200` otherwise. `base` is 0x100111 for a locally controlled unit.
- **0x200, the flight bounds:** each ADT's MFBO chunk (found through MHDR: flags 0x1, the offset at 0x24, 0x007D6EF0),
  a ceiling and a floor of 3x3 heights in whole yards, the corners half a tile apart from the tile's high corner.
  `CMap_QueryFlightBounds` (0x007A4590) fans each plane into 8 triangles around the middle corner, the ceiling's facing
  down and the floor's up. A ceiling triangle is left out when all its corners are above `trunc(box top + 1)`, a floor
  one when all are below `trunc(box bottom - 1)`. Most of Northrend's ceiling is at 1000 or 2000, its floor at -1000.

openwow: `PlayerController::gatherFlightCollision`, `TerrainCollision::flightBoundTriangles`,
`formats::AdtFile::flightBounds`. Our terrain liquid triangles face down, so the flier's gather turns them over.

**The 0x4000 bit and its ack (T-0465, static RE).** `Unit_HandleForcedMove` (0x007307A0) reads a packed GUID and a
u32 counter and dispatches 0x33E SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY to 0x006EF150(set=1) and 0x33F
SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY to 0x006EF150(set=0); the packets have no other payload.
0x006EF150 queues move event `0x39 - (set ? 1 : 0)`, i.e. 0x38 to set and 0x39 to clear, with the counter at event+0x4C
and event+0x51 = 1. In `CGUnit_ApplyMoveEvent` (0x006ED0F0) case 0x38 does `flags2 |= 0x4000` (CMovement+0x48) and
case 0x39 `flags2 &= ~0x4000`; both call `CGUnit_C_OnMoveEvent` (0x007413F0) at 0x006ED334 with ack opcode 0x340,
the applied float 1.0f / 0.0f, and the counter. The ack layout is the same as the can-fly ack 0x345:
packed GUID, u32 counter, MovementInfo, float applied. `CGUnit_C_SendMovePacket` (0x0071F0C0) and
`CGUnit_C_BuildMovePacket` (0x0071EF80) put the counter for opcodes in 0x00990370, the MovementInfo for those in
0x00990420, and the trailing float for those in 0x007151F0; 0x340 is in all three sets alongside 0x345. The
MovementInfo the client writes already carries the new flags2 bit. `MovementInfo_PutForOpcode` (0x007164B0) has no
0x340-specific fields (only opcode 199 writes just the time).

openwow: `ow::net::forcedFlagChange` maps 0x33E/0x33F to flags2 0x4000 and CMSG 0x340; `Session::onForcedFlagChange`
keeps it in `Session::m_moverFlags2` (and so in every subsequent MovementInfo), and `OnlineContext` copies it to
`PlayerController::canTransitionSwimFly`, where `gatherFlightCollision` skips `m_liquidCollision`. AzerothCore never
sends these opcodes, so the packets and the ack are checked by doctest against the decompiled rules, not against a
client capture or a live server.

**Checked against the original (2026-11-18, Owcastbar, packets compared):** with `.aura 11010` (Hover) on the Lake
Everstill bridge both float at 72.64 over the 71.64 deck, keep it walking, send no jump; after `.gm fly on` over the
lake both come down to the surface at 56.16 and fly along it, and drop in to swim once flying ends; under Northrend
tile 30_24's ceiling (1000, at 4000, 800) both climb to 997.97 and stay (the character is 2.031 tall).

## Checked against the original client (T-0079, 2026-10-22)

Both clients start at the same spot and facing with the same model (Owbot, a female human; openwow
`--character 1,1,0,0,0,0,0`) and run forward. The original's positions come from its own `MSG_MOVE_*`
packets in the hook capture, openwow's from the `-v` "player at" lines (every 2 s). openwow has to run in a
release-type build: the debug build with validation runs the player at 1 fps, and the capped frame step
makes it crawl.

```sh
tools/server.sh testing on && tools/server.sh start && tools/server.sh wait
tools/run-original.sh --hook &                                  # login screen, then:
tools/orig-lua.sh 'DefaultServerLogin("openwow", "openwow")'
tools/orig-lua.sh 'CharacterSelect_SelectCharacter(1) CharSelectEnterWorldButton:Click()'
tools/orig-lua.sh 'SendChatMessage(".go xyz -8949.95 -132.49 83.53 0 1.5708", "SAY")'   # x y z map orientation
tools/orig-lua.sh 'MoveForwardStart()'   # ... MoveForwardStop()
owtool pkt dump captures/<latest>.owpk --hex | tools/pkt_moves.py --from T0 --to T1
build/relwithdebinfo/src/app/openwow -v --map Azeroth --pos -8949.95 -132.49 83.53 --yaw 90 \
    --character 1,1,0,0,0,0,0 --player --autorun --frames 100000          # --yaw 90 = orientation pi/2
```

| Case | Original | openwow |
|---|---|---|
| Abbey doorway: `--pos -8915 -132.5 80.9`, east (`--yaw -90`), stops at an inner wall | -8908.74, -158.18, 81.94 | -8908.7, -158.2, 81.94 |
| West from the Northshire start: blocked by an obstacle at y = -119.4, slides north along it | gets free at x = -8946.27 | gets free at x = -8945.9 |
| Same run, terrain climb (z at y = -62) | 90.85 | 90.85 |
| Same run, a drop at y = -21.7 | falls (flag 0x1000) at x -8944.89 | airborne at x -8945.1 |
| Same run, on the hill (y = 40) | lands at -8947.36, 40.13, 139.38 | airborne at -8947.7, 40.3, 139.49 |
| Same run, ends on a too-steep slope, falling and landing in place | -8968.60, 89.40, 178.24 | -8968.5, 89.6, 178.5 |

**T-0216:** between y = 60 and 80 on that hill the original walks straight up at x ≈ -8958. Before T-0216,
openwow did the same only at about 60 fps. Uncapped, it went airborne at (-8962.3, 66.5) and drifted 4 yards
west. The cause was its one-frame step-up, which needed a walkable landing; the client climbs over frames
(the ground step above). After T-0216 every one of the original's 102 packet positions on the run (the
rock, the drop, the hill, the end) is within 0.85 yard of openwow's path at 60 fps (0.53 at 200 fps), with a
mean of 0.18. The largest is the fall's landing at y = 40; on y = 51..79 it is under 0.5, with no airborne
frames (the original has none there either). The doorway run ends at the original's (-8908.74, -158.18,
81.94) at both rates, within 0.2 yard horizontally on the way. Near its end the original hovers 0.9 yard up
for 4 s, sinking slowly, and ours stayed on the floor (T-0317, below). Stairs and a lone tree trunk were not run.

**T-0317 (the doorway hover).** A per-call trace of the original's `CMovement_GroundStep` and
`CMovement_FallStep` (the hook's `movement` group, `OW_TRACE_MOVE=1`, docs/re/hook.md; the client ran at
~200 fps) shows the hover is not a climb: flag 0x4000000 is clear throughout. Pressed into the corner of two
walls at (-8909.3, -157.2), the unit hangs over a ledge's outer corner on the edge of its pyramid (two pyramid
faces touch it), the wall slide's 0.001 push-off creeps it about 1 mm a step along +x, and the ground follow
lowers it down the pyramid's edge (1.31 down per yard) until it drops off and falls, keeping only the slow
creep as momentum. Ours did none of it: it climbed the plinth face straight up (no edge ride), fell back
every few frames, and stuck in the corner without the push-off. With the edge ride, the wall slide's
push-off, the ground step's exits, and the fall turning its momentum along what it slides on (FallMove), every
one of the capture's 28 doorway positions is within 0.16 yard of ours at 60 fps (master: 0.71). The T-0216
route at 60 fps: max 0.55, mean 0.10 over 120 positions (master: 0.85, 0.16); at 200 fps max 0.75, mean 0.19
(master: 0.78, 0.19). At 200 fps the doorway still misses the hover (as master: max 0.79 against the 200-fps
trace; ours stays on the floor at y -154.7 where the original rises): our stuck-climb fall (above) fires
there. That and the fall's own slide are T-0450.

The comparison: openwow with a per-frame position trace and `--frame-ms 16.6667` / `--frame-ms 5`. For each
of the original's `MSG_MOVE_*` positions, take the distance to the nearest point of the trace (T-0317: in 3D,
to the trace's path between frames, so a vertical drop between two frames is not counted as a miss).

## T-0545: the graveyard running jump

`captures/2026-11-25-092930.owpk` is the matching original capture: walking forward from
(-8935.33, -188.65, 80.42) facing 5.829 stops at (-8922.46, -194.96, 80.65); after backing up to
(-8927.53, -192.48, 80.53), `MSG_MOVE_JUMP` at 1578.132 lands at (-8922.41, -194.96, 80.65) at 1578.939,
with heartbeats at 1579.436 / 1579.951 and `MSG_MOVE_STOP` at (-8922.37, -194.96, 80.65) at 1580.190.
There is no `MSG_MOVE_FALL_RESET` in the arc.

The original bug report's climb onto z = 81.94 at (-8919.5, -195.9) was ours accepting a step-up from the
corner after wall-slide creep: `CMovement_StepUp` (0x00761B00) probes up, forward and down, and accepts walkable
ground under the landing; the old SAT sweep and its edge-on top-face contact plane reported that ground one
radius early (T-0544, T-0548). The per-face contact planes and the corrected clip/skin decisions are already on
master; with them the same jump lands at (-8922.44, -194.96, 80.654) and is still at (-8922.4, -194.96) half a
second later, inside the capture's samples. `tests/t0545_repro_test.cpp` pins those samples and the absence of a
fall reset.

A forward hold past the original's 1.25 s is not covered by the capture. Ours still creeps along the two
corner faces and eventually climbs after about 4 s: `CMovement_Sweep`'s remaining differences from the client
(T-0548) change which face and triangle the step-up reads there. That is a sweep-parity follow-up, not a
behaviour to invent a rule for; this test stops where the original's input stops.
