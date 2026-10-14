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
  `CMapChunk_BuildBaseAlphaTexels` (0x007B8B80) computes `255 − a1 − a2 − a3` and multiplies shadowed texels by
  **0xB2/256 ≈ 0.695**; `0x007B88D0` bakes the same factor into each layer's 8-bit alpha texture.
- **Texture layers blend in order, each lerped over the ones below it** (T-0045, 2026-10-14):
  `c = mix(mix(mix(t0, t1, a1), t2, a2), t3, a3)`. The evidence is the client's own terrain pixel shader: the
  OpenGL variants are ARB assembly text in `Shaders\Pixel\arbfp1\Terrain3.bls` (96 programs; the four-layer
  ones do `ADD R2, t1, -t0; MAD R2, a.x, R2, t0`, then the same with t2/a.y and t3/a.z; shadow in a.w).
  **Not a weighted sum.** 0x007B8B80 was read as proof of one (T-0039), but it only builds a per-layer texture for
  one of `CMapChunk_BuildAlphaTexture`'s (0x007B8E20) generation formats: genformat 3 → 0x007B75B0/0x007B76F0
  (A4R4G4B4, 4-bit alpha per layer), genformat 2 → 0x007B88D0 (ARGB8 per layer, shadow applied) or 0x007B8B80.
  The data agrees: neighbouring chunks often list the same textures in a different slot order, and their alpha
  *values* continue across the border slot by slot. Only in-order blending makes that continuous. With a
  weighted sum the Northshire road (Azeroth_32_48, chunks (3,12)/(3,13): dirt 15 + cobble 8 on one side, cobble
  15 + dirt 8 on the other) showed all-dirt next to all-cobble along a straight line.
  (An even earlier openwow version did use `mix()`; T-0039 replaced it and is where the seam came from.)
  Checked against the original client at the same spot (2026-10-14): continuous road, same layout as ours; its
  colours are warmer and more saturated, which is a separate gap (MCCV vertex colours and specular, T-0103).
- Shadows dim the result to about 70%: the client's shader does `0.7 + 0.3 × light` from the shadow channel.
- Lighting is clamped to 1 per channel (D3D9 fixed function); without the clamp, direct #ff8800 + ambient overexposes.

## Terrain shadows: baked MCSH vs dynamic shadow maps (T-0105)

- `CMapChunk_CreateLayerAlpha` (`0x007B9890`) bakes MCSH into the alpha texture when render flag 0x40 of
  `0x00CD774C` is set (it is in the default configuration: the flag word read 0x1F104F73), otherwise
  `CMapChunk_CreateShadowTexture` (`0x007B9950`) builds a separate texture. Both read MCSH row-major,
  LSB-first (`CMapChunk_BuildShadowTexels` `0x007B7930`; `0x007B79A0` is a variant chosen by a chunk bit) —
  exactly as openwow does.
