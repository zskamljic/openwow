# WMO (3.3.5a, version 17)

Implementation: `src/formats/src/wmo.cpp` (parsing), `src/world/src/wmo.cpp` (rendering).
Reference: wowdev.wiki (WMO). Placement conversion: AzerothCore's vmap4_extractor (read, not copied).

## Files
- Root `Name.wmo`: MOHD (counts, ambient colour at 0x1C, flags u16 at 0x3C), MOTX (texture string block),
  MOMT (64-byte materials: flags, shader, blendMode, texture1 = offset into MOTX, color1, flags1, texture2, …),
  MOGI (32 bytes per group: flags, bounds, name offset), MODS/MODN/MODD (doodad sets, names, 40-byte doodad defs).
- Group `Name_NNN.wmo`: MVER, then **MOGP** whose 0x44-byte header (flags at 0x08, bounds, batch counts at
  0x28/0x2A/0x2C = trans/int/ext) is followed by sub-chunks: MOPY, MOVI (u16 indices), MOVT, MONR, MOTV (first UV
  set), MOBA (24-byte batches: start u32 at 0x0C, count u16, min/max vertex, flags u8, material u8), MOCV
  (BGRA vertex colours, baked interior lighting), MOLR, MODR, MOBN/MOBR, MLIQ.
- Group flags: 0x8 exterior, 0x2000 interior, 0x4 has MOCV, 0x1000 has MLIQ, 0x80000 its water is ocean.
  MOGP +0x34 is `groupLiquid` (see MLIQ below).

## MLIQ (group liquid)
Read by the client only when group flag 0x1000 is set (orig 0x7D7C30).

| offset | type | field |
|---|---|---|
| 0x00 | u32 ×4 | xVerts, yVerts, xTiles, yTiles (verts = tiles + 1) |
| 0x10 | f32 ×3 | corner: model-space origin of the grid |
| 0x1C | u16 | material (MOMT index; the client warns when it is out of range) |
| 0x1E | 8 B × xVerts·yVerts | vertices: 4 bytes of data, then f32 height |
| … | u8 × xTiles·yTiles | cells |

- Vertex (x, y) sits at `corner + (x, y) · 4.1666665` (one ADT unit) with its own height; the grid runs along
  +x and +y of the model. Vertices that only touch dry cells have height 0.
- Vertex data: water keeps a byte in data[0] that the client maps through a per-type table (depth-like;
  0..86 in the Stormwind canals). Magma and slime keep `s16 u, v`, texture coordinates in 1/256 repeats.
- Cell byte: low nibble = liquid kind (0 water, 1 ocean, 2 magma, 3 slime, **0xF = no liquid**), 0x40 fishable,
  0x80 = drawn clipped against the group's portals.
- Liquid type: MOHD flag 0x4 means `groupLiquid` already is a LiquidType id; otherwise it is kind + 1, with 15
  meaning none. With no type, the first wet cell decides (its kind + 1). Ids 1..20 then map onto the WMO
  types: water → 13 (14 with group flag 0x80000), ocean → 14, magma → 19, slime → 20 (docs/re/liquids.md).

## Placement (ADT MODF, 64 bytes)
`nameId` (→ MWID → MWMO path), `uniqueId`, position (x, y = up, z), rotation (degrees), bounds, flags, doodadSet,
nameSet. The same uniqueId appears in every tile the WMO overlaps: place it once.

World transform: `pos_world = (32·T − p.z, 32·T − p.x, p.y)` and `R = Rz(rot.y + 180°) · Ry(rot.x) · Rx(rot.z)`
(T = 533.33). WMO model space is already in world orientation. Verified visually: Northshire Abbey (uid 10286)
sits on its terrain hole with its entrance facing the road.

## Rendering (openwow)
Opaque and alpha-keyed batches go first (alpha test at 224/255), then alpha-blended batches (blendMode ≥ 2) with
depth writes off. Interior groups use `texture × MOCV × 2`. Exterior groups use sun + ambient like terrain.
Unlit materials (flag 0x1) show the raw texture. Clamp flags (0x40/0x80) select clamped samplers.
MLIQ goes to the LiquidRenderer (`addWmoLiquid`), placed with the WMO's transform.
TODO: doodad sets (M2s inside WMOs), portals/occlusion, the exact original lighting formula (compare captures),
second UV set and blend shaders, back-face culling per material (flag 0x4 = two-sided).
