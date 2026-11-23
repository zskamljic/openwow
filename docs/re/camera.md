# Camera

The third-person camera's collision (T-0080). Addresses are Wow.exe 3.3.5a build 12340; symbol rows are in
`re/symbols/functions.tsv` and `globals.tsv`.

## Where it runs

`Camera_Update` (0x00606F90) is the per-frame camera update for the unit it follows. It calls
`Camera_Collide` (0x00605D60) with the target point, the wanted distance and height, and then places the
camera from the result (0x00601D60, then 0x006061D0).

The camera object's fields that the collision reads (dword indices on `this`; names are guesses from use):

| Field | Use |
|---|---|
| `[0x0E]` | near clip (the frustum test's near plane; also the "too close to test" bound) |
| `[0x11]` | field of view (the frustum test's projection) |
| `[0x26]` | flags: 0x8 skips collision, 0x100000 / 0x200000 adjust the pivot bound, 0x10000 / 0x20000 are set from the result |
| `[0x46]`, `[0x7A]` | distances: the test uses the larger, the result is clamped to `[0x46]` |
| `[0x4A]`, `[0x86]` | pivot heights: the test uses the larger, `[0x4A]` bounds the result |
| `[0x4F]` | a pivot offset along the camera's up vector |
| `[0x22..0x23]` | the followed object's GUID |

## Camera_Collide (0x00605D60)

Every probe is a **segment** test, `World_Intersect` (0x0077F310, thunk to 0x007A3B70): start, end, a hit
fraction `t`, and flags `0x100171`, plus `0x20000` when the CVar `cameraWaterCollision` is on. That CVar
defaults to **"1"** (0x00C249B4), so the camera stops at water surfaces by default.

**What the camera hits in a WMO** (T-0235). Map objects go through 0x007A30D0: per group in reach, the group's
faces through its BSP (0x007AF200 -> 0x007CB2F0 -> leaves 0x007C9A00 -> 0x007C6C30), then for flag 0x1 the
group's doodads (0x007A2760). 0x007AE140 turns the query flags into a mask of MOPY flags to **skip**: 0xEE by
default, 0xC6 with 0x10, less 0x24 with 0x20, less 0x02 without 0x40, less 0x40 without 0x4000 (0x80 and over: 0x2CA;
0x1000000 adds 0x100). For the camera's 0x100171 that is **0x82**: every face but those flagged 0x02 ("no camera
collision"); 0x80 is the walk's own visited bit. So the camera stops at render-only and detail faces that movement
walks through. openwow: `CollisionUse::Camera` (collision.hpp), `WmoGroup::cameraCollides`.

1. **Pivot height.** A ray goes up from `target + kCameraMinHeight` (5/6 yard, 0x00A1E324) for the rest of
   the height (at least `kCameraMargin`, 1/9 yard, 0x00A1E354). A hit shortens it to `t` times its length,
   and, when that changed the length, by another 1/9 yard (but not below 1/9). If the followed object is a
   unit, the height is kept at least its `+0x854` value (times 0.75 unless it is the active player and
   `0x00BD19B8` is set). The result is clamped to `[kCameraMinHeight, [0x4A]]`.
2. **Distance.** A ray from the pivot back along the view for the distance (plus the `[0x4F]` offset along
   up, scaled by the height's hit fraction). A hit multiplies the distance by `t`.
3. **Frustum pull-in.** `Camera_FrustumPullIn` (0x006059E0), when the distance is above 2^-20 (0x009F1224).
   Its eye is the camera after the ray (`Camera_PositionFromPivot`, 0x00601D60) and it looks at the pivot;
   see [the frustum pull-in](#the-frustum-pull-in) below. It returns a shorter distance when world geometry lies
   beside the ray, inside the camera's near-plane rectangle swept to the pivot.
4. **Margin.** If steps 2 or 3 changed the distance, it loses another 1/9 yard (not below 0). It is clamped
   to `[0x46]`.

The ray and the pull-in run only while `distance - near` is above 2^-20. The margin compares with the
distance from before the ray. The return value has 0x20000 set when the height was cut and 0x10000 when
the distance was.

## The frustum pull-in

`Camera_FrustumPullIn(this, &distance, eye, pivot, flags)` (0x006059E0; flags are Camera_Collide's
`0x100171 | 0x20000`):

1. `len = distance - near`, with near = `[0x0E]`. If `len < 0.001` (0x00A1E34C) the distance becomes **0**.
   If the eye is on the pivot, nothing happens.
2. A view from the eye to the pivot (`Matrix_LookAt`, 0x006BFE60: right = f × up, up = right × f). The
   up hint is **the view crossed with world x** (`d × (1,0,0)`), or with world y when that is degenerate, not
   world z. For a level view it is vertical anyway. For a view pitched along ±x it is horizontal, and the
   rectangle below turns on its side.
3. The camera's projection: `CCamera_GetFov` (vfunc 0, 0x005FF500) is `+0x40 + +0x138` clamped to
   (0, 3.1241393]. `Matrix_PerspectiveDiagonal` (0x006BFE00) treats it as a **diagonal** field of view:
   fovY = fov / sqrt(1 + aspect²), with aspect `[0x11]`. `Frustum_Corners` (0x006BF6D0) unprojects the
   near-plane corners.
4. `Camera_FrustumVolume` (0x005FF670) scales those four corners about their centre and adds the same four
   moved by `d · len`. The result is a box from the near plane to the pivot.
5. `Camera_FrustumTriangles` (0x006057B0) runs twice on that box: at scale 1.0 with `flags & 0x30000`
   (water, when `cameraWaterCollision` is on), and at scale 1.75 (`kCameraFrustumScale`) with the other flags
   (the world). Each gathers the triangles in the box and maps them into its unit cube
   (`Volume_UnitCubeMatrix`, 0x00791640: z 0 at the near plane, 1 at the pivot). It clips them to the cube
   (`Clip_PolygonToUnitCube`, 0x00791380, Sutherland-Hodgman with the outcodes of 0x0078FFA0) and keeps the
   largest clipped z.
6. If any triangle survived either pass, `distance -= z · len` (not below 0). The camera comes in until the
   obstruction nearest the pivot sits at its near plane, so nothing the ray passed beside can cut into the
   view.

The original's run-time values (OWPEEK of the camera at `*(*(0x00B7436C) + 0x7E20)`, 1920x1200): near
`+0x38` 0.2 (the static default at 0x00ADEED4 is 0.1), far `+0x3C` 791.67, fov `+0x40` pi/2, aspect `+0x44`
1.6, `+0x138` 0. The near rectangle is then 0.0884 x 0.1415 yards (half-extents), and 0.155 x 0.248 at 1.75.
At run time `+0x118` holds the distance **before** the 1/9 margin, `+0x120` the pitch (positive looks down)
and `+0x128` the pivot height (1.7463 for a human male).

### Checked against the original (T-0214)

The test: Northshire, flat-ish grass at (-8881.29, -127.545, 81.2911); the original as Owbot, openwow as
Owtwo at the same spot. The view looks up (original pitch -0.27157), so the camera sinks behind the character
until the ray meets the ground. Wanted distance 11.797, pivot 1.7463. Distances are from the pivot, before
the margin.

| Facing | Ray only (ours) | ours, z-up hint | ours | original (`+0x118`) |
|---|---|---|---|---|
| 0 (north, +x) | 5.2200 | 4.8872 | **4.6116** | **4.6186** |
| 90 (+y) | 9.5748 | (same as ours) | **9.0622** | **9.0007** |

Facing north, the final camera positions differ by 9 mm: ours (-8885.623, -127.545, 81.830), the original
(-8885.632, -127.545, 81.828). The z-up column shows that the up hint matters: a conventional up vector is
27 cm off. At 90 degrees both up hints give the same box. The 6 cm left there is about 1.7 cm of terrain
height at the 0.27-rad grazing angle; it was not chased further.

Recipe (`tools/server.sh testing on`, the original logged in as Owbot, see docs/re/hook.md):

```sh
tools/orig-lua.sh 'SendChatMessage(".go xyz -8881.29 -127.545 81.2911 0 0", "SAY") OwPrint("sent")'
tools/orig-lua.sh 'CameraZoomIn(50) OwPrint(1)'; tools/orig-lua.sh 'CameraZoomOut(8) OwPrint(1)'
tools/orig-lua.sh 'MoveViewDownStart() OwPrint(1)'; tools/orig-lua.sh 'MoveViewDownStop() OwPrint(1)'  # repeat to taste
tools/orig-lua.sh 'ConsoleExec("OWPEEK 0xB7436C 1")'   # WorldFrame; the camera is at its +0x7E20
tools/orig-lua.sh 'ConsoleExec("OWPEEK <camera+0x118> 6")'   # distance, ?, pitch, ?, pivot height
openwow --no-validate --novsync --login owtest:owtest --char Owtwo --camera-pitch 15.56 \
    --camera-distance 11.797 --eye-height 1.7463 --frames 150 -v | grep 'scene: camera at'
```

Owtwo's camera starts at the orientation it logs in with (`characters.orientation`). A run with `--face DEG`
stores the new facing on logout, so the next run starts there.

`CommentatorSetCameraCollision(bool)` writes 0x00ACE4F0, but no reader of that address turned up by xref.

## Water (T-0215)

`cameraWaterCollision` (default "1") adds world intersect flag 0x20000. With it, the terrain path of the world
intersect (0x007A3570, per map chunk) also tests the chunk's MH2O liquid instances (the list at chunk `+0x108`).
For each cell the segment crosses that has liquid (`FUN_007CE1F0`), it tests two triangles from the instance's
vertex grid, split from vertex (row, column) to (row + 1, column + 1). The triangle test (`FUN_009836B0`,
Möller–Trumbore) is **two-sided**, so water stops the camera from above and from below. Flag 0x10000 on its own
would take only the liquid types whose LiquidType flags have 0x4 set.

**The unit's water state** (`Camera_WaterState`, 0x006049C0, every frame). If the followed unit's movement has
a liquid level (`*(unit+0xB8)`: `+0x7C & 0x20`, level `+0x80`; `FUN_0077F1E0`), then depth = level − feet z.
The camera flags become 0x100000 (**at the surface**) when depth ≤ the unit's height − 2/9 (`kCameraWaterLift`,
0x00A1EA24), else 0x200000 (**submerged**). The unit's height is `+0x854` or `+0xAC · +0x98`, depending on a
model flag. The depth goes to Camera_Collide, which uses it for the pivot:

- at the surface: the ray up starts at depth + 2/9 instead of 5/6, and the pivot may go at least that high,
  so the pivot stays 2/9 yard above the water;
- submerged: the pivot may go no higher than depth − 5/6 (but at least 5/6): it stays under the water.

**The water line** (`Camera_KeepOffWaterLine`, 0x006061D0, after the camera is placed). A vertical segment
from 2/9 above the camera to 2/9 below it is tested against liquid only. If a surface is that close, the
camera moves to 2/9 under it (a surface above) or 2/9 over it (a surface below). Then a frustum test of the
world (0x100171, scale 1.75) runs from there, and if that finds anything, the camera goes back onto the view
at the distance it gives.

**The view's pitch** (Camera_Update). Going from at-the-surface to submerged turns the pitch to
`cameraSubmergeFinalPitch`; the reverse turns it to `cameraSurfaceFinalPitch`. Both default to 5 degrees
down. The turn runs at `cameraPitchSmoothSpeed`, 45 degrees a second (`Camera_TurnPitch`, 0x00601190).
`cameraDive`, `cameraSurfacePitch` (0) and `cameraSubmergePitch` (18) drive another block, which acts on the
movement rather than on the camera: below.

### Diving (cameraDive, T-0237)

A swimmer moves along its pitch (movement `+0x5C`, positive up): `CMovement_ComputeDirection` (0x00987E30) makes
the direction `(cos p cos f, cos p sin f, sin p)` while swimming or flying. The pitch comes from the view, with a
dead zone that keeps a swimmer at the surface from diving at every glance down. With `v` the view pitch
(camera `+0x120` + `+0x130`, positive down, clamped to +-89 degrees):

- **Steering** (`0x006023D0`, called by the mouse-move handler 0x005FBA60 while the mouse steers, and by
  0x005FA170 when both buttons go down): the facing takes the camera's yaw and the pitch takes `-v`, but `0`
  when cameraDive is on, camera flag 0x100 is off, the unit is not drunk, and either the camera is **at the
  surface** (0x100000) with `0 < v < cameraSubmergePitch`, or **submerged** (0x200000) with
  `cameraSurfacePitch < v < 0`. The pitch then goes through `InputControl_SetPitch` (0x005FBE70: negated, plus
  a vehicle seat's pitch) to 0x005FB3A0, 0x0072EAD0 and 0x006EE460, which queues the move event (sent as
  `MSG_MOVE_SET_PITCH`). The view turning by itself (the 5 degrees on diving) moves no mouse, so it leaves the
  pitch alone.
- **Levelling** (Camera_Update, every frame): if the followed object is a unit that swims (movement flags
  0x200000), is not a drunk player (0x004F7290, the drunk fraction from `PLAYER_BYTES_3`), is not moving by
  click-to-move (0x00721F90: the active player with the CTM action 0x00CA11F4 not 0xD), and has a pitch
  (vtable `+0x14C`, the one `Script_GetUnitPitch` reads) other than 0, then with cameraDive on the pitch is set to
  0 when the camera is at the surface, cameraSubmergePitch > 0, and either the mouse does not steer
  (`InputControl +4 & 0x2000001`: 0x1 the right button, 0x2000000 mouselook) or `0 < v < cameraSubmergePitch`;
  or submerged, cameraSurfacePitch < 0, and either no steering or `cameraSurfacePitch < v < 0`. The view here also
  adds camera `+0x134`.

With the defaults (0 and 18 degrees): at the surface, a view up to 18 degrees down swims level and anything
steeper dives; letting go of the mouse at the surface levels the stroke; under water the pitch stays what the
last steer made it. `InputControl` is the singleton at `*0x00C24954` (0x005F95D0 returns it).

openwow: `PlayerController::updateSwimPitch` (player.cpp; `swimPitch()`, `MoveState::pitch`), the motion in
`updateSwim`, the packet in `MovementSender`; `tests/player_test.cpp` ("the swim pitch follows the steered view")
and `tests/movement_sender_test.cpp`. Drunk, click-to-move, mouselook mode and vehicles are not there yet.

CVars (registered in 0x005FD910; the global holds the CVar): cameraWaterCollision 0x00C249B4, cameraDive
0x00C249A0, cameraSurfacePitch 0x00C2499C, cameraSubmergePitch 0x00C24998, cameraSurfaceFinalPitch 0x00C24994,
cameraSubmergeFinalPitch 0x00C24990, cameraPitchSmoothSpeed 0x00C24E38. All are in degrees (× 0x009E2B40).

### Checked against the original

At Lake Everstill, where the water is at 56.1615 (the lake's height to 0.1 is 56.2). The original ran as Owbot
and openwow as Owtwo, with the camera at a pitch of 1.0448 down and a wanted distance of 6.

| Where | Original | openwow |
|---|---|---|
| on the Lakeshire bridge (z 71.6), 15 yards over the water | flags 0xD6: no water state | no water state |
| swimming at the surface, feet 54.6335 | flag 0x100000; pivot 1.7512 above the feet, against water + 2/9 = 1.7502 | (not compared, see below) |
| the abbey doorway (-8908.74, -155.5, 81.94), facing +y, pitch 1.0448 down, pivot 1.746 | camera (-8908.74, -156.36, **85.17**): stopped at 1.8266 | camera (-8908.740, -156.360, **85.167**) (T-0235; before, the full distance) |
| (-9328.62, -2234.89), feet at 50, submerged | camera (-9331.238, -2235.165, **55.939**), flags 0x042100D6 | camera (-9331.237, -2235.165, **55.942**) |

Submerged, the camera stops at the surface from below and then keeps 2/9 under it. Before the water line was
in, ours was at 56.063. The surface case was not compared side by side: ours sank 0.45 yard after logging in
at the surface, so the two did not stand at the same height (fixed by the client's swim test, T-0236: ours now stays
at 54.561). A GM `.summon` of an offline character
writes the summoner's exact position into it, which is how both stood on the same spot submerged.

## The fade as it closes in (T-0420)

At the end of `Camera_Update` (`0x00606F90`) the camera fades the unit it looks at: d = the distance after collision
minus the near clip (`+0x38`, 0.2). From `0x00A1E308` (1.8315) on it is 255; at or under `0x00A1E344` (1/360) it is
0; between, `0x008CA080`'s cosine blend `(1 - cos(t·pi)) / 2 × 255` of t = (d - end) / (start - end), rounded to
even. While the distance is under the pivot height (`+0x128`) and the pitch (`+0x120`, positive looks down) is under
`0x00A1EA7C` (-68 degrees: looking up from below), the start is divided by ((-pi/2 - pitch) × `0x00A1EA78` (-2.6043))²
unless that factor is under 2^-22. In the barber shop (`0x00BD19B8`) the start is a third. `0x004F8660` passes the
byte to `CGUnit_C_SetCameraFadeAlpha` (`0x00737390`), which keeps it at `+0xCB` (and passes it to a vehicle's
passengers); the M2 alpha is `+0xCB` × the fade byte / 65025 (`0x0071AC30`). Left out by openwow: the barber shop, a
vehicle's start and end from its model bounds and the vehicle checks of `0x004F8660`, and the timed fade of a view
change (camera flag 0x40000000 with 0x8000 or the sign bit, over `+0x274` ms).

Checked (Owcastbar in Goldshire, 1920x1200): the original zoomed to 1.4994 yards (camera +0x118; pitch 0.1745,
pivot 1.8643) and ours at its 1.5-yard minimum (fade byte 205, logged at -v as "the camera fades us to") show the robe
equally see-through (`.re-cache/T-0420/cmp-crop.png`). openwow: `world::cameraProximityFade` (player.cpp),
`PlayerController::cameraFade`, `AuraFades::setCameraFade`. The script function `wheel(n)` zooms ours.

## openwow

`PlayerController::camera` (`src/world/src/player.cpp`) does steps 1 to 4 with the client's constants:
the ray is a 0.001-yard cube sweep, and step 3 is `ow::world::frustumPullIn` (`collision.cpp`) with the
original's run-time near clip and fov and the window's aspect ratio (`PlayerController::setCameraAspect`, called by
the app each frame). Tests: `tests/collision_test.cpp` (the rectangle, the pull-in past a wall beside the
view, the turned rectangle) and `tests/player_test.cpp`. The water: `World::liquidTriangles` (the MH2O cells
from `LiquidGrid::triangles`), probed in both windings, the 1.0 frustum pass, the pivot rule, the water line
and the pitch turn (`PlayerController::updateCameraWater`); tests in `tests/player_test.cpp` (T-0215) and
`tests/liquid_grid_test.cpp`. The swim lift we had before (1.1 yards, our own value) is gone.

The saved view (T-0490): `cameraView` (account group, default 2) and `cameraSavedDistance` /
`cameraSavedPitch` (character group, defaults 5.55 / 10 degrees) are registered from the client's table at
`0x00AD1BA8`. `GameUi::framesReady` waits for account-data types 0 and 1 like the client's `VARIABLES_LOADED`
(`0x00518BF0`), loads their `SET` lines into the CVars and calls `app::applySavedCamera` before entering the
world. Leaving it calls `app::saveCamera`: the wanted distance (`+0x1E8`) and pitch (`+0x230`, degrees, with our
opposite sign) are formatted with `%f` through `ConsoleVar_ApplyValue` (`0x005FF320`), then the changed cache is
uploaded (`docs/protocol/account-data.md`). Verified live on Owshield: the original had `+0x118 = 5.55` and
`+0x120 = 0.17453292` rad (10 degrees down); ours applied 5.55 / -0.174533 rad. Regression:
`tests/config_cache_test.cpp`.

Not done yet:
- the WMO liquids in the camera's water test (the map-object path 0x007A30D0 is not read), and the pivot height the original uses while swimming (`[0x4A]` 1.5308, against 1.7463 standing; ours
  keeps `eyeHeight`);
- the unit-height floor of step 1 and the `[0x4F]` offset;
- smoothing (`cameraDistanceSmoothSpeed`, `cameraHeightSmoothSpeed` and the other CVars registered in
  0x005FD910), except the water's pitch turn;
- a WMO wall, a low ceiling and a corridor compared with the original (only terrain is, above).
