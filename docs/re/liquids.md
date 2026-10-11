# Liquids (rivers, lakes, ocean, magma, slime)

Reimplemented in `src/formats/src/adt.cpp` (MH2O parsing), `src/formats/src/wmo.cpp` (MLIQ parsing and
type resolution) and `src/world/src/liquid.cpp` (`LiquidRenderer`, with the shaders `liquid.vert` and
`liquid.frag`).

## Loading (`CMapChunk` liquid setup, 0x7C5690)

There are two sources, both handled per map chunk:
- **MCLQ**, the pre-WotLK format. MCNK flags 0x4/0x8/0x10/0x20 mark river, ocean, magma and
  slime layers. Each layer takes 0x324 bytes: min and max height, then 9×9 vertices of 8 bytes
  and 8×8 tile flags. The client still reads it. No Azeroth tile we checked (30..33 × 48..50)
  uses it, so we skip it for now.
- **MH2O**, a top-level ADT chunk (also pointed to by MHDR +0x28).
  - It starts with 256 headers of `{u32 ofsInstances, u32 layerCount, u32 ofsAttributes}`, in
    the same order as the MCNKs. All offsets are relative to the chunk's data.
  - Each instance is 24 bytes: `u16 liquidType, u16 vertexFormat, f32 minHeight,
    f32 maxHeight, u8 x, y, width, height, u32 ofsExistsMask, u32 ofsVertexData`.
  - The client copies x, y, x + width and y + height into the CChunkLiquid at +0x34..+0x40.
  - The exists mask has `width × height` bits, LSB first. Offset 0 means every cell has liquid.

Vertex data has `(width + 1) × (height + 1)` entries. The format comes from the accessor vtable
at 0xA594B8: height 0x8A3130, depth 0x8A3160, uv 0x8A31B0.

| format | layout | notes |
|---|---|---|
| 0 | f32 height[n], u8 depth[n] | rivers and lakes (all Elwynn water) |
| 1 | f32 height[n], u16 uv[n][2] | depth reads as 0 (magma, slime) |
| 2 | u8 depth[n] only | no height data (flat at minHeight); with no data at all, depth = 255 |

3.3.5a has no format 3. Vertices that only touch cells without liquid hold height 0, and
`maxHeight` can sit a few hundredths below the true maximum.

## LiquidType.dbc / LiquidMaterial.dbc

- **LiquidType fields:**
  - 3: kind (0 water, 1 ocean, 2 magma, 3 slime)
  - 14: LiquidMaterial
  - 15..20: textures. `"%d"` is the 1-based animation frame. Most have 30 frames; `fast_a` has 16.
  - 23..40: floats. 0 = texture scale, 1 = texture rotation.
  - 41..44: ints. 1 = animation period in ms (1250 for water).
- **LiquidMaterial:** `{id, vertexFormat, flags}`. Material 1 → format 0 (water), 2 → format 1
  (magma and slime).
- **Unknown types:** the client falls back to water ("Liquid type [%d] not found, defaulting to water!").

## Rendering

- `Liquid::CMaterialWater` (vtable 0xA59544, render 0x8A5590) uses `vsLiquidWater` and
  `psLiquidWater`. They are ARB text in the MPQs:
  - **Vertex colour:** `(ambient + sat(n·l) * direct) * vertexColour`, with a specular term in
    the secondary colour.
  - **Pixel colour:** `tex0 * colour + tex1.rgb + (spec + 0.25) * tex1.a * tex1.rgb`.
  - **Pixel alpha:** `colour.a * tex0.a`.
  - `tex0` is the animated texture: RGB near black, with the ripple pattern in **alpha**.
    `tex1` is a procedural texture ("proceduralRiverDepthTex").