- **The original's default `extShadowQuality 5` replaces the baked shadows with real-time shadow maps**
  (the terrain pixel programs' `texture[5]` comparisons): trees cast shadows for the current light direction.
  From one fixed camera above the Northshire road (2026-10-14, 14:45), `SetCVar("extShadowQuality", "0")`
  shows the baked MCSH pattern and `"5"` a different, tree-shaped one in which the baked shadow is gone.
- openwow (baked MCSH) against those captures: RMSE 0.035 to `extShadowQuality 0`, 0.047 to `5`; the shapes
  match the 0 capture. So the "shadows in the wrong place" seen in T-0103 were the original's dynamic shadows,
  not an MCSH bug. Dynamic shadows are not implemented (T-0108). Compare terrain with `extShadowQuality 0`
  until then.

## WMO group lighting
MOGP flags: 0x4 has vertex colours (MOCV), 0x8 exterior, 0x40 exterior-lit, 0x2000 interior. Stormwind's groups are
`0x2841` (interior | exterior-lit, **no MOCV**) and must use the zone light. Treating every interior group as
`MOCV × 2` rendered them at double brightness (user report, 2026-10-11). Current rule: baked (`MOCV × 2`) only if
0x4 is set and 0x40 isn't. Verified side by side in Stormwind's Trade District and inside Northshire Abbey.

## Side-by-side status (2026-10-11, game time 11:36–11:42)
Northshire road and Stormwind Trade District match the original closely in brightness and hue. Remaining: the
original is slightly warmer/browner (likely the sun direction), and it has ground clutter (grass tufts) that
openwow doesn't draw yet. (2026-10-14: the warmth was the light direction and the glow post-process, see
[World light direction](#world-light-direction-verified-t-0103).)

## Evaluation (openwow)
Local lights get full weight inside their inner radius and fade linearly to 0 at the outer radius. Weights are
capped so they sum to ≤ 1, and the default light takes the remainder. Keyframes interpolate linearly around a
circular day. Shading: `tex × min(ambient + direct × max(n·l, 0), 1)`. Shadowed terrain × 0.695.

## World light direction (verified, T-0103)

The direction that lights terrain, models and WMO exteriors is **not the sun the sky draws**.
`DayNight_UpdateLightDirection` (`0x007EEA90`) computes it every frame from the DayNight time of day
(`0x00D38B04`, 0..1) and stores the direction the light *travels* at `0x00D38C9C` (DayNight `0x00D38B00`
+ 0x19C); `World_ApplyDayNightLight` (`0x007816F0`) copies it into the world light through
`CGxLight_SetDirection` (`0x00834AE0`, which normalises it).

```
phi(t)  = keyframes {0.00: 2.2165682, 0.25: 1.9198623, 0.50: 2.2165682, 0.75: 1.9198623}
          (linear, wrapping at midnight; LightBand_Interpolate 0x007ED3B0 on a table built at 0x00D390E4)
theta   = 3.926991 (5π/4) at every key (table at 0x00D390C4)
cos(a) ≈ c = 1 − (6 − 4f)·f²  with  x = a/π (0x00A1E8D4), f = frac(x), negated when ⌊x⌋ is odd
sin(a) = cos(a − π/2)
travel  = (cos θ · sin φ,  sin θ · sin φ,  cos φ)
```

So the light always comes from the north-west (azimuth 225°: +x is north, +y west), never sets, and only
its elevation moves: about 37° at 00:00 and 12:00, about 20° at 06:00 and 18:00. The cubic cosine is off by
up to ~2%; openwow reproduces it (`ow::world::lightDirection`, `src/world/src/lighting.cpp`).

**Verified against the running client** (hook `OWPEEK`, docs/re/hook.md): at time 0.5255567 the client held
travel = (−0.549869, −0.549869, −0.557630); the formula gives the same to 6 decimals
(`tests/lighting_test.cpp`). The terrain vertex shader gets it, rotated to view space, as `c24`; `c25` is
ambient, `c26` diffuse, `c27` specular (rgb, exponent 20.0 in w), from `Terrain_SetLightConstants`
(`0x007CFBE0`) into the constant block at `0x00D250A0`. At 12:30 in Northshire the client's ambient
(0.408, 0.502, 0.596) and diffuse (1.0, 0.525, 0.0) equal openwow's, so after this fix the remaining
difference on the ground is post-processing (below).

**Full-screen glow.** The original's frame is brightened by its `ffxGlow` post-process (CVar default `1`).
With `SetCVar("ffxGlow", "0")` a sunlit Elwynn grass patch reads (96.6, 86.3, 7.6) in the original and
(96.6, 86.2, 6.7) in openwow; with glow on the original reads (120.7, 105.3, 7.7). Compare with glow off
until openwow has the effect. **Done in T-0104**: docs/re/glow.md.

## Sun and moon direction

The per-frame sun/moon update is **`Sky_UpdateSunMoonPosition` (`FUN_007EECC0`)**. It runs every frame
(it is the reader of the `sunCenter.blp` / `moon.blp` globals) and does this:

```
angle = 0.32f * LightBand_Interpolate()          // 0x00A1E8D4 = 0.32
shape(s) = 1 - (6.0f - 4.0f*s) * s * s           // 0x009E8CF8 = 6.0, 0x009E8D2C = 4.0
h(t) = shape(sin(t)), negated when cos(t) < 0    // the sign test is TEST byte [cos],BL / JZ / FCHS

dir = (h1, h2*T, h3)                             // component order not yet settled
g_sunPosition = g_sunAnchor + dir * (12.0f / |dir|)   // 0x00A1047C = 12.0
```

**The angle is not read from the clock.** `LightBand_Interpolate` (`FUN_007ED3B0`) is the
LightIntBand/LightFloatBand keyframe evaluator: it clamps its input to [0,1] and binary-searches a
sorted key table (16 keys, 16 values per band — exactly the LightIntBand record shape). So the sun's
position is driven by a **light-band component**, i.e. the client's sun direction is a function of the
very colours in LightIntBand. That is the single most useful thing learned here: any change to the
sun's apparent path has to be driven by band data, not by a clock, and openwow's
`approximateSunDirection(t)` — a pure function of time — is structurally the wrong shape.

Three angles are evaluated, at `a`, `a - 0.5` and a second `a'` (the moon's), each producing an `h`,
and the three are combined into one normalised vector.

**Left to do (one disassembly range):** read `0x007EF080`–`0x007EF170` and settle which `h` is which
component and what `T` (the value at `[EBP-0x4]`) is. The Ghidra decompilation of this region is
**wrong** — it reuses four stack slots (`[EBP-0x14]`, `[-0x10]`, `[-0xC]`, `[-0x8]`) across the sun and
moon halves, so the named locals in the decompilation do not correspond one-to-one with the real
values. The disassembly does, and shows `sincosf` writing sin to `[EBP-0x14]` and cos to `[EBP-0x10]`
for the first call and to `[EBP-0x14]`/`[EBP-0x8]` for the second. Do not trust the decompiler here.

## Not yet verified (T-0039)
- **Sun disc direction** (sky only): `approximateSunDirection()` is still a guess — see
  [Sun and moon direction](#sun-and-moon-direction) for the function, the constants and the one step that is
  left. The *lighting* direction is solved: [World light direction](#world-light-direction-verified-t-0103).
- How the original combines overlapping lights (ordering, caps).
- The sky dome's band elevations (`sky.frag` stops), clouds, the LightSkybox M2 skyboxes, stars, and the moon.
- Exact first-person camera matching (the original's first-person camera looked straight down; `MoveViewUpStart`
  had no effect; the third-person default was used instead).
