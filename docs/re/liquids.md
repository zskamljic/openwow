# Liquids (rivers, lakes, ocean, magma, slime)

Reimplemented in `src/formats/src/adt.cpp` (MH2O parsing), `src/formats/src/wmo.cpp` (MLIQ parsing and
type resolution) and `src/world/src/liquid.cpp` (`LiquidRenderer`, with the shaders `liquid.vert` and
`liquid.frag`).

## Loading (`CMapChunk` liquid setup, 0x7C5690)

There are two sources, both handled per map chunk:
- **MCLQ**, the pre-WotLK format (T-0121). MCNK flags 0x4/0x8/0x10/0x20 each add one 0x324-byte layer, in that
  order, of LiquidType 1/2/3/4 (Water, Ocean, Magma, Slime); on map 530 (Outland, global 0x00ADFBC4 == 0x212) the
  magma layer is 15 (Green Lava). The data is found through MCNK +0x60/+0x64 (offset and size of the sub-chunk,
  whose own size field is not used). Each layer: f32 min and max height, 9×9 vertices of 8 bytes, 8×8 cell bytes
  at +0x290, then 0x54 bytes of flow data (unused here). It always spans the whole chunk (x, y 0..8).
  - Vertices (`CMclqVertices`, vtable 0xA594A8: height 0x8A3200, depth 0x8A3220, uv 0x8A3250): height = f32 at +4 (formats 0 and 1), depth =
    u8 at +0 (format 0), uv = u16 s, t at +0 (format 1); the format is the LiquidType's LiquidMaterial's.
  - A cell has this layer's liquid when its low nibble is not 0xF and `(nibble ^ (type - 1)) & 3 == 0` (0x7CE180);
    bit 6 is "fishable", bit 7 a flag the client returns too.
  - **Who uses it:** a scan of all 5744 ADTs (MCNK flags & 0x3C or MCLQ size > 8): **all of Outland**
    (Expansion01, 386 tiles, no MH2O there) and many instances (Sunwell, Shadowfang, Deadmines, Caverns of Time,
    Hillsbrad Past, Zul'Gurub, Karazhan, Ahn'Qiraj, battlegrounds PVPZone01..05, Utgarde "Valgarde70", Drak'Tharon
    …). openwow drew no liquid in any of them before T-0121.
  - Both kinds are built per chunk (MCLQ first, then MH2O); a 3.3.5a tile carries one or the other.
  - Compared with the original in Zangarmarsh (975, 8510, 30, facing south-west;
    `.re-cache/screenshots/compare-zangarmarsh-mclq.png`, top = original): the water is there with the same
    outline and tone; the original's ripple flecks look 2-3x larger (open, T-0279).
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
  - 23..40: float 2 = the depth ramp's v scale (1 for water).
  - 41..44: ints. 0 = depth table (see Rendering), 1 = animation period in ms (1250 for water).
- **LiquidMaterial:** `{id, vertexFormat, flags}`. Material 1 → format 0 (water), 2 → format 1
  (magma and slime).
- **Unknown types:** the client falls back to water ("Liquid type [%d] not found, defaulting to water!").

### AreaTable LiquidTypeID overrides (T-0279)

`FUN_009905C0` (0x009905C0) resolves an area's liquid override from a **basic** liquid id (1..20):

    if (areaId == 0 || type == 0 || type >= 21) -> LiquidType.dbc row for `type`
    row = AreaTable row for areaId (DB object 0x00AD314C)
    i = (type - 1) & 3
    id = row->LiquidTypeID[i]        // in-memory row +0x34 + 4*i
    if (id == 0 && row->parent != 0) // parent is row +0x8
        id = AreaTable(parent)->LiquidTypeID[i]
    if (id != 0) -> LiquidType.dbc row for id (DB object 0x00AD407C), or no row
    else         -> LiquidType.dbc row for `type` (table 0x00AD4084)

