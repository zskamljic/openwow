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

## Dynamic shadow-map depth bias (T-0108)

`extShadowQuality` is registered with `ConsoleVar_Register` in `FUN_0078E400` (`0x0078E400`); its callback
`FUN_0078DCB0` (`0x0078DCB0`) validates the level in `FUN_008740D0` (`0x008740D0`) and stores it at
`0x00D43154` through `FUN_00874210` (`0x00874210`). Levels 0..5 are described by the strings at
`0x00A4D47A`..`0x00A4D5BC`: 0 precomputed terrain with no dynamic shadows, 1/2 dynamic PC/NPC shadows at
low/high resolution, 3/4 full environmental shadows at low/high resolution with a long distance, 5 cascaded
shadow maps. openwow has no shadow pass yet; this section records only the **depth bias**, one narrow part of
that pass. The map size and projection, caster selection and the terrain/MCSH shader combine are not implemented
here.

The shadow texture matrix is built in `FUN_007BAC10` (`0x007BAC10`, 958 bytes): it starts from an orthographic
projection `FUN_006BF4C0(left, right, bottom, top, 1.0, 100.0, out)` (near 1, far 100, the float 100.0 at
`0x00A3FA3C`), then overwrites the matrix's depth term at `+0x38` (row 3, column 2) with `base - bias`.
The bias is selected by the cascade index at the function's fifth argument (disassembly
`0x007BAF4E..0x007BAFC0`):

| Cascade | Distance float | Bias, PCF off | Bias, PCF on |
|---|---|---|---|
| 0 (and any other index) | 2.0 at `0x00A4040C` | 0.4 | 0.9 |
| 1 | 4.0 at `0x009E8D2C` | 0.8 | 1.3 |
| 2 | 8.0 at `0x009E2EC8` | 1.6 | 2.1 |

The common factor 0.2 is the float at `0x009E8D84`; the extra 0.5 when hardware PCF is active is the half-texel
at `0x009E2EC4`. The PCF flag is `*0x00D43014`, set by `FUN_00872AD0` (`0x00872AD0`) from the `hwPCF` CVar
callback `FUN_0078E070` (`0x0078E070`); the same flag selects the `Terrain2_pcf`/`Terrain3_pcf` pixel programs
in `FUN_0079E4F0` (`0x0079E4F0`). `FUN_007BAFD0` (`0x007BAFD0`) is the sibling that builds the cascade's shadow
frustum with the same orthographic near/far bounds. Three cascades are allocated only for quality 3 and above
(`FUN_00875D30` `0x00875D30`), which is where indices 1 and 2 occur.

openwow: `ow::world::shadowDepthBias` (`src/world/include/ow/world/shadow_bias.hpp`), with a doctest for all
six values. This is static RE plus a focused test: no shadow map is drawn by openwow and no original/native
visual comparison was made.

## Terrain specular and MCCV vertex colours (T-0106)

Both are decided by which *variant* of the terrain shader programs the client picks from the MPQs
(`Shaders\Vertex\arbvp1\Terrain.bls`, `Shaders\Pixel\arbfp1\Terrain2.bls`/`Terrain3.bls`; 128 vertex and
96 pixel programs, all plain text). openwow: `terrain.vert`/`terrain.frag` and `--no-specular`
(the CVar `specular 0`).

**Specular (Blinn-Phong, per vertex).** The specular variants write:
`secondary.xyz = pow(max(N·H, 0), c27.w) × c27.rgb` with `H = normalize(light direction + direction to the
eye)`; the pixel program then adds `shadowMask × blendedTexAlpha × secondary` to
`primary × blendedRGB × shadow × 2`. So:
- `c27.rgb` is the **Sun band (LightIntBand 9)** — a day/night colour, `sunColor` in
  `SceneUniformData`; `c27.w` is the hardcoded exponent **20.0** (float at `0x00A3FFF0` = `0x41A00000`,
  `Terrain_SetLightConstants` `0x007CFBE0`).
- The **specular mask is the alpha channel of the layer textures**, blended with the same in-order lerp
  chain as their RGB. It is *not* MCSH and not a separate texture.
- The term is multiplied by the **raw 0/1 MCSH shadow mask**, not by the softened `0.7 + 0.3w` light the
  diffuse term uses, so a shadowed texel loses its highlight completely.
