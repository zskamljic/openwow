# Full-screen glow (`ffxGlow`), the ghost's effect (`ffxDeath`) and the nether world (`ffxNetherWorld`)

Status: **reimplemented and verified (T-0104, 2026-10-14)** in `ow::gx::Glow` (`src/gx/src/glow.cpp`,
shaders `src/gx/shaders/glow*.frag`), driven by `LightState::glow`.

The original brightens every world frame with a post-process controlled by the CVar `ffxGlow` (default `1`,
"full screen glow effect"). It is not cosmetic: in Elwynn it lifts sunlit grass from (96.6, 86.3) to
(120.7, 105.3) — most of what looked like "the original is warmer" after T-0103.

## Objects and shared targets (T-0417)

`CGWorldFrame_Constructor` (`0x004FABD0`) builds four separate effect objects; `CGlueMgr_CreateEffects`
(`0x004D7D20`) builds the glue's own glow and death effects. `FFX_SetActiveEffect` (`0x008C02E0`) keeps one in
`*0x00D45780` and deactivates the outgoing one (vtable slot 3). Each object registers its own CVar and owns its own
pass list and per-effect state; they are not one object with four modes:

| Object | Constructor | Vtable | CVar | Pass constructors | openwow (T-0417) |
|---|---|---|---|---|---|
| `EffectGlow` | `0x008BFE80` (`.\EffectGlow.cpp`) | `0x00A941C8` | `ffxGlow` | Box4 `0x008C1F70` → Gauss4 `0x008C1B40` → Glow `0x008C21E0` | `gx::EffectGlow` |
| `EffectDeath` | `0x007EA260` (`.\FFXEffects.cpp`) | `0x00A418D8` | `ffxDeath` | Box4 → Gauss4 → PassDeath `0x007E86A0` (NVRC variant `0x007E8920` on some devices) | `gx::EffectDeath` |
| `EffectNetherWorld` | `0x007EA470` | `0x00A418EC` | `ffxNetherWorld` | NetherBlur `0x007E8990` (twice) → NetherCombine `0x007E8BD0` | `gx::EffectNetherWorld` |
| `EffectSpecial` | `0x007EA5F0` | `0x00A41968` | `ffxSpecial` | Inject `0x008C0300`/render `0x007E92A0`, PropagateFog `0x007E80B0`/`0x007E9080`, FogCombine `0x007E81B0`/`0x007E9670` | `gx::EffectSpecial` |

All four draw against the same render targets, built once by `FFX_CreateTargets` (`0x008C15F0`): the scene
`0x00D457A0` (full viewport), halves `0x00D457D8`/`0x00D457F4`, quarters `g_ffxQuarterA` `0x00D45810` and
`g_ffxQuarterB` `0x00D4582C`. `FFX_BeginScene` (`0x008C1770`) resizes the targets to the viewport; `FFX_EndScene`
(`0x008C1010`) copies the scene into `0x00D457A0` and runs the active effect's passes into the back buffer. Only the
glow, death and nether effects read the quarters; the special effect owns its noise (256×256, at `+0x38`) and fog
(256×128 ARGB8, at `+0x1C`) textures and only reads the scene. `EffectGlow_Create` also appends a
second Box4/Gauss4 pair and a final pass: `PassGlow_Create` when `DAT_00d45768` and the device's `+0x68` are set,
otherwise `FUN_008C2CE0` (the `FFXGlowWave` variant, sampling texture `0x00D45C70`). openwow implements only the
single normal box/gauss/glow list.

openwow mirrors the split with `gx::FfxTargets` (scene + two quarters) and one class per effect, while `gx::Glow`
stays the frame-facing adapter (`sceneImage()`, `record(cmd, target, FfxParams)`), so `FrameContext` and the scene's
record callback are unchanged. The parameters are per effect (`gx::GlowParams`, `NetherParams`, `SpecialParams` inside
`FfxParams`), and the pure pass-plan helpers used by `record()` are pinned by `tests/glow_split_test.cpp`, so a changed
push constant is caught as a behaviour change.

