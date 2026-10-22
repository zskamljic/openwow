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
- The client ships **nine 0-byte group files**, all numbered past their root's MOHD group count (e.g.
  `Ulduar_Ext01_007.wmo` and `_008.wmo`; the root has 7 groups). Nothing loads them; the T-0137 parser
  sweep skips them. Every other group (9346) parses.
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

## BSP and portals
- MOGP header +0x24/+0x26: `portalStart`, `portalCount`, a range of the root's **MOPR** (8 bytes: u16 portal,
  u16 group on the other side, s16 side, u16 pad).
- **MOBN** (16 bytes per node): u16 flags (bits 0..1 = splitting axis x/y/z, 0x4 = leaf), s16 negative child
  (coordinates below the plane), s16 positive child (-1 = none), u16 face count, u32 first face (into MOBR),
  f32 plane distance. **MOBR** is a u16 list of triangle indices (triangle t = MOVI[3t..3t+2]). The client reads
  them in 0x7D7C30 (group flag 0x1).

## Indoor culling (openwow approximation)
Inside Ironforge the original shows the fog colour wherever the WMO has no geometry; it draws no terrain, sky or
outdoor doodads (`.re-cache/screenshots/orig-ironforge-interior-fog.png`, from (-4890, -1000, 518) facing 315°).
We approximate that without real portal culling (`WmoRenderer::locate`, `World::draw`):
- The point looked up is 1.5 yards below the camera (where a player's feet would be; the original's lookup point
  is not RE'd yet).
- The containing group is the one whose MOGP bounds contain the point and whose floor straight below (a ray
  through the BSP, `WmoGroup::floorBelow`) is closest.
- If that group is interior (0x2000, not 0x8) and none of its portals leads straight to an exterior (0x8)
  group, terrain, sky, ADT doodads, ground clutter and ADT liquids are skipped and the sky pass paints the fog
  colour. Everything else is drawn as before (no portal visibility yet).

Not done: portal-based visibility, the interior light (the original's fog in Ironforge is a warm pinkish colour,
ours is Dun Morogh's blue), and the original's own group lookup.

`nameId` (→ MWID → MWMO path), `uniqueId`, position (x, y = up, z), rotation (degrees), bounds, flags, doodadSet,
nameSet. The same uniqueId appears in every tile the WMO overlaps: place it once.

World transform: `pos_world = (32·T − p.z, 32·T − p.x, p.y)` and `R = Rz(rot.y + 180°) · Ry(rot.x) · Rx(rot.z)`
(T = 533.33). WMO model space is already in world orientation. Verified visually: Northshire Abbey (uid 10286)
sits on its terrain hole with its entrance facing the road.

## Fog

**MFOG** (root, 48 bytes each; the client keeps it at CMapObj+0x158, count at +0x194, read in the root's
fixed chunk order by 0x007D7470): u32 flags (0x1: never used for the camera), position (3 floats, model
space), inner radius, outer radius, then the fog (end, start scalar, BGRA colour) and the underwater fog
(the same three). Fog 0 is the WMO's default. **MOGP** bytes 48..51 are the group's four fog ids into it
(0: none; the client's group object holds them at +0x58).

**For the camera** (0x007A1150, through 0x0077FB90, which skips it while the player has flag 0x10 at
`+0x1008 + 8`): nothing when the WMO has only fog 0, or when none of the camera's groups is interior (the
group flags `0x48` - exterior and 0x40 - count as outside). Otherwise start from fog 0; take each fog id of
the camera's group whose sphere holds the camera (distance < outer radius, flag 0x1 clear); blend them in
farthest first (a max-heap, 0x007A0F50), each with weight 1 inside the inner radius and `1 - (d - inner) /
(outer - inner)` beyond it (0x007A0CD0 lerps end, start scalar and the colour bytes, fog and underwater).

**Against the outdoor fog** (0x007F16F0): the day/night fog moves toward the WMO's by `clamp(d * 0.04, 0, 1)`
(0x00A32E2C), where `d` is the distance from the camera to the nearest portal into an outside group
(0x007D77C0: up to four portals deep, only portals nearer than 25 yards, 0x00A2E868; the distance to the
portal's polygon - to its plane when the camera projects inside it, else to its nearest edge, 0x00984E50).
No such portal in reach: the WMO fog alone. AreaTable flags 0x20/0x40/0x100 of the camera's area change
which fog is kept in some cases (the branches after the call); not followed yet.

openwow: `ow::world::wmoFog` (scene_collision.hpp) and World::draw's lerp. Checked inside Ironforge (the
original's frame from (-4890, -1000, 518) facing 315): background (181, 135, 118) in the original, (182, 136,
118) ours; Ironforge's fog 1 is the forge's orange (231, 133, 67), blended over fog 0's blue.

## Rendering (openwow)
Opaque and alpha-keyed batches go first (alpha test at 224/255), then alpha-blended batches (blendMode ≥ 2) with
depth writes off. Interior groups use `texture × MOCV × 2`. Exterior groups use sun + ambient like terrain.
"Interior" means MOCV present and neither 0x8 nor 0x40 set, the same `0x48` mask the client uses to pick interior
lighting (0x793D20). Stormwind's exterior canal group 283 has an all-black MOCV and drew black when MOCV was
used for every group without 0x40.
Unlit materials (flag 0x1) show the raw texture. Clamp flags (0x40/0x80) select clamped samplers.
MLIQ goes to the LiquidRenderer (`addWmoLiquid`), placed with the WMO's transform.
TODO: portal visibility, the exact original lighting formula (compare captures),
second UV set and blend shaders, back-face culling per material (flag 0x4 = two-sided).