- **`_s.blp`**: with the CVar on, MTEX entry *i* is loaded as its `<name>_s.blp` sibling
  (`CMapArea_LoadTileTexture` `0x007D6980`), same RGB with the specular mask in the alpha channel. The
  plain texture is DXT1 (alpha reads 1.0), the `_s` sibling DXT3 (8-bit mask) — that is why the mask has
  to come from the substituted texture. `MTXF[i] & 1` skips the substitution (the plain texture, or a
  solid `0xFF000000` one when three device capability flags are off). **MTXF is not absent**, as this note
  used to say: `owtool adt textures 'World\Maps\*.adt'` (T-0116, all 5774 tiles) finds it in 55 tiles with
  56 flag-1 entries, but every one is on a texture that has no `_s` sibling (e.g. `Generic\tgatest.blp`), so
  it never changes which file is loaded. The same scan finds 10 MTEX textures with no `_s` sibling: nine
  on EmeraldDream / development_nonweighted, and `Generic\WaterBlue.blp` on `Northrend_30_18` chunk (3,10)
  layer 1, whose alpha map is all zero. The client's failed `_s` load (it has no fallback) is therefore
  invisible on every playable map; what it looks like is unmeasured. Substitution is gated twice: the `specular` CVar and
  capability bits written to `g_terrainSpecular` (`0x00CE049D`) by `FUN_007bd8a0`.
- Measured mask values (T-0103): dirt 13.3/255, cobble 48.3/255 — the road highlights, grass barely does.
- openwow applies all of the above (`vSpecular` in `terrain.vert`, added as
  `a.a × specularMask × vSpecular` in `terrain.frag`). Note the CVar *default* is `"0"`; the user's own
  `WTF/Config.wtf` says `SET specular "1"`, and the T-0045 reference captures were taken with that config.
  **Not yet compared against the original**: the A/B renders in T-0106 isolate the term (a compact
  highlight of up to +46/255 on top of the lit colour, plus the DXT1→DXT3 texture swap), but no
  side-by-side at an equivalent camera has been done with specular on.

**MCCV vertex colour.** Half the vertex programs multiply the lit colour by `attrib[4]`, the others by the
constant `0.5`; the pixel programs double the result, so a chunk with MCCV is tinted (neutral `0x7F` ≈
0.996 after `×2`) and a chunk without stays exactly 1.0. The bytes are stored **B,G,R,A** — the memory
layout of a D3DCOLOR — which the client's own doodad-colour code confirms: in
`CMapChunk_CreateDetailDoodads` (`0x007D3390`) the per-vertex colour channel that ends up as **R**
(`CONCAT31(CONCAT21((short)R, (char)G), (char)B)` at +348) is loaded from **MCCV byte 2** (`+176`), with
byte 1 → G and byte 0 → B. openwow's ground-clutter tint already read it that way (`detail.cpp`).
openwow's terrain vertex build swaps the bytes into R,G,B,A for an `R8G8B8A8_UNORM` attribute and applies
`vColor.rgb × 2` in the pixel shader only for chunks that have MCCV (a per-chunk flag in push constants);
chunks without MCCV are left at exactly 1.0 on purpose, since interpolating a `0x7F` "neutral" would
darken every tile by 0.4%.

****MCCV is common in the 3.3.5a data.** T-0106 map sampling (31 of 65 maps) found MCCV in all WotLK-era maps (Northrend, Stormwind, every instance). Classic Kalimdor/Azeroth maps like `Azeroth_32_48` have none (T-0103). Most tiles are nearly neutral (RGB ~127, so the `×2` factor is ~0.996); some are strongly tinted (`Northrend_30_21` spans ×0.28..×1.10, `IcecrownCitadel5Man_28_21` reaches ×0.00). The client parses MCCV (`CMapChunk_ParseSubchunks` `0x007C3A10`, chunk+0x120) and supports it; openwow implements it faithfully with the byte order above, but **the tint has not been compared against the original at a tinted tile** — no Azeroth/Northshire tile has MCCV, so T-0045's side-by-side could not see it.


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

## Merged lights (T-0390)

A light set (CGxLightSet) folds every directional light it is given into one, which is what the M2 shading
reads (CGxLightSet_GetResult 0x008355D0). CGxLightSet_AddLight (0x00834F60) adds a light's ambient to the set's
and hands its diffuse and direction to 0x00834DC0, which accumulates, per colour channel, diffuse x direction
(three rows), the direction weighted by the diffuse's luminance (0.212671 r + 0.71516 g + 0.072169 b,
0x00A45634..), and the plain diffuse sum S. The finalise (0x00835280, once) normalises the weighted direction
(straight down, (0,0,-1), when its square is under 1e-5), projects the rows on it (f), and sets
diffuse = 1.25 f - 0.25 S and ambient += 0.25 (S - f). Point lights (type 1) go into a nearest-four list
instead. openwow: `world::mergeDirectionalLights` (tests/lighting_test.cpp checks RaceLights.HUMAN as the
original holds them). Used for the glue model scenes (docs/re/ui.md "The light sets").

### Glue model point lights (T-0470)

