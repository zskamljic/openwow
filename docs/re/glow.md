# Full-screen glow (`ffxGlow`)

Status: **reimplemented and verified (T-0104, 2026-10-14)** in `ow::gx::Glow` (`src/gx/src/glow.cpp`,
shaders `src/gx/shaders/glow*.frag`), driven by `LightState::glow`.

The original brightens every world frame with a post-process controlled by the CVar `ffxGlow` (default `1`,
"full screen glow effect"). It is not cosmetic: in Elwynn it lifts sunlit grass from (96.6, 86.3) to
(120.7, 105.3) — most of what looked like "the original is warmer" after T-0103.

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
