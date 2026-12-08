# M2 texture combiners (how the 12340 client chooses and blends two layers)

Found for T-0299 (2026-11-26) from `Wow.exe` with `tools/ghidra.sh`, from the model data with our `owtool`,
and from the client's own BLS shaders in the 3.3.5a MPQs. Implementation: `ow::world::detail::selectTwoTexture`
and `src/world/shaders/m2.{vert,frag}`.

## Where the shader id comes from

`CM2Shared` does **not** pass `M2Batch.shaderId` (+0x2) through unchanged. `FUN_00836980 @ 0x00836980`
(called by `FUN_00837A40`, the shared-data setup after load) rewrites every batch's id before selection:

- Without M2 global flag `0x8`: the first layer's mode is `(material.blendMode != 0) << 4` (the material is
  `materials[batch.materialIndex]`, M2Batch +0xA). A tex-coord mapping `> 2` also sets bit `0x8` (env map);
  a mapping of `1` (uv1) sets `0x4000`. `textureCount` and the file's shader id are ignored here.
- With global flag `0x8` ("second texture material override"): both layer modes come from the M2 header's
  `textureCombinerCombos` array at **0x130** (a standard `M2Array<u16>`), indexed by the *raw* shader id plus
  the layer number. Layer 0 is forced to `0` (Opaque) when the first material's blend mode is `0`. For each
  layer, a tex-coord mapping `> 2` sets the env bit `0x8` before that layer's 4-bit field is shifted into
  place; a mapping of `1` on the last layer sets `0x4000`. The second layer's texture, tex-coord and texture
  animation are looked up at `textureComboIndex + 1`, `textureCoordComboIndex + 1` and
  `textureTransformComboIndex + 1`, exactly as wowdev's M2 page describes.

`FUN_00836C90 @ 0x00836C90` then selects: if bit `0x8000` is set, raw ids `1..3` map directly to
`Combiners_Opaque_Mod2xNA_Alpha`, `Combiners_Opaque_AddAlpha` and `Combiners_Opaque_AddAlpha_Alpha` with
`Diffuse_T1_Env` (id `0` returns no shader); otherwise it calls `FUN_00836600 @ 0x00836600`. If that returns
no shader, it retries with shader id `0x11`. `FUN_00836600` builds `<vertex shader>+<pixel shader>`, finds it
with `FUN_00876BE0`, registers the pair with `FUN_00872D30` and copies the texture-stage map with
`FUN_008728C0`.

`FUN_00836600`'s switch takes `first = (shaderId >> 4) & 7`, `second = shaderId & 7`. Its two-texture
mapping (note that second mode `2` has no case and falls through to Mod, unlike the one-texture path):

| first \ second | 0 | 1 (and 2, 5) | 3 | 4 | 6 | 7 |
|---|---|---|---|---|---|---|
| 0 | Opaque_Opaque | Opaque_Mod | Opaque_Add | Opaque_Mod2x | Opaque_Mod2xNA | Opaque_AddNA |
| 1 | Mod_Opaque | Mod_Mod | Mod_Add | Mod_Mod2x | Mod_Mod2xNA | Mod_AddNA |
| 3 | — | Add_Mod | — | — | — | — |
| 4 | — | Mod_Mod2x | — | Mod2x_Mod2x | — | — |

For one texture the modes are `0 Opaque`, `1 Mod`, `2 Decal`, `3 Add`, `4 Mod2x`, `5 Fade` and anything
else Mod; bits `0x8`/`0x80` select `Diffuse_Env` versus `Diffuse_T1`/`Diffuse_T2`.

## Pixel math, checked against the shipped BLS

`Shaders\Pixel\arbfp1\Combiners_Mod_Mod2x.bls` (extracted from the client MPQ) starts:

```
PARAM c[1] = { { 2 } };
TEX  R0, fragment.texcoord[0], texture[0], 2D;
TEX  R1, fragment.texcoord[1], texture[1], 2D;
MUL  R0.xyz, R0, R1;
MUL  R0.w,   R0, fragment.color.primary;
MUL  R0.xyz, R0, fragment.color.primary;
MUL  R0.w,   R1, R0;
MUL  result.color.xyz, R0, c[0].x;
MUL  result.color.w,   R0, c[0].x;
```