## Pipeline

`EffectGlow` (constructor `0x008BFE80`, `.\EffectGlow.cpp`; vtable `0x00A941C8`) owns a list of passes;
each is a full-screen quad with a pixel shader from `Shaders\Pixel\*\FFX*.bls`:

| Pass | Constructor / render | Shader | What it does |
|---|---|---|---|
| Box | `0x008C1F70` / `0x008C2040` | `FFXBox4` | scene → **quarter-size** target: 4 bilinear taps at (−1.5,−1.5), (0.5,−1.5), (−1.5,0.5), (0.5,0.5) texels = a 4×4 average |
| Gauss | `0x008C1B40` / `0x008C1C20` | `FFXGauss4` | drawn twice (horizontal, vertical): taps at −2.5, −0.5, +0.5, +2.5 texels (`0x00A94268`, `0x009E8D30`, ½, `0x009EDCE8`), weights 1/8, 3/8, 3/8, 1/8 → kernel (1,1,3,6,3,1,1)/16 |
| Glow | `0x008C21E0` / `0x008C27B0` | `FFXGlow` | `out = mix(scene, blur, k_z) + blur² · k_w`, with k = the quad's vertex colour |

`FFXGlowWave` (`PassGlowWave`, texture generator `0x008C2920`) is an alternative pass list selected by the
effect's mode; it is not used in normal play.

## Parameters

`World` per frame (`0x004F8770`): `(*0x00B74364)->SetParams(3, {mode, p1, p2})` (vtable slot 4,
`0x008BFDE0`), which writes the glow quad's colour as `a = p1`, `r = g = b = p2`:

- **p1 → k_w** = ⌊`DayNight+0x12C` · 255⌋ (the float-to-byte is the `+512.0` trick, `0x009F27C0`).
  `DayNight+0x12C` is **LightParams' glow** (field 4) blended like the other light values — Azeroth's
  default params 12: 0.65.
- **p2 → k_z** = the drunk blur: `max(drunkenness · scale, 84 when FUN_00780620(0))` from the player
  (`FUN_004F7290` reads two player fields, clamped to 100). 0 when sober.
- **mode** = `FUN_00780620(0) != 0`.

Glue screens have their own `EffectGlow` (`*0x00B6A188`, `CGlueMgr.cpp`).

## Where it applies

The effect covers the 3D scene only: `CGWorldFrame_RenderWorld` (`0x004F8EA0`) brackets the world render with
`FFX_BeginScene` (`0x008C1770`) and `FFX_EndScene` (`0x008C1010`, which runs the active effect's passes), and the
UI is drawn afterwards; the glue model frame does the same around its model (`0x004E6190`). openwow:
`gx::FrameContext::endScene`, called after the world and after the glue model (T-0406; before that the effect was
applied over the UI too).

## The ghost's effect (`ffxDeath`)

Only one full-screen effect is active (`FFX_SetActiveEffect` `0x008C02E0`, `*0x00D45780`). Besides the glow there
is `EffectDeath` (`0x007EA260`, `FFXEffects.cpp`, CVar `ffxDeath` "full screen death effect", default 1): the same
Box4 and Gauss4 passes, then `PassDeath` (`0x007E86A0`, render `0x007E87B0`, shader `FFXDeath`; the arbfp1 and
ps_2_0 programs do the same math). Its quad colour is the bytes (b, g, r, a) = (0xA8, 0x93, 0x53,
⌊`DayNight+0x12C` · 255⌋):

```
s = scene + blur² · a
L = saturate(dot(s, (0.299, 0.587, 0.144)))
out = L + (0x53, 0x93, 0xA8)/255 · saturate(4 L (1 − L))
```

a grey picture, tinted pale blue in the mid-tones. openwow: `gx::ScreenEffect::Death`, `glowDeath.frag`.

- **Glue character screen:** `0x004E3CD0` makes the glue's death effect (`*0x00B6A184`, built with the glow in
  `0x004D7D20`) active while the selected character is a ghost (flags 0x2000), else the glow (`*0x00B6A188`), and
  writes 0.15 (`0x00AC4420`; 0.4, `0x00AC441C`, otherwise) into `DayNight+0x12C`, which `PassDeath` reads.
