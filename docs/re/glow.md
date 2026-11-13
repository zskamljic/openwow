# Full-screen glow (`ffxGlow`) and the ghost's effect (`ffxDeath`)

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
  applies type 1 and the light slot. Types 2 (fog override 0x007ED870 and `ffxNetherWorld`, 0x007EA470) and 3
  (`ffxSpecial`, 0x007EA5F0) keep the glow, and the ambience and music are not played: T-0410.

- **Off:** an effect is enabled (`0x008C1270`, its vtable +4) only when every pass is supported and its CVar's value
  is non-zero; `FFX_BeginScene`/`FFX_EndScene` apply nothing otherwise. So with `ffxDeath 0` a ghost's frame gets no
  effect at all, not the glow. openwow: `app::GlueModelScene::draw` reads `ffxDeath` (T-0408); the world does not yet.

Verified (T-0406): the original's glue screen with a ghost selected, captured with `SetCVar("ffxDeath", "0")` and
`"1"`; the formula above applied to the first predicts the second within 1–5 levels on still patches (wall
(28,51,68) → predicted (99,138,151), captured (100,139,152)).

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