The four DBC fields are disk +0x74..+0x80 (AreaTable fields 29..32); the locstring at disk +0x2C is stored as
one pointer in the client's 0x50-byte record, moving them to +0x34..+0x40. Dump (`owtool dbc dump AreaTable`):
Naxxramas (id 3456) has `LiquidTypeID[3] = 21` (Naxxramas - Slime), Hyjal Summit (3606) `LiquidTypeID[0] = 61`
(Hyjal Past - Water), Serpentshrine Cavern (3607) `LiquidTypeID[0] = 41` (Coilfang Raid - Water), Wintergrasp
(4197) `LiquidTypeID[0] = 81` (Lake Wintergrasp - Water). Alliance Base (3707) has no override and inherits
Hyjal Summit's `61` through the parent id at `+0x8` (DBC field 2).

**Where it is used:** the only call is from 0x007A1BC0 at 0x007A1C86 (a unit's liquid-state update). It first
needs `row->flags & 0x4` or a deeper-than-unit-height surface, then sets/clears bit 0x100 from row flag bit 0
(`flags & 0x1`) and bit 0x200 from row flag bit 1 (`flags & 0x2`) of the unit's state at `+0x7C`
(disassembly 0x007A1C94..0x007A1CCE). Rendering keeps the
basic id stored on `CChunkLiquid` at `+4` (`CChunkLiquid_WriteVertices` 0x007CE390, `Liquid_GetDepthTable`
0x0079B870); the water-walk collision queries also look up the basic id directly (0x007A5A60 for MH2O,
0x007C94B0 for MLIQ). So the override changes the unit's water state, **not** which liquid material is drawn or
which surfaces water walking keeps. `ow::world::LiquidTypes::areaLiquidType` implements the resolver; openwow's
renderer and liquid grid deliberately keep the basic id for the paths above.

## Rendering

`Liquid::CMaterialWater` (vtable 0xA59544, render 0x8A5590) draws water and ocean with `vsLiquidWater` and
`psLiquidWater`, which are ARB text in the MPQs (`shaders\vertex\arbvp1_cg12\`, `shaders\pixel\arbfp1\`).
openwow: `liquid.vert` / `liquid.frag`. Reverse-engineered in T-0098.

**Textures.** LiquidType texture 1 (the procedural depth ramp) goes to stage 0x15 = `tex0`, through the matrix
`diag(1, float 2)`. Texture 0 (the animated ripple, `"%d"` frames) goes to stage 0x16 = `tex1`, through
`rotation(float 1) * scale(float 0)`. Blend mode 2 (alpha).

**Pixel program** (exact):

    rgb = primary.rgb * tex0.rgb + tex1.rgb + tex1.a * (secondary.rgb + 0.25)
    a   = primary.a * tex0.a

- `primary` = `(ambient + diffuse * sat(n·l)) * vertexColour` (+ up to 3 point lights; the program variant is
  picked by count). Terrain water's vertex colour is white and its normal (0, 0, 1) (0x7CE390), so primary.a = 1
  and **the opacity is the ramp's alpha**, i.e. LightParams' shallow → deep alpha by depth.
- `secondary` = Blinn-Phong specular, `pow(max(n·h, 0), 6) * specularColour`. Constants from 0x8A38B0: c33[3].rgb
  is the light block's +0x6C..+0x74 (assumed to be the Sun band like the terrain's c27, not checked), w =
  `kSkyShapeA` (6.0, 0x9E8CF8).
- The ripple textures are nearly black in RGB with the pattern in alpha (lake_a alpha median 0.20), so the ripple
  shows as `tex1.a * (spec + 0.25)`: white flecks on the depth colour.

**Depth → ramp coordinate.** Each vertex stores `(0, table[depthByte])`. `Liquid_GetDepthTable` (0x79B870) picks
`g_liquidDepthTables[LiquidType int 0]` (0xADFBB4), built at startup by 0x79E3C0:
table 0 = `min(1, d / 42)` (Water, Slow/Fast Water and the other river types), table 1 = `min(1, d / 255)` (Ocean*,
WMO Water, WMO Ocean, WMO Interior). Magma/slime (vertex format 1) have no table. Note int 0 is this table index
and int 1 the animation period (1250); an earlier version of this file called int 1 the first int.

**Procedural ramps** (0x8A2E20 creates three 8 × 64 textures; LiquidType texture 1 names them):
- `proceduralRiverDepthTex` / `proceduralOceanDepthTex` (fill 0x8A2BF0): row `y = close + (far - close) * y / 64`
  in RGB and alpha (8.8 fixed point), so the last row stops one step short of `far`. River: DayNight +0x114/+0x118
  (LightIntBand 16/17) and alphas +0x140/+0x144; ocean: +0x10C/+0x110 (bands 14/15) and +0x148/+0x14C. DayNight
  colours are at `+0xD4 + 4 * band` (defaults written by 0x7F3230). **The ocean's last row** goes RGB → HSV,
  V × 0.9 (0xA02A34), back to RGB (= RGB × 0.9), with alpha forced to 0xFF (0x9851A0), so deep ocean is opaque.
- `proceduralWmoWaterTex` (fill 0x8A2AC0): left 4 columns = the river far colour (+0x118), right 4 = white, alpha
  from the river shallow to deep alpha by row. Which u the WMO vertices use (0x7A7B00's `param_7`, passed in by
  0x7A7CC0's caller) is not traced; openwow uses the coloured half.
- The ramps are re-filled when the light changes; openwow evaluates the same rows in the shader from push
  constants (`ow::world::liquidRampRow`, `ramp()` in liquid.frag) with linear filtering, clamped at the edges
  (the sampler state of the procedural textures was not checked).

### Magma and slime (`Liquid::CMaterialMagma`)

Vtable 0xA595A4, constructor 0x8A4190 (loads `vsLiquidMagma` / `psLiquidMagma`), render 0x8A6090 (T-0121).

    vertex: primary = vertex colour (no lighting), texcoord0 = textureMatrix * uv
    pixel:  rgb = primary.rgb * tex0.rgb,  a = 1  (linear fog)

- tex0 is LiquidType texture 0's animation frame with a **fixed period of 1250 ms** (0x4E2 in the render; magma's
  int 1 is 0).
- The texture matrix (0x8A34B0) is identity plus a translation: `t = (now % p) / p` with `p = round(1000 / f)` ms
  for f = LiquidType float 0 (u) and float 1 (v), 0 when f is 0. So for magma those two floats are **scroll speeds
  in repeats per second**, not scale and rotation. ADT Magma/Slime/Green Lava: float 0 = 0.025 (u, 40 s); WMO
  Magma/Slime, CoA Black and Chamber Magma: float 1 = 0.1 (v, 10 s). Its 3×3 part is scaled by 0xB23F64, which
  0x7997D0 sets to 1.0 (through 0x8A1770) and nothing else changes.
- The vertex colour is white for ADT magma and the MLIQ material colour for interior WMO magma (below).

openwow: `liquid.frag`'s ramp-None branch, `ow::world::liquidScroll`.

**Animation frame** (0x8A1D60): `round(frames * (timeMs % period) / period - 0.5)`.
**UVs:** ADT water `position * 0.06` per yard (0xA40410, one repeat per 4 cells), magma/slime `u16 * 3 / 256`
(0xA40414; 0x7CE390 reads the uv words as unsigned), then the texture matrix.

Compared with the original at Crystal Lake (-9400, -180, 07:18) and in the Stormwind canals (-8740, 740, 08:20),
`.re-cache/screenshots/compare-crystal-lake-water.png` / `compare-stormwind-canal.png` (top = original): opacity,
ripple flecks and the deep/shallow look match; ours is slightly bluer, like the rest of the scene (T-0042).

**Still open:**
- Point lights in the vertex program; the specular colour's source (+0x6C); the procedural textures' sampler state.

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
not found, defaulting to water!"). A liquid is **interior** when its group is neither exterior (0x8) nor 0x40 (or
a flag 0x2 of the scene's group entry is set, not traced) and its LiquidType lacks flag 0x200 (WMO Ocean has it).
Then (T-0121):
- the water ids 1..20 with `(id - 1) & 3 == 0` become 17 ("WMO Water - Interior"); magma and slime keep theirs;
- the geometry factory's vertex colour (+0x14, setter 0x7D43E0) is `MOMT[MLIQ material].+0x1C`, the material's
  second (diffuse) colour, found through 0x7A6D70 (group +0x130 = MLIQ material, map object +0x160 = MOMT at a
  0x40 stride). Exterior liquid gets 0xFFFFFFFF;
- the factory's ramp u (+0x20, setter 0x7D4370) is 1.0, so proceduralWmoWaterTex is read in its **white** half;
  exterior liquid reads u = 0, the river-far half;
- `CClientEnvironment_Liquid_Create`'s argument is this interior flag (env +8). Its light (0x7D4F40) is the world
  light outdoors, and indoors a fixed directional light 0xD31990: direction (0, 0, -1), diffuse white, no ambient,
  no specular. On a flat surface that makes primary exactly the vertex colour. The vertex program's primary alpha
  is the vertex colour's alpha, so interior opacity = material alpha × ramp alpha.

Ironforge's lava is WMO Magma (19) in interior groups with material colours 0xFF959595 and 0xFF7F7F7F (drawn at
58% and 50%), its canal water becomes 17 with 0xFF1D4767, and Undercity's slime is WMO Slime (20) at 0xFF959595.

Compared with the original (`.re-cache/screenshots/compare-ironforge-lava.png`, `-ironforge-interior-water.png`,
`-undercity-slime.png`, top = original): the Great Forge pit lava is the same dark red with black crust (it was
bright before the material colour), the Undercity slime (1765, 300, -58, facing south) samples 41,86,10 against our
38,79,9, and the Mystic Ward fountain water has the same blue tint relative to its scene (our interior is about
twice as bright overall). The bright yellow pool under the Great Forge lavafall is not a liquid in either client.
T-0278 traced it to two **gameobject M2s**, `ForgeLavaA/B` (display ids 2374/2375, entries 171717/171716), whose
material flags 0x5 (unlit, unfogged), blend 0 and `MOLTONSTEEL01.BLP` (level-0 average (237,184,16)) make the bright
yellow layer. At the original camera decoded from the world-to-view rows at 0x00D250A0
(`(-4800,-1100,500.672)`, yaw -93.1646°, pitch 36.65° down), the live 1920x1200 original has 1,150 yellow pixels
while ours had 362,039 of 921,600; skipping the two displays removed every one. The client hides them with the
linked-group portal-rect cull in docs/re/spell-rules.md; after that fix ours has 0 yellow pixels and an overall mean
of (69.7,18.7,4.9) against the original's (68.9,18.7,5.9). Its 1280x720 frame is **pixel-identical** to the earlier
`OW_T0278_SKIP_LAVA=1` probe (max per-channel difference 0): the cull removes only those two M2s. At the older
T-0121 view (`-4800,-1100,515`, yaw 270°, pitch -30°) the frame is also unchanged, with 16,410 yellow pixels. The
dark pit lava remains WMO Magma at 58% colour.

**openwow:** `formats::wmoLiquidType` is 0x82E0 + 0x7310 + 0x8D80. `LiquidRenderer::addWmoLiquid` builds one
mesh per placed group with the WMO's transform. Approximations:
- 0x80 cells are cut by the portal planes as the client does (T-0221, docs/formats/wmo.md#portals).
- WMO water uses the WMO ramp like the client (above): `data[0]` through depth table 1. In the Stormwind canals it
  is 86 on every wet vertex, so v = 0.34 and the alpha is about 0.67.
- Interior liquid follows the rules above (`ow::world::wmoLiquidLook`); the scene-group flag 0x2 is not used.
- Water UVs are 0.12 per yard, half the client's 0.24 base, which looked too fine; the texture matrix is the same
  as for ADT water (rotation and scale from LiquidType), and the vertex writer's own matrix is identity (0x7D43F0 builds
  it), so this difference is still unexplained.

Compared with the original in the Stormwind canals (-8740, 740, eye at 109.7, facing south, 08:20;
`.re-cache/screenshots/compare-stormwind-canal.png`): the canal outlines, docks and opacity match, and so do the
ripple density and contrast. Ours is a little greener and brighter, like the rest of the scene at that time of
day (T-0042).