- **World:** `0x004F88B0` picks the player's ScreenEffect row: an aura 260 (its misc value) first, else 1 ("Ghost
  Screen Effect") for `PLAYER_FLAGS_GHOST` unless `*0x00BEA570 == 4`, else 81 ("Invis Screen Effect") for a player
  byte flag, else none. `0x004F7020` applies the row: type 1 activates the world's death effect (`*0x00B74368`);
  the row also sets the light's LightParams slot (`0x007ECEC0`; the ghost's 4, docs/re/lighting.md "Light params
  slots") and ambience 462 / music 36. openwow (T-0407): `app::playerScreenEffect` picks the row as 0x004F88B0 does
  (auras first, walked from the last; no arena test, as no battlefield status is kept), `app::worldScreenEffect`
  applies type 1 and the light slot; type 2 since T-0410 ("The nether world"), type 3 since T-0411 ("The special
  effect"). The ambience and music are not played (T-0127).

- **Off:** an effect is enabled (`0x008C1270`, its vtable +4) only when every pass is supported and its CVar's value
  is non-zero; `FFX_BeginScene`/`FFX_EndScene` apply nothing otherwise. So with `ffxDeath 0` a ghost's frame gets no
  effect at all, not the glow. openwow: `app::GlueModelScene::draw` reads `ffxDeath` (T-0408); the world reads
  `ffxDeath` and `ffxNetherWorld` (`app::Scene::updateScreenEffect`, T-0410). `ffxGlow` is not read yet.

Verified (T-0406): the original's glue screen with a ghost selected, captured with `SetCVar("ffxDeath", "0")` and
`"1"`; the formula above applied to the first predicts the second within 1–5 levels on still patches (wall
(28,51,68) → predicted (99,138,151), captured (100,139,152)).

## The nether world (`ffxNetherWorld`, T-0410)

ScreenEffect.dbc type 2 (81 "Invis Screen Effect", 121, 221, 342; spells with aura 260 and those misc values, e.g.
44856, or the invisibility glow flag): `0x004F7020` overrides the fog (docs/re/lighting.md "Fog override") and
activates `EffectNetherWorld` (`0x007EA470`, `*0x00B74360`, vtable `0x00A418EC`; CVar `ffxNetherWorld` "full screen
nether world effect (for invisibility)", default 1). Two passes; shaders `FFXNetherBlur` (vertex and pixel) and
`FFXNetherCombine` (arbfp1/arbvp1 text in the MPQs):

| Pass | Constructor / render | What it does |
|---|---|---|
| NetherBlur | `0x007E8990` / `0x007E9B10` | drawn twice: scene → quarter B (`0x00D4582C`), B → quarter A (`0x00D45810`): the mean of 4 taps at `uv + k·step·(cos a, sin a)`, k = 0..3 |
| NetherCombine | `0x007E8BD0` / `0x007E8C80` | `r = 0.5 s + b`, `w = (r.r + r.g + r.b)/6`, `out = mix(s, (0.5 r + w)·(0.6, 0.6, 0.78), alpha)` |

- **The blur's direction field.** The blur quad is a 6×6 grid (`0x008C0740`; indices `0x008C0F00`: (i, i+7, i+6),
  (i, i+1, i+7)). Each vertex's colour byte is `round((v + 1)·127.5)` (`0x008C0DE0`) of a value `v` in [-1, 1]; the
  vertex shader turns it into `a = 3(2c − 1) + c0.x` and spreads the taps along `(cos a, sin a)`, so the direction is
  interpolated across the triangles. `v = lerp(key A, key B, t)` over three key frames of 36 random values (uniform
  in (-1, 1), `CRandom` seeded 0xABCDEF01 in the constructor); `t += 1.5 dt` (`0x00A41B18`), and past 1 the keys
  rotate (A ← B ← C ← old A, C refilled) and `t = fmod(t, 1)`.
- **c0.x** = `angle + 0.5 cos T`, `T = fmod(T + 2 dt, 2π)` (`*0x00D38150`); `angle` is the world's +x axis in view
  space, row 0 of the view matrix (`*0x00B24AE0`, saved by `0x008C1890`): `(x, y)/z` (when |z| > 1e-4), normalised,
  `acos(x)`, wrapped to `2π − acos(x)` for y < 0. The field turns with the camera.
- **The step** (c1.x) is 8 texels of the scene texture (`8 · 1/width`, both axes in uv in the pow2 2D path; 8 scene
  pixels per axis in the RECT path); the same uv step for the second draw. The vertex shader's `uv − (1/512, 1/384)`
  is negligible in the RECT path (texel coordinates).
- **The fade:** alpha (`+0x3C` of the combine pass) grows by dt a frame up to 0.75 (`0x00A4179C`); the effect's
  deactivate (vtable 3, `0x007E8E20`, called by `FFX_SetActiveEffect` on the outgoing effect) zeroes it. The client
  re-runs `0x004F88B0` → `0x004F7020` on aura and field updates, each time deactivating and reactivating the effect,
  so an aura update restarts the fade.
- **Render targets** (`0x008C15F0`): scene full size, two halves, two quarters; `0x008C1100` rounds to powers of two
  unless the device uses RECT textures (`*0x00D45768`).

openwow: `gx::ScreenEffect::NetherWorld` (`EffectNetherWorld::record`, `netherBlur.vert/.frag`, `netherCombine.frag`), the
state between frames in `app::NetherWorldMotion` (its own random sequence, not CRandom's; the fade restarts only
when the row changes). Verified (T-0410, Owshield with aura 44856 at the Northshire graveyard): the combine formula
applied to the original's `ffxNetherWorld 0` capture predicts its `1` capture within 0–2 levels on flat patches
(wall (21,42,55) → predicted (25,38,55), captured (25,38,55)); openwow's off/on grass (21,33,8)/(19,26,14) against
the original's (22,35,8)/(20,28,15).

## Verification

From the original's exact camera (T-0103 view, Northshire 12:39, `OWPEEK` camera recipe in
docs/re/hook.md), with `SetCVar("ffxGlow", "0")` and `"1"`:

