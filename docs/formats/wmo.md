# WMO (3.3.5a, version 17)

Implementation: `src/formats/src/wmo.cpp` (parsing), `src/world/src/wmo.cpp` (rendering).
Reference: wowdev.wiki (WMO). Placement conversion: AzerothCore's vmap4_extractor (read, not copied).

## Files
- Root `Name.wmo`: MOHD (counts, ambient colour at 0x1C, flags u16 at 0x3C), MOTX (texture string block),
  MOMT (64-byte materials: flags, shader, blendMode, texture1 = offset into MOTX, color1, flags1, texture2, color2 (+0x1C, the colour of interior liquid), …),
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

## Portals

**MOPR** side: the sign of the plane on which the listing group lies (positive: `n·p + d > 0`). A portal leads
somewhere only from that side: `(n·eye + d) * sign(side) >= 0`.

**The sky-related group flags** (`wmoGroupFlag`, src/formats/include/ow/formats/wmo.hpp):

- `0x100` **show exterior sky**: an interior group that still sees the outdoor sky. CWorldScene_LocateCamera
  (0x00795D40) gives camera groups whose flags OR to `0x40140` (`0x100 | 0x40000 | 0x40`) outdoor fog and light.
  Of the 3.3.5a client's 9,346 groups in 1,985 WMO roots, 116 set it, 99 of them interior (`0x2000`).
- `0x40000` **show skybox**: the group uses the root's **MOSB** skybox. CMapObj_ReadRootChunks (0x007D7470)
  clears the bit in every MOGI entry when MOSB is absent or its string is empty; CMapObjGroup_OnRead (0x007D82E0)
  does the same for MOGP. When the camera walks into such a group from inside, CMapObj_WalkPortals (0x007AC060)
  copies the skybox name from `CMapObj+0x12C` (the parsed MOSB) into `0x00CD861C`. 146 groups set it, 140 interior.
- `0x400000` **no camera collision**: the group is skipped by the camera's group ray
  (CMapObj_FindCameraGroups 0x007D59B0, mask `0x410080 = 0x400000 | 0x10000 | 0x80`). No 3.3.5a WMO group sets it;
  the bit is still tested by the client. `0x80` is the separate unreachable/no-collision bit for units and camera.

**The camera's groups** (0x00795D40, every frame; `ow::world::cameraGroups`, wmo_portals.hpp): a ray from the camera
(0x00CD8F5C, the eye itself, not the player) 1760 yards straight down (0x00A3E6E8), ending at the terrain if that is
nearer. Over every WMO placement (0x007D59B0) the nearest group mesh it hits wins; groups flagged `kNoCollision`
(0x80), `kAlwaysDraw` (0x10000) or `kNoCameraCollision` (0x400000) are skipped. Then the portals (0x007AF280):
if the ray crosses a portal no farther down (1e-4) than that hit, the camera is in the group on its side of the
portal, and in the one beyond as well unless that is exterior.
A first group that is exterior (0x8) means the camera is outside. The list is 0x00CDB0D4, the placement 0x00CD87A4;
the fog (0x007A1150) reads the same list.

**What is drawn** (0x0079A870; `WmoRenderer::cull`). The walk (0x007AC060, `walkPortals`) goes through portals in
screen space: each portal's rectangle (0x007A9090, `portalRect`) is the bounds of its polygon clipped to the near
plane and projected, or the whole screen when the eye is within 0.01 of its plane and over it (0x007A7210). A
portal that faces the eye and overlaps the current rectangle leads into the group beyond, with the overlap as the
new rectangle (the client clamps maxY to the portal's alone; kept), unless the overlap is narrower than 0.001; ten
portals deep at most (0x00ADFE40). Groups flagged 0x10000 are never walked into; they show whenever their box is in
view.
- Camera inside (0x007AD1F0): the walk starts at the camera's groups with the whole screen. It stops at exterior
  groups (0x10008) and notes every portal into an outdoor-view group (`kOutdoorViewTarget`, 0x50148; 0x007A8F20);
  only when one was noted are the terrain, sky, outdoor doodads, ADT liquids and the other WMOs drawn (else the sky
  pass paints the fog colour).
  Then CWorldScene_CullMapObjGroups (0x00799F80) goes over the scene's exterior groups (list 0x00CDAF50, every
  placement's, **the camera's own included**): each whose box is in view is drawn and walked inwards when the way out
  was seen, or when its box overlaps that of a group already drawn this frame (list 0x00CDB088; boxes compared as
  min <= other max, other min < max), with or without a way out. T-0475: the camera ray counts every face (mask
  0x80, 0x007CB0C0), so a camera just over the Mudsprocket lab's sloped door frame (-4600.5, -3170.3, 40.5) is in
  its entrance group; its exterior group, with the steps under the player, still shows through that overlap.
  `WmoRenderer::cullExteriorsFromInside`, `exteriorDrawnFromInside`.
- Camera outside (0x00799F80 -> 0x007B3A10): per placement, every exterior group whose box is in view is drawn and
  starts a walk that only goes into non-exterior groups. Interior groups no walk reaches are not drawn.