So, with the vertex shader's colour as `in`: `out.rgb = in.rgb * tex0.rgb * tex1.rgb * 2` and
`out.a = in.a * tex0.a * tex1.a * 2`. (`Combiners_Mod2x_Mod2x.bls` is the same program with `c[0].x = 4`;
`Combiners_Opaque_Mod2x.bls` ignores `tex0.a` for alpha.) Fog and lighting are applied around those shaders
by the surrounding programs; our approximation keeps the existing scene-light/fog path.

## Real batches that use it

`Interface\Glues\Models\UI_MainMenu_Northrend\UI_MainMenu_Northrend.m2` has global flags `0x18` and four
entries in its blend map. `owtool m2 batches <path>` prints the decoded fields:

```
batch  20: shader 0x0000 texCount 2 mat 27 layer 0 blend 4 flags 0x15 alpha[0]=0
      layer 0: tex[22]=ENVIRONMENTS\STARS\ICECROWN_LIGHTRAY_01.BLP     coord[2]=0 transform[6]=2 blendMap[0]=1
      layer 1: tex[23]=ENVIRONMENTS\STARS\ICECROWN_CLOUDSA02_MASK04.BLP coord[3]=1 transform[7]=- blendMap[1]=4
batch  33: shader 0x0000 texCount 2 mat 20 layer 0 blend 2 flags 0x13 alpha[0]=0
      layer 0: tex[15]=...\LOGIN_CLOUDS_UNHOLY01.BLP coord[2]=0 transform[2]=0 blendMap[0]=1
      layer 1: tex[16]=ENVIRONMENTS\STARS\ICECROWN_CLOUDSA02_MASK02.BLP coord[3]=1 transform[3]=- blendMap[1]=4
```

Both are `Combiners_Mod_Mod2x` (first mode 1 = Mod, second 4 = Mod2x). The second layer is a cloud mask in
uv1 with no texture animation. The old renderer drew only the first layer, so these glows and clouds were
unmasked; that is the two-texture part of the login background's excessive brightness seen in T-0242.

## Implemented scope (T-0299)

Only `Mod_Mod2x` with: global flag `0x8`, `textureCount == 2`, both texture types `0` (no per-instance
replacement), the first layer at uv0 and the second at uv1 exactly (no inverse mapping or env map) and no
second-layer texture transform. Everything else
keeps the one-texture path; the selection helper returns `nullopt` rather than guessing. The second UV is
carried from the M2's `uv1` vertex attribute to the fragment shader (no second transform), and the combiner
and second sampler slot are packed into the unused high 16 bits of the first two push-constant `ivec`s so
`PushConstants` stays at the 128-byte Vulkan minimum.

Focused tests: `ow_tests --test-case='*two-texture*,*Northrend login*'`.

## Additional evidenced pairs (T-0552)

`CM2Shared_SelectCombiner` has several more two-layer switch cases, but the client data shows that a useful common
subset can share the same uv0/uv1 inputs and texture setup. `owtool m2 combiner-scan` walks every client M2 with
global flag `0x8`; in the 3.3.5a client it found 7,797 two-texture batches. Among rows with uv mappings `(0,1)` and
no second-layer transform, the mode pairs `(1,1)`, `(1,0)`, `(0,4)` and `(4,4)` occur 524, 35, 9 and 3 times respectively
(the existing `(1,4)` occurs 1,323 times; these counts include model batches before filtering texture replacement
types). The implementation still requires both textures to be filename textures and the second layer to have no
transform.

The shipped BLS programs establish these exact channel formulas, with `primary` as the vertex colour:

| Pair | BLS pixel shader | RGB | Alpha |
|---|---|---|---|
| Mod, Mod | `Combiners_Mod_Mod.bls` | `tex0.rgb * tex1.rgb * primary.rgb` | `tex0.a * tex1.a * primary.a` |
| Mod, Opaque | `Combiners_Mod_Opaque.bls` | `tex0.rgb * tex1.rgb * primary.rgb` | `tex0.a * primary.a` |
| Opaque, Mod2x | `Combiners_Opaque_Mod2x.bls` | `tex0.rgb * tex1.rgb * primary.rgb * 2` | `tex1.a * primary.a * 2` |
| Mod2x, Mod2x | `Combiners_Mod2x_Mod2x.bls` | `tex0.rgb * tex1.rgb * primary.rgb * 4` | `tex0.a * tex1.a * primary.a * 4` |

