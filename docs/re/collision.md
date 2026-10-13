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

openwow gathers the same three sources:
- **Terrain:** each cell is split into 4 triangles around its inner vertex, the same split `terrainHeight`
  uses. Holes are skipped.
- **WMO:** triangles from the BSP leaves (MOBN/MOBR) inside the box.
- **M2:** the doodad collision meshes.

**WMO face filter (unverified).** openwow keeps a WMO triangle when its MOPY flags have 0x08 (collision),
or 0x20 (render) without 0x04 (detail). That is the usual reading of the flags; the client's own filter
inside `FUN_007A55E0` is not RE'd yet.

**Winding.** Collision is one-sided, so every triangle must face outward. The winding
`(v1 − v0) × (v2 − v0)` points outward for more than 97% of Northshire Abbey's WMO faces (checked against
MONR) and of the M2 collision triangles in tile 32_48 (checked against the M2's face normals at 0xE8).
`tests/collision_test.cpp` checks this.

## Sweep
`CMovement_Sweep` (0x0075F9D0) moves the shape along a direction and returns the earliest contact, its
triangle and the contact planes.
- **The client:** for each shape face that faces the motion, it clips the triangles against the face's
  swept prism (`Collide_SweepFace`, 0x0075C5A0). Then it does the reverse: triangle faces against the
  shape's vertices (0x0075CD70). Only triangles whose normal faces against the motion count (n·d ≤ −1e-5).
- **openwow:** computes the same contact exactly, as the separating-axis time of impact of two convex
  shapes. The candidate axes are the shape's face normals, the triangle normal, and the 7 × 3 edge cross
  products. The sweep has the same one-sidedness and stops 1/720 short (0x00A37F14).
- **Overlap at the start:** a shape that starts less than 0.01 deep in a triangle is in contact. Rounding
  leaves a unit standing on the ground that far inside it, and ignoring it made the player fall through the
  terrain. Deeper overlaps are ignored, so a unit can leave geometry it was placed inside.

## Moving
`CMovement_ExecuteMove` (0x00762E00) splits the move and dispatches on the movement flags:

| Mode | Function |
|---|---|
| swimming | 0x00760B40 |
| falling (0x1000) | 0x007618B0 |
| hover (0x40000000) | 0x00762980 |
| ground | `CMovement_GroundStep` 0x007620F0 |

**Ground step (0x007620F0):**
1. Sweep along the move.
2. At a walkable contact (normal z > cos 50°, 0x00A37F0C; cos 80° for units the client doesn't control),
   keep the horizontal motion and climb along the plane (`CMovement_ClimbOffset`, 0x0075E0C0).
3. At a wall, try a step-up. Failing that, slide along the wall horizontally (`CMovement_WallSlide`,
   0x0075E250).
4. After 5 short moves, give up.
5. Follow the ground down by the distance moved × 1.8494, so slopes up to 61.6° are followed.
6. With no walkable ground below, call `CMovement_StartJump(0)`: the unit falls.

**Step-up (`CMovement_StepUp`, 0x00761B00):**
1. Sweep up by the step height.
2. Sweep forward by max(radius + 1/720, step height × 1.1918), the latter being tan 50° (0x00A37F78).
3. Sweep down.
4. On a walkable landing, the client sets movement flag 0x4000000 and stores the start z at `+0x88`. The
   climb then finishes over the next frames, limited by `CMovement_StepHeightLeft` (0x006E9520).

openwow probes the same way. It accepts only a **face-on** landing on walkable ground: if the pyramid
rests on the step's edge, the pyramid's 0.57 yards are added to the 1-yard step. After that it moves the
frame's step and lets the pyramid ride up the rest.

**Differences from the client (deliberate or not yet RE'd):**
- **Not loaded yet:** where the terrain tile isn't loaded, the player keeps its height. The client falls
  when its cache is empty, but it never runs before its tiles are in.
- **Air control:** while airborne, input still steers. The client keeps the take-off momentum.
- **Not implemented:** swimming, hover and flying collision; transports.
- **Camera:** openwow sweeps a 0.2-yard cube from the head to the orbit position and stops the camera at
  the first contact. The client's camera collision (`CommentatorSetCameraCollision`,
  `cameraWaterCollision`) is not RE'd yet.
