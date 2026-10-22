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

1. **Pivot height.** A ray goes up from `target + kCameraMinHeight` (5/6 yard, 0x00A1E324) for the rest of
   the height (at least `kCameraMargin`, 1/9 yard, 0x00A1E354). A hit shortens it to `t` times its length,
   and, when that changed the length, by another 1/9 yard (but not below 1/9). If the followed object is a
   unit, the height is kept at least its `+0x854` value (times 0.75 unless it is the active player and
   `0x00BD19B8` is set). The result is clamped to `[kCameraMinHeight, [0x4A]]`.
2. **Distance.** A ray from the pivot back along the view for the distance (plus the `[0x4F]` offset along
   up, scaled by the height's hit fraction). A hit multiplies the distance by `t`.
3. **Frustum pull-in.** `Camera_FrustumPullIn` (0x006059E0) looks from the pivot toward the camera with the
   camera's own projection, takes the near-plane quad (0x006BF6D0) and scales it about its centre by 1.0 and
   by 1.75 (`kCameraFrustumScale`, 0x00A1EA74). For each, `Camera_FrustumTriangles` (0x006057B0) collects the
   world's triangles in that volume, clips them in view space, and keeps the largest clipped depth. The
   distance drops by that fraction of `distance - near`.
4. **Margin.** If steps 2 or 3 changed the distance, it loses another 1/9 yard (not below 0). It is clamped
   to `[0x46]`.

The return value has 0x20000 set when the height was cut and 0x10000 when the distance was.

`CommentatorSetCameraCollision(bool)` writes 0x00ACE4F0, but no reader of that address turned up by xref.

## openwow

`PlayerController::camera` (`src/world/src/player.cpp`) does steps 1, 2 and 4 with the client's constants:
the ray is a 0.001-yard cube sweep. Step 3 is approximated by sweeping a 0.1-yard cube instead of the ray in
step 2, because the client's near clip and field of view (the base camera's `[0x0E]` and `[0x11]`) have not
been read yet. The cube is kept smaller than the 1/9-yard margin, so a pivot lowered under a ceiling does
not start inside it.

Not done yet:
- the frustum pull-in itself (needs the near clip and field of view, and 0x00791380's clipping);
- water collision (`cameraWaterCollision`): our collision triangles hold no liquid surfaces, so the swim
  lift (`kSwimCameraLift`) still keeps the camera out of the water;
- the unit-height floor of step 1 and the `[0x4F]` offset;
- smoothing (`cameraDistanceSmoothSpeed`, `cameraHeightSmoothSpeed` and the other CVars registered in
  0x005FD910) and the surface/submerge pitch;
- checking the result against the original client (read the camera position with the hook).