`Combiners_Mod_Mod2x.bls` remains as above. All use uv0 for texture 0 and uv1 for texture 1. Representative real
rows, each exercised by `m2: common two-texture shader pairs from client models (T-0552)`:

- Northrend login model, batch 40: shader 2, blend map `(1,1)`, UV `(0,1)`, transforms `(-,-)`.
- `Environments\Stars\NexusRaid_RuneEffects_Starry.M2`, batch 16: shader 3, first material is opaque so the
  client forces mode 0, blend map second mode 4, UV `(0,1)`, transforms `(-,-)`.
- `World\Expansion01\Doodads\TheExodar\PassiveDoodads\Crystals\Exodar_Crystal_Chandelier.M2`, batch 6:
  shader 2, blend map `(4,4)`, UV `(0,1)`, transforms `(-,-)`.
- `World\Expansion02\Doodads\Nexus\nexus_octoroom04_conduit.M2`, batch 0: shader 0, blend map `(1,0)`,
  UV `(0,1)`, transforms `(-,-)`; `Combiners_Mod_Opaque.bls` samples texture 1's RGB but leaves its alpha unused.

Focused tests: `ow_tests --test-case='*two-texture*,*Northrend login*,*common two-texture shader pairs*'`.

## Cases left on the one-texture path

The client also selects `Combiners_Add_Mod` (first mode 3, second mode 1), but the batch recorded as
`World\Expansion01\Doodads\TempestKeep\PassiveDoodads\PrisonCellGlass\TK_Prison_Cell_Illuminated.m2` has a
non-uv0/uv1 mapping and an animated first-layer transform. The full model inventory found only two batches with
a lookup mapping above 2 (the client's environment-map test at 0x00836980); both are animated
`PowerCore_Coil_FX.m2` batches with lookup pairs `(2,3)`. These select an environment vertex path (`Diffuse_Env_*`)
and need generated environment coordinates, which `m2.vert` does not provide. We therefore leave env-mapped
batches on the existing single-texture path instead of sampling arbitrary UVs. `Combiners_Add_Mod.bls` computes
`tex1.rgb * (primary.rgb + tex0.rgb)` and `tex1.a * (primary.a + tex0.a)`. The real `Add_Mod` candidate also has
no second UV lookup entry, so it is not implemented. (Its first layer's lookup value 2 is not itself a problem:
see T-0629 below.)

## Tex-coord mappings 0..2 are all uv0/uv1 (T-0629, live comparison)

T-0552 required the mappings to be exactly `(0, 1)`. The client does not look at them beyond the env test:
`0x00836980` sets bit `0x8` only for a mapping **above 2** (so the int16 `-1` is env too), and for two textures
`0x00836600` then picks `Diffuse_T1_T2` unless a layer has that bit (`Diffuse_T1_Env`, `Diffuse_Env_T2`,
`Diffuse_Env_Env`). `Shaders\Vertex\arbvp1\Diffuse_T1_T2.bls` writes `texcoord[0]` from `vertex.attrib[6]` (uv0)
through `c[6]/c[7]` and `texcoord[1]` from `vertex.attrib[7]` (uv1) through `c[8]/c[9]`. So a mapping of `0`, `1` or
`2` on either layer still means layer 0 on uv0 and layer 1 on uv1; `selectTwoTexture` now accepts that. In the
`combiner-scan` inventory this adds 164 batches (implemented pairs, no second-layer transform) to the 1,935 with
`(0, 1)`: mappings `(0,0)`, `(0,2)`, `(1,1)`, `(1,2)`, e.g. `Exodar_Crystal_Chandelier.m2` batch 4 `(0, 2)`.

Live check (original under Wine, hook capture, against `openwow --map Expansion01 --pos -4037.9 -11486.1 -139.6
--yaw 270 --pitch 86`; Owbot at `.go xyz -4037.9 -11486.1 -141.2 530 4.712` in the Vault of Lights, first person,
looking up at the chandelier): the original draws the framed crystal cluster **saturated white**. With T-0552 alone
ours drew it pink-white (batch 6 at ×4, batch 4 still on the one-texture path); with batch 4 as `Mod2x_Mod2x` it is
white as in the original. The Northrend login screen (batches 16..19 and 40, `Mod_Mod`) matches the original within
the glow's animation: the spire's mean grey over six captures 24 s apart is 206..218 (original) and 205..217 (ours);
masked and unmasked differ by only ~3 there, so that screen does not discriminate.