Point lights (M2 type 1) are **not** folded into the set's directional result: CGxLightSet_AddLight keeps the
nearest four in a separate list (`+0x84` pointers, `+0x90` distances, `+0xA4` count) and FUN_008353D0 installs
them as D3D point lights with zero ambient and specular. `CGxLight_SetPosition` (0x00835690) takes the
bone-attached model position computed in `CM2Model_AnimateBones` (0x0082F0F0, runtime stride 0xD4); FUN_008350A0
transforms it by the camera matrix. M2 diffuse colour (+0x38) times intensity (+0x4C) is sampled and scaled by
the model's +0x198; visibility comes from +0x88. For glue models the attenuation is hardcoded to
`(0, 0.7, 0.03)` (wowdev.wiki/M2 "Lights"; the constants 0x009E2EC0 = 0.7 and 0x009F23C8 = 0.03), so the
contribution is `diffuse * saturate(dot(n, lightPos - vertexPos)) / (0.7*d + 0.03*d*d)`.

Glue_ModelLightingCallback (0x004E3A20) only clears/adds the **frame's** light set; the model's own lights
remain. `UI_NightElf.m2` has three point lights (diffuse intensities 13.0, 2.5 and 0.7) and one ambient-only
directional light, so replacing all of them with the frame's weak RaceLights made that screen far too dark.
openwow: `world::GxPointLight`, `World::setScenePointLights`, the `pointLights()` term in `scene.glsl` (M2
fragments only), and `world::sampleM2PointLights` (used by `GlueModelScene`). `UI_Human.m2` has no point lights,
so its screen is unchanged.

### M2 scene lights (T-0485)

The model's lights are registered with the **scene's** light manager, not just blended into one model's own
shading. Each loaded `CM2Model` keeps one runtime `CGxLight` per M2Light record: records live in the shared model
at `+0x108` (0x9C stride, docs/formats/m2.md), runtime lights at the instance's `+0x1D0` (0xD4 stride).
`CM2Model_AnimateBones` (`0x0082F0F0`) samples the record's tracks into that light — static position `+0x04`,
ambient colour `+0x10`, ambient intensity `+0x24`, diffuse colour `+0x38`, diffuse intensity `+0x4C`, visibility
`+0x88` — and the visibility byte drives light `+0x60`. The attenuation tracks at `+0x60/+0x74` are **parsed but
not read** by this path, so the `CGxLight_Init` (`0x00834A40`) defaults 0.7/0.03 stay (same values T-0470 found
for glue models).

`FUN_00828A00` (`0x00828A00`, from `CM2Scene_Prepare`) builds each runtime light's owner, position and direction:
type 1 gets the record's local position transformed by bone `record+0x2` (bone stride 0x40) and the scene matrix,
then `CGxLight_SetPosition` (`0x00835690`) stores it at light `+0xC..+0x14`; type 0 gets `CGxLight_SetDirection`.
`FUN_008356F0` (`0x008356F0`) toggles light `+0x60` and links it through `+0x64/+0x68`. On enable,
`FUN_00834C70` (`0x00834C70`) puts point lights in a lazily allocated 0x4000-byte 64x64 pointer grid at manager
`+0x24`, cell `floor(y*0.05) & 63, floor(x*0.05) & 63` (`0x00AF59D4` = 0.05), and directionals in the list at
`+0x20`.

`FUN_00831AF0` (`0x00831AF0`, called by `CM2Scene_Prepare` `0x00821A20`) initialises a `CGxLightSet` at scene `+0`
with the **model instance's** transformed position and radius 0, then calls `FUN_0081E400` (`0x0081E400`). That
function walks the manager's linked list and the grid cells spanning the set position ± radius (cell size 0.05,
half-cell 0.5, indices masked to 64 and wrapping), calls `CGxLightSet_AddLight` (`0x00834F60`) for each usable
light, and unlinks lights owned by another manager. AddLight skips a light whose `+0x60` is clear; point lights
are kept by squared distance from the set position in `+0x84` pointers / `+0x94..+0xA0` distances / `+0xA4` count:
a full list replaces its farthest only on a strict `d2 < worst` (0x00834FBC `FCOM [ECX+0xA0]`), but insertion shifts
while the previous distance is `>= d2` (0x00834FE1 `FCOM [EDX+ECX+0x90]`, 0x00834FF0 `TEST AH,0x41`, 0x00834FF2
`JZ` breaks only on `d2 > prev`), so a later equally close light moves ahead of earlier ties.
`FUN_008353D0` (`0x008353D0`) installs that list as up to four D3D point lights with zero ambient/specular,
diffuse `+0x3C..+0x44` and the fixed attenuation constants.

