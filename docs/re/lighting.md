# Zone lighting, fog and sky (original client)

Implementation: `src/world/src/lighting.cpp` (light selection and keyframes), `src/world/shaders/sky.frag`,
`src/world/shaders/scene.glsl` (`sceneLight`, `applyFog`).

## Data
- **Light.dbc** (15 fields): id, map, position (x, y, z), falloff start, falloff end, 8 LightParams ids
  (0 = clear weather; others: underwater, storm, death, …). Positions and radii are in **placement space ×36**:
  `world = (32T − z/36, 32T − x/36, y/36)`, `radius = value/36` yards. Verified: light 77 (falloff 418–495 yd) is centred
  on Stormwind (−8801, 578). A light with radius 0 is the map's default (Azeroth: light 1 → params 12).
- **LightIntBand.dbc**: 18 bands per params id, record id = `params·18 − 17 + band`. Each record has a key count,
  16 times (half-minutes, 0..2879) and 16 colours as **0xRRGGBB**. Band meanings (data-checked for params 12 at noon
  unless noted): 0 direct light (#ff8800 by day, #6182a2 at night), 1 ambient (#68829a), 2 sky top (#001f49),
  3 sky middle, 4 band 1, 5 band 2, 6 smog/horizon (#b4b4b4), 7 fog (#4d788f), 8 shadow?, 9 sun (#fff7de),
  10 sun halo (#ffc78a), 11–13 clouds, 14–17 ocean/river close/far (unconfirmed).
- **LightFloatBand.dbc**: 6 bands per params id (`params·6 − 5 + band`), float values. 0 = fog end (×36:
  18000 → 500 yd), 1 = fog start scalar (start = end × 0.25), 2 = cloud density, 3–5 unconfirmed.

## Terrain shading (reverse-engineered, 2026-10-11)
- `CMapChunk_ParseSubchunks` (0x007C3A10) walks MCNK sub-chunks **sequentially** from header+0x80. It doesn't use
  the header offsets (openwow uses the offsets; both agree on the 12340 data).
- MCSH: bits are LSB-first, and a **set bit = shadowed** (0x007B7930 maps bits through `{0x0000, 0xFFFF}` at 0x00AEE214).
  `CMapChunk_BuildBaseAlphaTexels` (0x007B8B80) computes the base layer's weight as `255 − a1 − a2 − a3` and
  multiplies shadowed texels by **0xB2/256 ≈ 0.695**.
- So texture layers combine as a **weighted sum** (base = 1 − Σ other alphas), and shadows dim the result to about 70%.
  An earlier openwow version used sequential `mix()` and removed all direct light in shadow. Both were wrong.
- Lighting is clamped to 1 per channel (D3D9 fixed function); without the clamp, direct #ff8800 + ambient overexposes.

## WMO group lighting
MOGP flags: 0x4 has vertex colours (MOCV), 0x8 exterior, 0x40 exterior-lit, 0x2000 interior. Stormwind's groups are
`0x2841` (interior | exterior-lit, **no MOCV**) and must use the zone light. Treating every interior group as
`MOCV × 2` rendered them at double brightness (user report, 2026-10-11). Current rule: baked (`MOCV × 2`) only if
0x4 is set and 0x40 isn't. Verified side by side in Stormwind's Trade District and inside Northshire Abbey.

## Side-by-side status (2026-10-11, game time 11:36–11:42)
Northshire road and Stormwind Trade District match the original closely in brightness and hue. Remaining: the
original is slightly warmer/browner (likely the sun direction), and it has ground clutter (grass tufts) that
openwow doesn't draw yet.

## Evaluation (openwow)
Local lights get full weight inside their inner radius and fade linearly to 0 at the outer radius. Weights are
capped so they sum to ≤ 1, and the default light takes the remainder. Keyframes interpolate linearly around a
circular day. Shading: `tex × min(ambient + direct × max(n·l, 0), 1)`. Shadowed terrain × 0.695.

## Not yet verified (T-0039)
- **Sun direction**: `approximateSunDirection()` is a guess (rises east at 06:00, about 60° at noon, sets west).
  The original's sun path (and whether direct light is dimmed at night) still has to be reverse-engineered.
- How the original combines overlapping lights (ordering, caps).
- The sky dome's band elevations (`sky.frag` stops), clouds, the LightSkybox M2 skyboxes, stars, and the moon.
- Exact first-person camera matching (the original's first-person camera looked straight down; `MoveViewUpStart`
  had no effect; the third-person default was used instead).