- A placement's doodads show with the groups that list them (**MODR**, group flag 0x800: u16 MODD indices), and a
  group's MLIQ with its group. Its cells flagged 0x80 are cut by the planes of the group's portals into groups whose
  MLIQ grid overlaps the cell in x and y, keeping the group's side, `(n·p + d) · side >= 0` (0x007A7F60 with the
  polygon clipper 0x007D9470; `liquidCellClips`), and drawn as fans. In Ironforge's lava 12 to 25 cells per group
  are cut.

Seen inside Ironforge at (-4890, -1000, 518) facing 315: like the original's frame
(`.re-cache/screenshots/orig-ironforge-interior-fog.png`), the fog colour with only the nearby room; before, the
far halls, their doodads and the lava showed. Stormwind's trade district at (-8830, 630, 96) had been taken for
indoors by the old bounds-and-floor guess (a fogged sky); it is outside now.

Not done: the outdoor scene is drawn whole rather than clipped to the noted portals' rectangles (0x0079A790 with
the union at 0x00ADF58C), and the second camera slot (0x00CDB0E4, placements flagged 0x400).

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
No such portal in reach: the WMO fog alone. The branches after the call (T-0221) test the flags (+8) of the
**LiquidType** the camera is submerged in, not an AreaTable row: `FUN_00780620` returns 0x00CD8794, which
0x00790920 sets from the liquid at the camera (0x007A0B00 outdoors, 0x007C8360 in a WMO group; its depth below the
surface in 0x00CD8790), and the row comes from LiquidType's table (0x00AD4084). With no liquid, or none of the
cases below, the lerp above runs. Under a liquid with flag 0x100 while the WMO fog's first word lacks 0x10, or with
flag 0x20 while it lacks 0x100, the day/night fog is kept and saved; under one with 0x40 the saved fog replaces the
day/night one. openwow has no underwater camera fog yet, so none of this is followed.

openwow: `ow::world::wmoFog` (scene_collision.hpp) and World::draw's lerp. Checked inside Ironforge (the
original's frame from (-4890, -1000, 518) facing 315): background (181, 135, 118) in the original, (182, 136,
118) ours; Ironforge's fog 1 is the forge's orange (231, 133, 67), blended over fog 0's blue.

## Rendering (openwow)
Opaque and alpha-keyed batches go first (alpha test at 224/255), then alpha-blended batches (blendMode ≥ 2) with
depth writes off. Interior groups use `texture × MOCV`, with the uploaded, unmodified MOCV. Exterior groups use
sun + ambient like terrain. "Interior" means MOCV present and neither 0x8 nor 0x40 set, the same `0x48` mask the
client uses to pick interior lighting (0x793D20). Stormwind's exterior canal group 283 has an all-black MOCV and
drew black when MOCV was used for every group without 0x40.
Unlit materials (flag 0x1) show the raw texture. Clamp flags (0x40/0x80) select clamped samplers.
MLIQ goes to the LiquidRenderer (`addWmoLiquid`), placed with the WMO's transform.
TODO: the exact original lighting formula (compare captures),
second UV set and blend shaders.

**Why no ×2 on batches (T-0487).** The client's batch loops (0x007AC6A0 classic, 0x007A9380 when MOHD flag 0x2
selects the unified path) both compute the same fixed-up colour through 0x007A8940: wowdev's
`CMapObjGroup::FixColorVertexAlpha` subtracts MOHD's ambient, halves RGB, then the batch shaders scale back up.
Our parser keeps the file's MOCV, so the two operations cancel and the vertex colour is used as stored. The
separate ×2 in `CMapObjGroup_ColorAt` (0x007C7FE0) belongs to entity link colours (see docs/re/lighting.md), not
to WMO batch rendering. An interior batch uses zone light only when the group has no MOCV; material lighting
(0x007A8B10) chooses between the group ambient and the world light.

Matched Goldshire/Lion's Pride Inn capture (1920x1200, camera (-9459.0003, 16.1998, 58.9642), yaw -126.76°,
pitch -10°, fov 54°, time 8:43): with `×2` the block-median original/ours brightness ratio was 2.08; with raw
MOCV it is 1.056 (luma correlation 0.601 → 0.647). The walls and shuttered window now have the original's
beige-grey instead of near white. A Northshire Abbey cross-check was inconclusive (camera/geometry mismatch),
so it is not used as evidence here.

**Back faces** are culled unless the material is two-sided (MOMT flag 0x4): every batch loop (0x007AC6A0, its
variants 0x007AC9F0 and 0x007A9380) sets render state 0x11 (culling) to `!(flags & 0x4)` before the batch's draw
(`WmoRenderer::drawPass`, dynamic cull mode). Some walls are only meant to be seen from one side: Undercity's Trade
Quarter (group 52) has a hollow column at its centre whose walls face outwards, so from inside it, at
(1600, 240, -40), the original shows the open hall; drawing both sides put the camera in a purple tube (T-0277,
matched side by side facing north and west).