openwow: `ow::world::sampleM2PointLights` and `ow::world::nearestPointLights` (`src/world/src/m2_lighting.cpp`)
now hold those rules and are used by `GlueModelScene` and `World::draw`. Extracting the latter exposed and fixed
a bug in the old world seam: when fewer than four lights were present, the insertion loop shifted but wrote the
new light to its original slot, so a nearer light could not displace a farther one. Still open: collecting lights
from *all* nearby scene models (only one model's records reach the helper today), grid/cell culling, and a live
side-by-side check of the Workshop Door and the Lion's Pride Inn chairs with T-0471 applied.

T-0471 wires up the in-world half. The client registers a loaded model's lights with the scene manager from
CM2Scene_Prepare (`0x00821A20` -> `FUN_00828A00` `0x00828A00`, then `FUN_00831AF0` `0x00831AF0`), so
`M2Renderer::prepare` captures each *visible* instance's current AnimTime and posed bones while they are fresh;
`M2Renderer::collectPointLights` runs in `World::draw` before the nearest-four selection, samples those records with
`sampleM2PointLights` (passing scale 1, since the instance's `rotationScale` already carries its scale) and places
them with `position + rotationScale * local`, the same transform a light gets from the scene matrix in
`FUN_00828A00`. A playing unit or billboard's pose is read from the scratch while fresh; a shared doodad pose is
kept in the model (as particles already do), since the scratch is overwritten by later models. The glue path's `World::setScenePointLights` stays as it was; its lights come first in the candidate
list. Only visible, loaded models with type-1 records contribute, and type/visibility/attenuation stay exactly with
T-0485's helper. Still open: the manager's 0.05 grid, owner filtering and per-model light set of `FUN_0081E400` (we
use one global nearest-four set for `scene.glsl` instead), per-instance sequence cross-fades for the light tracks,
and a live Workshop Door / Lion's Pride Inn chair comparison.

## Light params slots (T-0407)

Each Light row has 8 LightParams ids (slot 0 clear weather, 1 underwater, 2/3 storm above/under water, 4 death,
...). `DayNight_UpdateLight` (`0x007F3230`) evaluates (`LightParams_Evaluate` `0x007EBFF0`) the **map's default
light** (`*0x00D3900C[0]`) in slot 0 or 1, blends the storm slot by the weather intensity (`*0x00D38B88`) and then
the local lights (`0x007F1360`), and copies the result into the DayNight light at `0x00D38BD4` (0x9C bytes: 18
colours, fog end +0x48, fog scalar +0x4C, highlight sky +0x54, glow +0x58, float bands 2..5 +0x5C..+0x68, water
alphas +0x6C..+0x78, skybox +0x7C, cloud type +0x94).

A ScreenEffect row's slot (`DayNight_SetLightParamsSlot` `0x007ECEC0`, `*0x00D38B58`; the ghost's row 1 has 4)
changes that: when the default light has a LightParams row in that slot (`Light_GetParams` `0x007EB180`), it is
evaluated **straight into** `0x00D38BD4`, unblended, so local lights and weather no longer change the colours, fog,
highlight sky or cloud bands; only the glow, the water alphas, the skybox and the cloud type are copied back from
the blended result, and the slot row's own skybox (LightSkybox) replaces the sky's. Azeroth's light 1 lists params
12, 13, 10, 13, 4, 0, 0, 0; LightParams 4 is blue (direct #5e99c6, ambient #1a3855) with fog end 6500/36 yd and
start scalar 0.1, so a ghost's world is blue and foggy before the ffxDeath effect greys it (docs/re/glow.md).

openwow: `LightSystem::evaluate(map, position, time, slot, weatherIntensity)`, set by `World::setLightParamsSlot`
from the player's ScreenEffect row (`app::worldScreenEffect`) and `World::setWeatherIntensity` from `Session`'s
SMSG_WEATHER intensity (`publishPlayer`). Not modelled: underwater slot 3, highlight sky, float bands 3..5,
skyboxes apart from the one main instance described below. Fog start scalars are clamped to [0, 1] like
LightParams_Evaluate 0x007EBFF0.

### Weather fade (T-0491)

While `*0x00D38B88 > 0`, `DayNight_UpdateLight` re-evaluates the map's default light in slot 2 (storm above water;
3 underwater) and mixes it into the slot-0 result with `FUN_007EC220` 0x007EC220 **before** `FUN_007F1360` adds
the local lights. The global intensity is `*0x00D38B4C * _kSkyShapeB` clamped to 1 (0x007F3920); with rain
(`SMSG_WEATHER state 5`, intensity 0.9999) it is 1.0. The mix is `CImVector_Fade` 0x006ACC50's byte operation
(`dst += ((src - dst) * round(intensity * 255)) >> 8`), which also covers fog end/scalar, glow and water alpha;
cloud density (+0x5C) and highlight sky (+0x54) are not faded. Azeroth light 1's storm params 10 have direct
`#656565`, ambient `#4e4e5f`, fog 10000/36 yd (start scalar clamped from -0.5 to 0) and glow 0.5 — the colours read
live from the original's scene lights at 0x00D25220. T-0419's brightness gap was this missing fade, not a uniform
scale: the original's rain made its orange clear-slot direct light grey, while openwow kept the clear slot.

Checked (2026-11-13, Owshield a ghost at the Northshire graveyard, 13:41, original vs ours at nearly the same
camera): the hue now matches (walls r:g:b about 0.68 : 0.92 : 1 in both; before, ours were grey); dark ground
within 2-5 levels ((60,85,93) vs (58,82,90)); bright walls are about 1.5x brighter in the original, which was
raining (weather particles and haze, not drawn by openwow): recheck in clear weather (T-0410).

## Fog override (T-0410)

`DayNight_OverrideFog` (`0x007ED870`, args end scalar, end, ARGB colour, int) saves the outdoor fog fields and sets
`*0x00D38AD0`; `DayNight_RestoreFog` (`0x007ED820`) puts them back. While set, `DayNight_UpdateFog` (`0x007F16F0`)
takes the outdoor fog from the override: end = min(end, far clip `*0x00D38B40`), start = end · scalar, the colour, and
the fourth fog value `*0x00D38B98` = `0x007ECD00(scalar·end, end)` (`(1 − (end − start)/(min(700, far) − 200))·5.5 +
1.5`; no counterpart in openwow's fog). A WMO's fog still blends over it as usual. ScreenEffect type 2 calls it with
(0.7, 150, white when full-screen effects run (`*(*0x00D45774 + 0x30)`), else 0xFF4C4C63); every other row restores.
openwow: `world::FogOverride`, `World::setFogOverride`, from `app::worldScreenEffect`.

Ghost light recheck (T-0410), clear weather, Owshield at the Northshire graveyard 14:11: wall (82,116,126) original /
(79,111,121) openwow, grass (63,89,97) / (62,87,96). The 1.5× gap of T-0407 was the original's rain.
## Sun and moon (verified, T-0039)

`Sky_UpdateSunMoonPosition` (`0x007EECC0`) places three sky bodies each frame, 12 units from the camera
(`g_sunAnchor` is the camera position), with the same construction as the world light direction:
`dir = (cos θ·sin φ, sin θ·sin φ, cos φ)` from keyframed angles (`LightBand_Interpolate` `0x007ED3B0`, EDI =
table, ESI = key count; the decompiler hides these, read them from the raw disassembly) and the client's
cubic cosine. Angles are radians, times fractions of the day:

| Body | Polar φ from the zenith | Azimuth θ | Size × base |
|---|---|---|---|
| Sun (`0x00D38E28`) | 05:30 100°, 11:55–12:05 5°, 21:30 100° (`0x00D391E0`) | 45° (`0x00D391C8`) | 1 × `g_sunSize` 1.0 |
| Moon (`0x00D38E48`) | 23:55–00:05 35°, 04:00 100°, 22:00 100° (`0x00D391A0`) | 45° (`0x00D39188`) | 1 → 1.5 near the horizon × `g_moonSize` 1.75 |
| Second moon (`0x00D38E68`) | as the moon (`0x00D39160`) | 135°→150°→165° (`0x00D39148`) | moon's × 1.0 (`*0x00D38E80`); own clock from `*0x00D38B08`, period 1.7 days |

- The azimuth 45° is north-west (+x north, +y west), the same as the world light's; the sun moves in one
  vertical plane and nearly reaches the zenith at noon.
- The angle split helper `0x005FE800` is **floor-based** (`f = x − floor(x)`, the FPU runs in truncation mode);
  it was misnamed `Math_Sincosf`. With negative angles (the sun near the zenith) a truncating split is wrong.
- Sprites: `Textures\sunCenter.blp` (sun, with its glow) and `Textures\moon.blp`, `moon02.blp` (Sky_Init
  `0x007F2790`).
- **Second moon clock (T-0109):** at `0x007EF3A1..0x007EF44C` the counter `*0x00D38B08` and the time
  `*0x00D38B04` are each multiplied by `*0x009EBE2C` = 65536, shifted by −0.5 and stored as i32 by x87
  `FISTP` (16.16 day ticks). The phase is the ticks elapsed in the current period:
  `(dayTicks + timeTicks − floor((day + t)/period)·period·65536) / 65536 / period`, with the subtraction
  taking the smaller of the wrapped u32 values first. The period is `*0x00D38E84`, set by `Sky_Init` from
  the float 1.7 at `0x00A241A0`; `Sky_Init` also sets the moon2 size multiplier `*0x00D38E80` = 1.0. The
  phase feeds the moon's own phi table (the same values as `0x00D391A0`, loaded at `0x00D39160`) and the
  second moon's azimuth table `0x00D39148` `{0: 2.3561945, 1/6: 2.6179938, 11/12: 2.8797934}`; its size
  reuses `0x00D39108` but × 1.0 instead of the first moon's × 1.75. openwow mirrors the clock in
  `secondMoonPhase`/`skyBodies` and draws `moon02.blp`; this is static RE plus doctests, not a live match.
- **Verified live:** at time 0.6272525 the original's sun sat at camera + (4.7247, 4.7247, 9.9701);
  `ow::world::skyBodies` gives the same direction to 1e-3 (`tests/lighting_test.cpp`).
- openwow draws the sun (added, tinted by the Sun light colour), the moon (alpha) and, since T-0109, the second
  moon (`moon02.blp`, alpha) as camera-facing squares of side `size` at 12 units; the exact sprite size and
  blending are not yet compared (the capture had the character in front of the sun). The day counter has no
  server feed in openwow yet, so the second moon uses day 0.

## Not yet verified (T-0039)
- Sun, moon and second-moon directions are solved ([Sun and moon](#sun-and-moon-verified-t-0039)); the last one
  only from the decoded clock and tables (T-0109). Sprite sizes and blending have not been compared against the
  original at a like-for-like camera.
- **Terrain specular and MCCV (T-0106)**: both are implemented from the client's own programs and data, and
  the specular term's shape/mask were measured in A/B renders, but neither has been compared against the
  original at an equivalent camera — Northshire (where the side-by-sides were done) has neither MCCV nor an
  obvious specular highlight, so a WotLK map with MCCV (Northrend, `Northrend_30_21`) is the tile to use.
  Also unverified: whether the `_s.blp` fallback (a map without `_s` siblings) should leave the highlight at
  full strength as it does now.
- How the original combines overlapping lights (ordering, caps).
- The sky dome's band elevations (`sky.frag` stops), clouds, the LightSkybox M2 skyboxes (T-0110), stars.
  T-0109 covered only the second moon's clock and sprite.
- Exact first-person camera matching (the original's first-person camera looked straight down; `MoveViewUpStart`
  had no effect; the third-person default was used instead).

## Objects indoors (T-0471, in progress)

Every object's model is lit by its **map entity**, not the zone light directly. `CGObject_C_SetModel` (0x00717910)
hands the model to the object's entity (+0xB8) through 0x00782350, which installs 0x00780CD0 as the model's
lighting callback (CM2Model +0x2AC, the entity at +0x2B0). Without an entity the callback adds the DayNight
outdoor light (+0x1AC ambient, +0x1A8 diffuse, bytes, along +0x19C); with one it sets the DayNight fog and calls the
entity's lighting method. Object entities (vtables 0x00A3FD80/0x00A3FD90) light with 0x007C1730; transports' map
entities (0x00783500 -> 0x007BEB40, vtable 0x00A40318, from the MoTransport code at 0x00710BE0/0x007110B0) with
0x007C1150. Both: when the entity is linked to an interior WMO group, the light is the entity's own **ambient
(+0x84) and diffuse (+0x88)** from the fixed direction 0x00AEEDF0 (travel (-0.3082, -0.3082, -0.9)); outside,
the world light.

**The link.** An entity is linked whenever it is placed (CMapEntity_LinkDynamic 0x007C2E70 for +0x7C 0x2000,
CMapEntity_LinkStatic 0x007C2A70 otherwise): a ray from min(z + 4, box top + 0.1) down 1000 yards. The first WMO
triangle it meets (0x007C2700 -> 0x007C25D0 -> 0x007C1DC0; groups flagged 0x410080 skipped, face mask 0x82 so MOPY
0x02 faces skipped) wins unless the terrain is met first. 0x007C15F0: a group flagged 0x8 or 0x40 links the entity
"outside" (+0xC |= 4); otherwise "inside" (|= 2) and the entity's vtable +0xC computes its colour there:

- **The colour** (CMapObjGroup_ColorAt 0x007C7FE0): MOCV at the triangle's corners, mixed by fixed-point
  barycentrics (x 256, `ROUND(v - 0.5)`, negative weights shared out over the other two) in the plane across the
  face normal's largest axis (0x009829B0, z on a tie), rgb doubled (plus MOHD's ambient when MOHD flags 0x2), each at
  most 255; the alpha is the mixed alpha. A face index past the group's +0x150 gives the root's ambient.
- **The split** (0x007C1AD0, called with 168 and 96): m = the largest rgb channel (1 if 0). Diffuse = the colour
  with its HSV value raised until m reaches 168; ambient = the colour times round(96 x 255 / m - 0.5) / 256 when m
  exceeds 96. MOPY 0x01 on the triangle fades both towards the DayNight diffuse/ambient by the colour's alpha
  (0x006ACC50: `c += ((to - c) * alpha) >> 8`, all the way at 255).
- **WMO batches are different (T-0487).** `CMapObjGroup_RenderBatches` (0x007AC6A0) switches interior groups
  (`(g+0x30 & 0x48) == 0`) to lighting mode 1 (0x008745D0) and calls the material-lighting helper 0x007A8B10.
  Its loop, and the unified loop 0x007A9380 used when MOHD flags has 0x2, both hand a halved MOCV colour to
  0x007A8940 (wowdev's `FixColorVertexAlpha` subtracts MOHD's ambient and halves RGB before the shader scales it
  back). openwow uploads the file's MOCV unchanged, so interior batches use `texture × MOCV` with no extra ×2;
  the ×2 above is only the entity link colour. Matched Lion's Pride Inn walls/window: original/ours block-median
  brightness 2.08 with ×2, 1.056 with raw MOCV (luma correlation 0.601 → 0.647); `docs/formats/wmo.md`.
- Object entities (0x007A0D60) write the ambient to a target (+0xC0) that +0x84 moves towards over time; transport
  entities (0x007C1C40) write +0x84 directly.

**WMO doodads (T-0486).** The vtable at `0x00A402E4` is not lighting: its methods (`0x007C0CE0`/`0x007C0DD0`
destructors, `0x007C0D10`/`0x007C0E00` loads) use the `CMapDoodadDef`/`CMapObjDef` RTTI strings at `0x00AEED44`/
`0x00AEED60`, so it belongs to the definition objects. The entity placed for a MODD doodad comes from `0x007C01F0`
(pool `0x00D25420`) or `0x007C0D10` (the `CMapDoodadDef` load); both call `0x007C21E0`, which installs vtable
**`0x00A40318`**: `+4 = CMapEntity_Light 0x007C1150`, `+0xC = CMapEntity_LinkColor 0x007C1C40` (game objects instead
use `0x00A3FD90`: `0x007C1730`/`0x007A0D60`). With no face from MODR, `0x007C1C40` casts its own vertical ray from
`entity +0x6C/+0x70`, z `+0x00A41B18` (1.5) down `kCameraGroupRay` (`0x00A3E6E8` = 1760); object entities use
+1 / -12 (`0x009E1130`, `kSunDistance` 0x00A1047C). `0x007C15F0` still decides inside by MOGP flags 0x8/0x40, then
calls the vtable +0xC, which splits the colour with `0x007C1AD0` (168/96) and writes ambient to +0x84 **directly**
(no +0xC0 easing). `0x007C1150` lights the model from `0x00AEEDF0` with those bytes. openwow's `World::addTile`
therefore gives each WMO doodad the `wmoEntityLink` + `interiorEntityLight` result of that start; ADT doodads keep
the zone light.

**Observed** (hook group `lighting`, `OW_TRACE_ENTITY_LIGHT=1`, 2026-11-18, Gnomeregan's Train Depot, server time
13:44): the Workshop Door (game object 90566 at (-4861.05, 740.45, 249.39)) has +0xC 0x8002, ambient FF1C205E,
diffuse FF3239A8, scale 1; the Lever next to it, the Matrix Punchograph and the player (Owcastbar) the same kind of
blue light (ambient B 0x5A..0x60). openwow's `World::linkMapEntity` gives the door ambient (0.118, 0.129, 0.376),
diffuse (0.235, 0.259, 0.753) against the client's (0.110, 0.125, 0.369), (0.196, 0.224, 0.659).

**Not matched yet.** With that light alone our door draws dark blue-brown, while the original draws it gold; with
the zone light (before T-0471) ours is bright orange. The client's model gets more light than the entity's: the
M2 scene adds lights per model (0x0081E400: the scene's light list +0x20 and the lights of a 64 x 64 grid around
the model, +0x24), probably the depot lamps' M2 point lights, which openwow does not draw. Not yet confirmed.

**2026-11-23, same-camera comparison.** The two screenshots must use the camera the original reports through
`GetCVar("cameraSavedDistance")` / `cameraSavedPitch` (5.55 / +5 degrees here); ours takes
`--camera-distance 5.55 --camera-pitch -5`. With that alignment the earlier "gold door" was **our player and its
attached gear in the middle of the frame**, not the door: the original's `olight` trace shows the player at the
door lit with the same blue interior colour, but our local player (Scene's unit 1) and other server units were not
linked at all. `ObjectPresenter::placeModel` now links every unit, `Scene::placePlayerUnit` links the local player,
and `M2Renderer::setUnitMapLight` gives attached items the parent's light. The centre crop (600..680, 390..500)
went from RGB (157, 123, 74) gold to (45, 43, 91) blue against the original's (30, 30, 64); the whole scene is
still brighter than the original (walls ~34 vs ~9), which is separate from this ticket. The M2 scene-light slice
adds no lights at this spot in either client (both nearest-four lists were empty), so it does not explain the door.

## LightSkybox M2 skyboxes (T-0110)

`LightSkybox.dbc` is loaded by `FUN_007EB2F0` (`0x007EB2F0`, registered at `0x00A419C4`; 3 columns / 12-byte rows).
Row layout: `+0` id, `+4` M2 path string (still the 1.x `.mdx` suffix; the VFS opens `.m2` case-insensitively),
`+8` flags (bit 0: animate the Stand sequence, bit 1: secondary-slot selection). `LightParams.dbc`'s skybox id is
byte offset `8` (T-0407), copied to the evaluated DayNightLight at `+0x7C` with opacity `1.0f` at `+0x80` by
`LightParams_Evaluate` (`0x007EBFF0`); local lights add their skybox to the first matching or empty `+0x7C..+0x9C`
slot with their blend weight via `FUN_007ED4C0` (`0x007ED4C0`). The slot array is the global at `0x00D38C50`
(`g_dayNightLight 0x00D38BD4 + 0x7C`).

`DayNight_UpdateLight` (`0x007F3230`) resolves the slots after the weather/local-light blends:

- The params-slot override (`g_lightParamsSlot` set by `0x007ECEC0`) passes the override row's flags (`row +8`) and
  path (`row +4`, hidden in EDI) to `FUN_007F30C0` (`0x007F30C0`) at `0x007F3563`, storing the loaded model at
  `0x00D38B5C` and opacity `1.0f` at `0x00D38B60`. Raw `0x007F34FA..0x007F35C8` also copies the blended light's
  other slot fields into `0x00D38C50..0x00D38C6C`.
- The resolver loop at `0x007F3809..0x007F38B8` walks three evaluated slots at `0x00D38C50/58/60`: id must be
  nonzero, within `0x00AF49A8..0x00AF49A4`, with a nonnull pointer in the table at `0x00AF49B8`, and alpha > 0.
  It calls `FUN_007F30C0` (which hashes/loads the path and writes `flags` to model `+0x24`) and stores the first
  three models, alphas and flags at `0x00D38B64/70/7C`. An alpha > `0.99` (`0x009E2FF4`) makes a new id replace
  slot 0 unless its own flags contain bit 1.

`Sky_DrawSkyboxes` (`FUN_007F09B0` @ `0x007F09B0`) calls `FUN_007ECF20` (`0x007ECF20`) on every model, draws the
secondary slots when there is no main model or main alpha `< 0.99`, then the main when alpha `> 0`. `FUN_007F08C0`
(`0x007F08C0`) sets the model's render flags to `8|0x10000` (or `0x80|0x20000` when model `+0x48`), writes alpha
at model `+0x178`, calls `CM2Scene_Prepare` and `CM2Scene_Draw(0)/(1)`, then clears the flags. `FUN_007ECF20`
animates only with `flags & 1`, duration `model +0x1C > 0`, and `abs(timeMs - model +0x20) >= 2`; the frame is
`ROUND(timeMs * *0x009F9878 * duration)` with `*0x009F9878 = 1/1440`, the speed `*0x00A24884 * duration` with
`*0x00A24884 = 1/86400`, and it ends in `CM2Model_SetAnimation(0xffffffff, 0, 0xffffffff, frame, speed, 1, 1)`.
When duration is 0 it derives one from `FUN_008266B0(0xffffffff, ...)`. `Sky_Init` (`0x007F2790`) loads no M2;
`FUN_007F1D30` (`0x007F1D30`) clears the globals at shutdown.

**Implemented case (T-0110):** the main skybox from the params-slot override — Azeroth light 1's death slot
(LightParams 4) names `LightSkybox` row 90, `ENVIRONMENTS\Stars\DeathSkybox.mdx`, flags `0` (unanimated). openwow
parses the row (byte offsets 4/8), carries slot 0 through `LightState`, loads the M2 through `LightSystem::skybox`
and draws it centred on the camera after the gradient sky and before terrain (`M2Renderer::setSkybox`,
`setSkyboxFrame`, `drawSkybox`). Flags-bit-0 animation math (`skyboxAnimation`) is reproduced and unit-tested but
is not applied to an instance; the other three slots, the `0.99` threshold and the flags-1 secondary selection
are recorded but not rendered. Outland zones with a slot-0 skybox (e.g. LightParams 384 -> LightSkybox 7,
`HellfireSkyBox.mdx`, flags 0) flow through the same slot-0 path. No live parity comparison was made.