- Fitting `glow-off + 0.647 · blur²` to the glow-on capture: quarter-size box + one Gauss → RMSE **1.19**
  levels (no glow: 12.50; other buffer sizes/pass counts 1.31–3.10). This picked the pipeline above
  independently of the static reading.
- openwow with the effect: sunlit grass (120.3, 105.1) vs the original's (120.7, 105.3).
- `openwow --no-glow` is pixel-identical to the renderer before the effect existed.

Not done: the drunk blur (k_z) has no source in openwow yet (no player drunkenness), and whether interior
WMOs change the glow has not been checked.

## The special effect (`ffxSpecial`, T-0411)

ScreenEffect.dbc type 3 (mists, visions: 21 "Arthas Memory Events", 41 "Mist of the Kvaldir", 43 "ZP - Zombie-Vision",
201 "Ebon Hold - Transition", 747 "Ruby Sanctum - Twilight Shift", …; spells with aura 260 and those misc values, e.g.
50203 Kvaldir, 50224 Zombie-Vision). `0x004F7020` runs it only when the device's `+0x1B4` is non-zero
(`0x00682D20`; 1 on the D3D9 device the original uses under Wine, read live; `0x008C0590` compares the same field with
0 and 5, so it looks like an API enum with 0 for OpenGL), else the glow: it restores the fog, sets the clear flag
(`0x007E7FE0`), calls SetParams (`0x007E9010`) with the row's `+0xC` and activates `EffectSpecial` (`0x007EA5F0`,
`*0x00B7435C`, vtable `0x00A41968`; CVar `ffxSpecial` "full screen test effect", default 1).

