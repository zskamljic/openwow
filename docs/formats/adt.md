# WDT / ADT terrain (3.3.5a)

Implementation: `src/formats/src/adt.cpp` (parsing), `src/world/src/terrain.cpp` (rendering).
Reference: wowdev.wiki (ADT/v18, WDT). Deviations found in the 12340 data are marked **(verified)**.

## Coordinates
WoW world coordinates: x = north, y = west, z = up. A map is 64×64 tiles of 533.33 yards. File
`Map_<tx>_<ty>.adt` covers x ∈ [(32−ty−1)·T, (32−ty)·T] and y ∈ [(32−tx−1)·T, (32−tx)·T], so
`tileAt(x, y) = (floor(32 − y/T), floor(32 − x/T))`. Example: Northshire (−8950, −132.5) is in `Azeroth_32_48`.
WDT `MAIN` is indexed `[ty][tx]` (8 bytes per entry, bit 0 = tile exists). `MPHD` flag 0x4 = 8-bit ("big")
alpha maps. Azeroth uses 4-bit maps.

## MTEX / MTXF (verified, T-0116)
`owtool adt textures 'World\Maps\*.adt'` scans every tile (~2 min): 774 distinct MTEX textures. With the
`specular` CVar on, the client loads each as `<name>_s.blp` (docs/re/lighting.md). 10 of the 774 have no `_s`
sibling, and only one is on a playable map (`Generic\WaterBlue.blp`, `Northrend_30_18`, a layer whose alpha
is all zero). `MTXF` (one u32 per MTEX entry, bit 0 = keep the plain texture) is in 55 tiles, and every
flagged entry is a texture with no `_s` sibling. The scan covers 5744 tiles and all parse (T-0147): the 30 that once "had
no MCNK chunks" were MPQ delete markers read as empty files - patch-3.MPQ deletes the old Hyjal tiles
`Kalimdor_45..50_12..16`, which Kalimdor.wdt's `MAIN` does not list either (docs/re/vfs.md).

## MCNK (256 per tile, 16×16)
- 0x80-byte header. Sub-chunk offsets (`ofsHeight` 0x14, `ofsNormal` 0x18, `ofsLayer` 0x1C, `ofsAlpha` 0x24,
  `ofsShadow` 0x2C) are relative to the **MCNK chunk header** and point at the sub-chunk's own 8-byte header.
  Sub-chunks are *not* contiguous after the header. Follow the offsets.
- `position` (0x68) = the corner with the largest x and y. z is the base for the heights.
- `holes` (0x3C, u16) = 4×4 low-resolution mask; quad (r, c) of the 8×8 grid is a hole if bit `(r/2)*4 + c/2` is set.
- Vertices (MCVT, 145 floats): alternating rows of 9 outer and 8 inner vertices. Outer vertex (r, c) is at
  `(pos.x − r·u, pos.y − c·u)` with u = T/128. Inner vertices are offset by half a unit.
- **MCNR normals are stored (x, y, z) in world space (verified)**: correlating them with height-derived normals
  on 32_48 gives +0.14/+0.14/+0.71 on the diagonal. wowdev.wiki says (x, z, y). 145 × 3 int8 (127 = 1.0)
  plus 13 bytes of padding.
- MCLY: 16 bytes per layer (`textureId`, `flags`, `offsetInMCAL`, `effectId`). Flag 0x100 = uses alpha, 0x200 =
  compressed alpha.
- MCAL: 4-bit maps are 2048 bytes (low nibble first, ×17). Unless MCNK flag 0x8000 is set, the last row and column
  repeat the previous ones ("fix alpha"). 8-bit maps are 4096 bytes. Compressed maps use RLE (bit 7 = fill,
  low 7 bits = count).
- MCSH: 512 bytes, 64×64 bits, LSB first. Present when MCNK flag 0x1 is set.
- MCCV: 145 × 4 bytes, one per vertex, in **B,G,R,A** order (a D3DCOLOR in memory; byte 2 is R — the
  client's doodad colour code reads it that way, docs/re/lighting.md). `0x7F` is the neutral value. Only
  the terrain shader variant picked for a chunk that has MCCV uses it, and the pixel shader doubles it.
  Rare in the 12340 data: not in `Azeroth_32_48`, and not in the 200 ADTs T-0106 sampled (docs/re/lighting.md).

## Rendering (openwow)
One draw per chunk. Each layer is lerped over the ones below it by its alpha, `mix(mix(mix(t0, t1, a1), t2, a2), t3, a3)`,
as the original's terrain pixel shader does (docs/re/lighting.md, T-0045). Not a weighted sum.

### The 0x8000 "fix alpha" polarity — verified (T-0045)

`CMapChunk_BuildAlphaTexture` (0x007B8E20) receives the MCNK flags `& 0x8000` from
`CMapChunk_CreateLayerAlpha` (0x007B9890) as its last argument, and its **very first instruction**
branches on it:

```
007b8e23  CMP dword ptr [EBP + 0x1c], 0     ; doNotFixAlpha
007b8e27  JZ  0x007b8ecc                    ; 0x8000 clear -> take the FIX path
```

So the fix (replicating the last row/column) is applied when **0x8000 is clear** and skipped when it
is set — exactly what `const bool fixAlpha = (chunk.flags & 0x8000) == 0;` does. The polarity in
`src/formats/src/adt.cpp` is right.

In the Northshire road tile (`World\Maps\Azeroth\Azeroth_32_48.adt`) **every** MCNK has flag
`0x8001`, so `fixAlpha` is false for all 256 chunks and the path is inert there. It is not the cause
of the road seam.
Textures repeat 8 times per chunk, and MCSH-shadowed texels are scaled by 0xB2/256 (set bit = shadow, verified in
the client). Swapchain and
textures are UNORM, so the maths happens in gamma space like D3D9. TODO: lighting from Light.dbc and LightParams,
WDL far terrain, chunk frustum culling, back-face culling, streaming.

## MH2O (liquids)
Top-level chunk: 256 headers `{u32 ofsInstances, u32 layerCount, u32 ofsAttributes}` (MCNK order), then
24-byte instances `{u16 type, u16 vertexFormat, f32 min, f32 max, u8 x, y, w, h, u32 ofsMask, u32 ofsVertices}`.
All offsets are relative to the MH2O data. Vertex formats, the exists mask and the quirks: docs/re/liquids.md.