- **Animation frame** (0x8A1D60): `round(frames * (timeMs % period) / period - 0.5)`.
- **Zone light:** close and far colours come from LightIntBand 14/15 (ocean) and 16/17 (river).
  Shallow and deep alpha come from LightParams (river 0.5/1.0, ocean 0.75/1.0 for Azeroth's default).

**Our approximation, not yet reverse-engineered:**
- The colour is the close/far colour blended by `depth / 32`.
- Alpha is `mix(veil × waterAlpha, 1, ripple)`, where `ripple = sat(tex.a × 1.6)`.
- Ripples are tinted toward a pale sun colour, standing in for the reflection/specular term.
- One texture repeat per 4 cells.

Compared side by side with the original at Crystal Lake (-9400, -180) at 07:18
(`.re-cache/screenshots/compare-crystal-lake-water.png`), the ripple size, density and
see-through gaps match. Still to reverse-engineer:
- the depth → colour/alpha mapping and the procedural `tex1` (CChunkGeomFactory);
- the texture matrix base;
- magma's and slime's own materials (CMaterialMagma).

## WMO liquids (MLIQ)

Stormwind's canals, Ironforge's lava and most dungeon water are WMO group liquids. File layout:
docs/formats/wmo.md#mliq.

**Reading** (`CMapObjGroup`, called once a group file has loaded):
- 0x7D82E0 copies the MOGP header. The liquid type id goes to group +0x144: with MOHD flag 0x4 it is
  `groupLiquid` itself, otherwise `groupLiquid + 1` (15 → 0). Both paths go through 0x7D7310.
- 0x7D7310 maps the basic ids 1..20 by `(id - 1) & 3`: 0 → 13 WMO Water (14 WMO Ocean when group flag 0x80000
  is set), 1 → 14 WMO Ocean, 2 → 19 WMO Magma, 3 → 20 WMO Slime. Other ids are kept.
- 0x7D7C30 walks the optional chunks by group flag; MLIQ is flag 0x1000. If the type is still 0, 0x7C8D80 takes
  the first cell whose nibble is not 0xF and uses `nibble + 1` (then 0x7D7310 again).
- 0x7C8C60 builds positions: vertex (x, y) = `corner + (x, y) · 4.1666665` (0x00A403A0), z = height.

**Geometry** (`CMeshGeomFactory_Liquid`, vtable 0xA404D4, build 0x7D43F0):
- 0x7A7CC0 writes the vertices, 0x7A7B00 one vertex. Water UVs are `(position - corner) · 0.24` (0x00A3FAB4,
  i.e. one repeat per 4.17 yards, before the material's texture matrix); magma/slime (LiquidMaterial vertex
  format 1) use `s16 / 256` (0x00A3FDC8). The depth value is `table[data[0]]`, a table chosen by LiquidType
  int 0 (0x79B870, 0xADFBB4); for magma it is 0.
- 0x7A7920 emits triangle strips for cells with `(t & 0xF) != 0xF` and **not** `t & 0x80`.
- 0x7A7F60 handles the 0x80 cells: each is clipped against the portals of the groups that overlap it and drawn
  as a fan.

**Render setup** (0x793D20, per frame for visible groups): an unknown type falls back to 1 ("WMO: Liquid type [%d]
not found, defaulting to water!"). In a group that is neither exterior (0x8) nor 0x40, water types become
17 ("WMO Water - Interior") unless LiquidType flag 0x200 is set; interior liquids take their colour from the
group's light instead of the zone's.

**openwow:** `formats::wmoLiquidType` is 0x82E0 + 0x7310 + 0x8D80. `LiquidRenderer::addWmoLiquid` builds one
mesh per placed group with the WMO's transform. Approximations:
- 0x80 cells are drawn whole, not portal-clipped.
- WMO water is drawn opaque in the far (deep) colour with faint ripples (`liquid.frag`, `params.z`), since the
  depth table isn't RE'd; `data[0]` still goes into the vertex. In the Stormwind canals it is 86 on every wet
  vertex.
- Interior water keeps type 13 and the zone's river colours (no switch to 17, no group light).
- Water UVs are 0.12 per yard, half the client's 0.24 base: the client's own scale looked too fine without its
  texture matrix (still to be RE'd, T-0047).

Compared with the original in the Stormwind canals (-8740, 740, eye at 109.7, facing south, 08:20;
`.re-cache/screenshots/compare-stormwind-canal.png`): the canal outlines, docks and opacity match, and so do the
ripple density and contrast. Ours is a little greener and brighter, like the rest of the scene at that time of
day (T-0042).