The row's parameters: `+0xC` a colour (ARGB), `+0x10` int1, `+0x14` int2 (`+0x18` unused). SetParams: the colour
goes to the first pass, `int1 / 255` (`0x00A45564`) is the fog's alpha decay a frame, `int2 · 0.01` (`0x009F1968`)
the scene's desaturation, and a 3-second fade timer starts (`0x009EBBC4`).

Two textures (`FFX_CreateTexture`, linear, clamped): a 256×256 noise texture and a 256×128 fog render target, ARGB8.
Three passes:

| Pass | Render | What it does |
|---|---|---|
| Inject (vtable `0x00A417CC`) | `0x007E92A0` | on the clear flag clears the fog to 0; draws noise row `c` (`+0x30`, 0..256 then 0, one a frame) times the colour (GxRs MatDiffuse) into fog row 124, and the colour alone (untextured) into row 127 |
| PropagateFog (`0x00A417C0`) | `0x007E9080` | `FFXPropagateFog`: each texel = mean of `(x−1, y+1), (x, y+1), (x+1, y+1), (x, y+2)` (`0x00D38154`), alpha − decay: the fog moves a row towards row 0 a frame. It reads and writes the same texture |
| FogCombine (`0x00A417E8`) | `0x007E9670` | `FFXFogCombine` on a 33×33 grid (`0x007E8410`, `0x007E8600`): `g = (s.r+s.g+s.b)/3`, `a = s + sat(c0)(g − s)`, `b = a + sat(c1)(1 − a)`, `out = mix(b, fog.rgb, fog.a)` |

- **The fog's mapping:** each grid vertex at screen `(u, v)` (v down) reads the fog at `FFX_PolarCoords` (`0x007E8380`):
  `x = √2(u − ½)`, `y = √2(v − ½)`, `r = |(x, y)|` → fog v, `acos(y/r)/π` (`0x00A1E8D4` is 1/π) → fog u, plus half a
  fog texel. Row 124 (r ≈ 0.97) is near the corners; the fog creeps from the screen's edges towards its centre,
  mirrored left to right (u is 1 at the top, 0 at the bottom).
- **The fade:** `c0 = desaturation · k`, `c1 = 0.1 · k` (`0x009E3004`), `k = 1 − t/3` (`0x00A12098`) while `t > 0`,
  then `t −= dt`.
- **The noise** (`0x007E8E40`): alpha `(n + 3)·0.25·255 + 0.5` rounded to a byte (white texels), `n` = five octaves
  (`0x00985580`) of a bilinearly interpolated (`0x009854D0`) smoothed integer-hash noise (`0x009852A0`: `n = y·57 + x`,
  `m ^= m << 13`, `1 − ((m²·15731 + 789221)·m + 0xD208DD03 & 0x7FFFFFFF)/2³⁰`, centre ¼, sides ⅛, corners 1/16) at
  `(x, y)·64/256`. The bytes run 136..244.
- **D3D pixel centres:** the passes put texel centres on D3D9's integer pixel centres, so the inject and propagate
  taps are texel exact.

openwow: `gx::ScreenEffect::Special` (`EffectSpecial::record`, `specialInject.frag`, `specialPropagate.frag`,
`specialCombine.vert/.frag`; the noise in `gx::specialNoise`), the state between frames in `app::SpecialMotion`.
The fog is ping-ponged between two images where the original reads and writes one. Verified (T-0411, Owshield at
the Northshire graveyard): with Kvaldir (50203: white, 6, 40) the combine formula applied to the original's
`ffxSpecial 0` capture predicts its `1` capture exactly at six fog-free patches; with Zombie-Vision (50224:
0xC7FF0000, 4, 0) the fog's alpha by radius (median of each 0.05 band, from on/off pairs, red and green agreeing)
is, for r = 0.60 … 0.95, original 0.06 0.15 0.22 0.31 0.41 0.49 0.57 0.71 and openwow 0.00 0.10 0.21 0.30 0.39 0.46
0.52 0.71: the colour's alpha does scale the fog, and the original's fog reaches a row or two further in (its
in-place read and write, probably). The UI is drawn after the effect in both.

