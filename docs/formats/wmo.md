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
- Group flags: 0x8 exterior, 0x2000 interior, 0x4 has MOCV.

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
TODO: doodad sets (M2s inside WMOs), portals/occlusion, the exact original lighting formula (compare captures),
second UV set and blend shaders, MLIQ liquids, back-face culling per material (flag 0x4 = two-sided).
