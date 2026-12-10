# The minimap (CGMinimapFrame)

FrameXML's `Minimap` (Minimap.xml: 140x140, `minimapPlayerModel="Interface\Minimap\MinimapArrow.mdx"`,
`minimapArrowModel="Interface\Minimap\Rotating-MinimapArrow.mdl"`) is the game frame type `Minimap`
(`FrameXML_RegisterGameFrameTypes` 0x00521040). Found for T-0340; addresses are build 12340.

## The frame type

- Factory 0x00514230 allocates `CGMinimapFrame` (RTTI 0x00ACC420) and runs its constructor 0x0057DCA0:
  CSimpleFrame's (0x004922F0), vtable **0x00A11DD8** (CSimpleFrame's is 0x009EB8F8), the first one made is
  remembered at 0x00BEBA88; `EnableEvent(2)`; the blip/arrow quad sizes at 0x00BEBA44..0x00BEBA5C and the corner
  tables at 0x00BF7FC8.. (sizes x 0.5 around 0); a child `CSimpleTexture` at this+0x2A0 anchored CENTER.
- Overridden slots (the rest are CSimpleFrame's):

| Slot | Function | What |
|---|---|---|
| +0x00 | 0x0057DFD0 | destructor |
| +0x5C | 0x0057BEA0 | PostLoadXML: the `minimapPlayerTexture` CVar (else `Interface\Minimap\MinimapArrow.tga`) must load ("Invalid minimapPlayerTexture in Minimap.xml"); the child `MinimapCompassTexture` -> this+0x2A8 (turned with the facing when `rotateMinimap`) |
| +0x78 | 0x0057C6A0 | OnLayerUpdate: CSimpleFrame's, then the player's facing (object vtable +0x34) -> **0x0057BCC0** (this+0x2A4, then the arrow's UVs; with rotateMinimap it passes 0, T-0426) |
| +0x7C | 0x0057C720 | the mouse over the minimap (blip tooltips) |
| +0x84 | 0x005832C0 | OnFrameRender(batch, layer): CSimpleFrame's (0x00490840) for the layer, then **for layer 0 (BACKGROUND) only** queues the draw callback 0x005832A0 -> **0x00581E80** |
| +0x94 | 0x0057D580 | 0x0048F620 then CSimpleFrame's 0x00490980 |
| +0xD0 | 0x0057BC90 | CSimpleFrame's 0x004915A0; when it is true, 0x00ACEBAC = 1 (the tiles are placed again on the next draw) |

So the map is drawn **after the frame's BACKGROUND regions and before its BORDER layer**.

## Textures (0x005832F0, the minimap's init)

`Textures\MinimapMask` (0x00BEBA30, replaced by `Minimap:SetMaskTexture(file)` 0x00583860, a global, not per
frame), `Interface\Minimap\POIIcons` (0x00BEBA3C), `ObjectIcons` (0x00BEBA38), `PartyRaidBlips` (0x00BEBA34), the
vehicle icons (0x00BEBA04..), `Rotating-MinimapArrow` (0x00BEBA24), `-GuideArrow` (0x00BEBA2C), `-CorpseArrow`
(0x00BEBA28), `-GroupArrow` (0x00BEBA20). Freed by 0x0057BD90.

## The player arrow (T-0424)

The `minimapPlayerModel` `.mdx` in Minimap.xml is **not** the 3.3.5a arrow: this build's arrow is a 40x40
`CSimpleTexture` child at frame+0x2A0 (ctor 0x0057DCA0). `PostLoadXML` 0x0057BEA0 checks the
`minimapPlayerTexture` CVar, default `Interface\Minimap\MinimapArrow.tga` (the `.tga` string at 0x00A11F00 is
referenced here; the `.mdx` string 0x00A0B637 has no xref). Live 3.3.5a: `Minimap:GetRegions()` is one unnamed
Texture, `GetWidth`/`GetHeight` 40, `GetPoint(1)` CENTER,CENTER,1.449,1.449.

`OnLayerUpdate` 0x0057C6A0 reads the player's facing through the object's vtable +0x34 and calls `0x0057BCC0`, which
stores it at +0x2A4 (and 0x00BEBA70) and rotates the arrow's UVs with **0x00483120** (unless `rotateMinimap`, when
it passes 0 and the compass texture at +0x2A8 turns instead - T-0426). 0x00483120 writes eight floats at
texture+0x140: angle `facing - pi/4` (0x009EA28C), centre 0.5, corners from `sin`/`cos`. Their order is the one
`GetTexCoord` 0x0048C7F0 returns, **UL, LL, UR, LR** - proved by `SetTexCoord` 0x0048E170's usage string
`SetTexCoord(ULx, ULy, LLx, LLy, URx, URy, LRx, LRy)`. At live facing 3.14 the values are UL
(1.208232, 1.205980), LL (1.205980, -0.208232), UR (-0.205980, 1.208232), LR (-0.208232, -0.205980): the arrow
points down.

## Zoom

- `minimapZoom` / `minimapInsideZoom` CVars (default 3) read into 0x00AF4E4C (outdoors) / 0x00AF4E50 (indoors) by
  0x007F6730 (which also loads md5translate and signals event 0xA9).
- `GetZoom` 0x0057BF90 -> 0x007F3B40: the indoor one when indoors (0x00D39434), else the outdoor one.
  `GetZoomLevels` 0x0057BF50 -> 0x007F3B60: **6**. `SetZoom(level)` 0x0057BFD0 -> 0x007F3AE0: "Usage:
  SetZoom(level)" without a number; the number rounded, **unsigned above 4 becomes 5** (so negatives are 5), stored
  in the current one and, when it changed, its CVar set and the tiles redone (0x00D3922C |= 1).
- The radius (yards from the centre to the edge, 0x007F3B90): outdoors `chunks[zoom] * 0.5 * 33.3333`
  with chunks 0x00A41E04 = {14, 12, 10, 8, 6, 4} (233.33 .. 66.67); indoors 0x00A41E1C = {150, 120, 90, 60, 40,
  25}. The outdoor tile path (0x007F5930) uses `(chunks >> 1) * 33.3333`, the same for these even counts.

## The draw (0x00581E80)

Nothing without the mask (0x00BEBA30), without a rect (frame +0x60 bit 0x100) or without the POI icons. Then:
1. The player's position and facing (object vtable +0x2C, +0xB8 field; the camera's without the object).
2. Its rect (0x00489230) becomes the viewport (0x00681F60), an orthographic view over it; with `rotateMinimap`
   (0x00BD093C+0x30) a rotation by -facing about the centre.
3. The tiles: 0x007F5BA0(mapId, position, &normalised, &radius, tiles 0x00BEBB10, &indoors 0x00BF5F10, force
   0x00ACEBAC). Outdoors (not in a WMO group with a minimap) -> 0x007F5930, below. When the window moved or
   force, every tile's quad is made again (0x0057E780 -> 0x0057E630 / 0x0057D5F0).
4. The colour (all four tiles, 0x00582275..0x005822E3): `d = DayNight+0x180` (g_dayNightLight+0, LightIntBand 0,
   direct) lerped toward white by `lum(d) + 0x60` (clamped to 0xFF; lum 0x0057C260 = (G*0x97 + R*0x4D + B*0x1C) >>
   8), then `a = DayNight+0x17C` (g_dayNightLight+4, band 1, ambient) lerped toward that by 0xC0; lerp 0x0057E480
   (thiscall, `this` the colour changed) is `c + ((o - c) * t >> 8)` per byte; the alpha byte is the frame's
   alpha (0x00482E60).
5. Outdoors: 0x0057E540 for each of the 4 tiles: stage 0 the tile's texture (tile +0x90, only when it is placed,
   +0x94 bit 1), stage 1 the mask with the second set of texture coordinates, a quad (index list 0x00ACECE4:
   0,1,2, 2,1,3... as 4 indices). Indoors: the WMO group's map (0x00581740), not done here.
6. Blips (DAT_00BF5FBC entries; POIIcons cells), party and raid members, the POI arrows (0x0057D860: corpse,
   guide, group arrows on the ring), tracked objects (0x0057FF70..0x00580EC0).

### rotateMinimap (T-0426)

The CVar at `0x00BD093C+0x30` is read by the draw, not only at world load. With it set, 0x00581E80 rotates the view
about the camera position: translate by the camera, `Matrix_RotationAxisAngle((0,0,1), -facing)` (0x004C3460), and
translate back. The same matrix (`C44Matrix_TransformPointRowVector @ 0x004C2300`, a 4x4 point transform) is applied to the POI (0x00581E80), party
(0x0057FF70) and tracked (0x00580380) blips before they are placed in the view; the tile quads are world geometry,
so the matrix turns them too. 0x004C3290 writes m0=cos, m1=sin, m4=-sin, m5=cos, i.e. a standard z rotation -facing.
With our square's world->view mapping x = -world.y, y = -world.x this is `(dx*cos(f) - dy*sin(f),
dx*sin(f) + dy*cos(f))` in the y-down square (facing pi/2 takes the point above the centre to its right).

The other passes handle it separately:

- `CGMinimapFrame_SetPlayerFacing` **0x0057BCC0** stores facing at frame+0x2A4 and calls
  `CSimpleTexture_RotateTexCoords` (0x00483120) with **0** instead of facing when rotateMinimap is set: the arrow's
  UVs stop turning and the map turns under it.
- **0x0057D5B0** turns the `MinimapCompassTexture` child at frame+0x2A8 by **-facing** about (0.5, 0.5), but only
  when that texture's +0xCC flag bit 0x20 is set. Ours has no such child texture.
- The party/raid ring arrows (0x00580AE0 / 0x00580B40) subtract facing from the member's bearing before computing
  both the ring offset and the GroupArrow UVs, so the arrow still points at its member. This equals rotating the
  original ring position by +facing: `minimapRingArrowPosition(a - f) == rotate(minimapRingArrowPosition(a), f)`.
- A tile's mask coordinates are computed from the *unrotated* view position by 0x0057D5F0, so they travel with the
  turned tile geometry.

### Indoor WMO maps (start of a trace, T-0426)

0x007F5BA0 branches on the indoors flag at 0x00D39434: indoors it uses `0x00A41E1C[0x00AF4E50]` as the tile size
(150, 120, 90, 60, 40, 25 yards at 0x00A41E1C) while outdoors it uses 0x007F5930. The 252 tile slots start at
0x00BEBB10 (stride 0xA4), +0x90 their texture, +0x94 flags (bit 1 loading, bit 2 loaded). **0x007F5070** formats
`"%s_%03d_%02d_%02d.blp"` (string at 0x00AF4E60) from the map name and three integers, looks the name up via
0x0055F4D0 (md5translate) and loads `Textures\Minimap\<value>` into +0x90; +0x98..+0xA4 keep the integers and
+0x70..+0x84 eight floats (the tile quad). **0x00581740** draws those slots, masking them with 0x00BEBA30; like the
outdoor path it pushes a camera-centred rotation when rotateMinimap is set (0x004C3380). We do not feed the WMO
map id/group or the world->local transform, so the indoor path stays unimplemented; the flag source was not traced
to a client function in this slice.

### Outdoor tiles (0x007F5930, 0x007F5760, 0x007F5240)

The four tiles are a 2x2 block of ADT tiles (533.333 yards) around the player:
- `a = tile(position + 266.667)` and `b = tile(position - 266.667)` (both axes; 0x007F3C80), tile indices being
  `col = floor((17066.667 - y) / 533.333)`, `row = floor((17066.667 - x) / 533.333)`. Equal on an axis: `b = a + 1`
  (or `a - 1` at 63). The block's first tile is `a` (its north-west one).
- The block's origin is that tile's north-west corner `(17066.667 - row * 533.333, 17066.667 - col * 533.333)`;
  the player in the block's unit square is `u = (originY - y) / 1066.667` (east), `v = (originX - x) / 1066.667`
  (south); the radius `r / 1066.667`.
- The slots 0..3 take the tiles at (col, row) + {(0,0), (1,0), (1,1), (0,1)} (0x00A41EF0) and the quarters of
  the unit square 0x00BEBAB0 {u 0-.5 v 0-.5}, {.5-1, 0-.5}, {.5-1, .5-1}, {0-.5, .5-1} (0x009CA3B0). A texture
  already loaded for a tile another slot now shows moves there; a slot whose name is not in md5translate draws
  nothing ("MINIMAPCHUNKNOTFOUND|%d|%d").
- Its texture: `<Map.dbc directory>\map%d_%02d.blp` with (col, row) looked up in md5translate; found ->
  `Textures\Minimap\<value>` (else "No minimap texture: ..."; "NOCONTINENTNAME|%d" without a directory).
- A slot's quad (0x0057E630, 0x0057D5F0): the view square `[u - r, u + r] x [v - r, v + r]` clipped to the
  slot's quarter; nothing when they do not overlap. Its texture coordinates are `(p - quarter's min) * 2`, its
  mask's `(p - (centre - r)) / 2r`, and its position in the frame `W * (u - (cu - r)) / 2r` across and
  `W - W * (v - (cv - r)) / 2r` up (`W` the frame's width times this+0x7C: the map is square, its height unused).

### Tile loading is synchronous (T-0430)

`CGMinimapFrame_Draw` 0x00581E80 calls `Minimap_PlaceTiles` 0x007F5BA0 (its only caller is the draw), which calls
`Minimap_PlaceOutdoorBlock` 0x007F5930 (its only caller is 0x007F5BA0); when the 2x2 block changes, that calls
`Minimap_LoadOutdoorTiles` 0x007F5760 (its only caller is 0x007F5930) **in the same draw**. 0x007F5760 builds the
tile's texture name with `Minimap_TileTextureName`, sets the slot's flag value 2 (loading), calls the texture loader
0x004B9760 with `Textures\Minimap\<md5translate value>`, stores the returned texture in the slot and sets flag
value 4 (loaded), then releases its temporaries (0x0047C500) before returning. The loader itself resolves the file
through MPQ lookups (0x004B6FA0/0x004B95B0) and returns the texture on the same call stack. No queue, worker,
callback or deferred continuation appears in this path: **the client loads minimap tiles synchronously on the frame
that changes the block**. Indoor tiles take the same synchronous route through `Minimap_LoadIndoorTile` 0x007F5070
(the same 0x004B9760 call).

Decompiled with `tools/ghidra.sh q 'decompile 0x007F5760' 'decompile 0x007F5930' 'decompile 0x007F5070'` (output
`/tmp/opencode/t0430-ghidra-tiles.txt`; helper and caller queries in `/tmp/opencode/t0430-ghidra-helpers.txt` and
`/tmp/opencode/t0430-ghidra-callers.txt`). This is static decompilation, not a live original-client comparison.

Measured before any change (docs/perf.md, commit 5d23a19): a Goldshire -> Darnassus teleport and a walk across the
ADT row boundary at x = -9066.667 produced **no frame over 33 ms from minimap tile loads**. The teleport's slow frames
were in the server/map-transfer (873 ms), world-streaming (80-113 ms) and publish (103 ms) phases; its largest render
phase was 20.1 ms. The edge walk's max was 29.90 ms. Following the task's gate, no worker/prefetch was added.

### md5translate (0x007F6540)

`Textures\Minimap\md5translate.trs`, read at world load: lines (String_NextToken on "\r\n");
lines starting `dir:` are skipped; otherwise the name up to the tab is the key (hashed, case-insensitively
0x0076F640) and the part after the tab (at most 0x28 bytes) the file under `Textures\Minimap`.

### Party and raid blips (T-0425, first slice)

- `CGMinimapFrame_DrawPartyRaidBlips` **0x0057FF70** walks two arrays at 0x00BF809C / 0x00BF80AC (count at the
  address, blip pointer at +4). Each record is 0x28 bytes; x/y at +8/+0xC (indoor coordinates are transformed through
  C44Matrix_TransformPointRowVector @ 0x004C2300 first) and the icon cell at +0x1C. It builds a world-space quad from the four corner offsets at
  0x00BF7FC8 (+/- a half blip size, scaled by frame+0x7C), then appends that cell's eight UV floats.
- 0x0057FF70 walks two arrays: the 5-record party array at 0x00BF80AC/0x00BF80B0 (source 0x00BF8208) uses
  `cell = icon - 1`; the 40-record raid array at 0x00BF809C/0x00BF80A0 (source 0x00BF8398) uses
  `cell = icon + 15`. The icon field is at record +0x1C in both. The original trusts the
  record; ours clamps the party cell to 0..31 so bad update data cannot read outside the atlas. We draw party
  members with the first branch and skip the local player (its arrow is drawn separately).
- `Minimap_LoadTextures` **0x005832F0** fills the 32-cell table at 0x00BF7BC8 as 8 columns x 4 rows: `u = (i & 7)/8`
  and the top `v = (i / 8 + 1)/4`, i.e. v increases upward. The cell quad is UL, UR, LL, LR in the table order;
  `MinimapMap` reorders it for Draw2d's UL, UR, LR, LL.
- `0x0057C660` turns a blip's world x/y into the view's coordinates (y **up**, as in the frame's viewport): half the
  square, minus `(blip y - player y)` for x and plus `(blip x - player x)` for y, scaled by 1/zoom. That is the
  east/south mapping of the tile block; ours flips y for Draw2d's y-down rects and uses
  `0.5 + (player.y - blip.y)/(2r)` and `0.5 + (player.x - blip.x)/(2r)`.
- The constructor **0x0057DCA0** sizes the class blips from 0x00A11F90 (0.0375) times 1.6667 * the DDC height; ours
  uses 0.0375 of the map square's width, so the blip keeps its size across frame sizes and zooms.

### Static POIs (T-0492)

In **0x00581E80**, after `FUN_007F3B70` takes the POI list (`count` 0x00D39228, records at 0x00D39614, pointer at
+8), the first blip pass copies one entry per record into the 0x40-byte draw array at 0x00BF5FC0: the icon at
`record + 8 + icon*4` and the name-ish pointer at `record + 0x48`. Here `icon = clamp(FUN_00548D10(record+0x50) - 1,
0, 8)`; the draw loop ignores an icon whose value is >= 0xC4. The record's world x/y are at +0x30/+0x34, and the
quad uses the same 0x00BF7FC8 corners, 0x0057C660 view mapping and 0x0057FCB0/0x0057FEA0/0x0057FD50 path as the
party blips, with the UV table 0x00BF6148 and `Interface\Minimap\POIIcons`. `FUN_0057FBD0` frees that array and clears
the count 0x00BF5FBC.

`Minimap_LoadTextures` **0x005832F0** builds that table as 0xC4 = 196 cells: `FUN_004C4E10(0xC4)` gives 14 columns,
each cell 18 pixels (0x00A120B0 = 18.0f) in the texture whose width `FUN_004B6610` reports as 256. The UVs are
`u0 = (col*18 + 1)/256`, `u1 = (col+1)*18/256`, `v-high = (row+1)*18/256`, `v-low = (row*18 + 1)/256` (a one-texel
inset at the top and left), stored as UL, UR, LL, LR; Draw2d wants UL, UR, LR, LL.

The records themselves live at 0x00D395F8 (count 0x00D39444): `Minimap_WorldInit` (0x007F6730) lists AreaPOI.dbc's
rows (in-memory 0x58 bytes: importance +0x04, icons +0x08..+0x28, x/y +0x30/+0x34, ContinentID +0x3C, flags +0x40,
name +0x48, WorldStateID +0x50) whose ContinentID is the map and whose flags have `0x1`, walking the table from its last
row, then four dynamic slots (0x00D39490, stride 0x58: the corpse and guide POIs, not done).

Each frame **0x007F44A0**: a row whose WorldStateID is set and whose world state is 0 is hidden; one within 0.8 radii
(0x00A34C18) of the player is on the map, drawn as a blip only with flag `0x2`; one beyond is a ring candidate. Of the
candidates within 694.44 yards (0x00A41E00), at most three get a ring arrow: the first three in list order, then a
later one replaces the worst kept (the highest importance, of equal ones the farthest) when its importance is lower
or, equal, it is nearer. Their bearings are Math_AngleTo(player, POI) (0x00D39210..). 0x007F4B60 copies them into the
arrow records 0x00BF8088 (+0x40 bearing, +0x44 drawn indoors: flag `0x100` or a dynamic slot, +0x48 type: the
dynamic slot's index, -2 for an AreaPOI). **0x0057D860** draws them after the tracked objects and before the party
ring arrows, with the group arrow's ring and UV arithmetic: type 2 `Rotating-MinimapCorpseArrow`, -2
`Rotating-MinimapArrow`, else `Rotating-MinimapGuideArrow` (0x005832F0; Lua's SetPOIArrowTexture and the others
replace them); indoors (0x00BF5F10) only the records of +0x44.

openwow (T-0527): `app::MinimapPois` (the rows of our map, by world state each frame), `ui::minimapPoiArrows` (the
choice), `MinimapMap::draw` (the blips and the arrows). In Northshire at (-8935, -128) two ring arrows, Goldshire
(578 yards) and Stormwind City (538 yards); the abbey (64 yards) has no flag `0x2`, so no blip.

### Tracked objects (T-0492)

**0x00580380(frame, source)** draws `Interface\Minimap\ObjectIcons` for the 14 tracked-object arrays. Each
descriptor at `0x00BF80BC + i*0x10` is a count followed by a pointer to 0x28-byte records; a record is drawn when
its byte at +0x18 equals `source` (called twice, with 0 and 1), with x/y at +8/+0xC. Its quad is the party blip quad
and its UVs come from `0x00BF7A08 + i*0x20`, i.e. ObjectIcons cell **i + 2** of the 16-cell table at 0x00BF79C8.
That table is an **8x2** grid (`u = (cell & 7) * 0.125` from 0x009E8CB8, `v = (cell >> 3) * 0.5` from 0x009E2EC4),
unlike the party atlas's 8x4 grid (v step 0.25 from 0x009E8CE4); both are built by 0x005832F0. The source-0 records
are white; source-1 records are tinted 0xB0B0B0FF. **0x00580720** is a separate pass for the
eight vehicle-icon arrays (0x00BEBA04.., rotated quads), not tracked objects.


**What fills them (T-0527)**: `CGMinimapFrame_Draw` runs the visitor **0x0057F7F0** over the objects we see; it files
each kept object under ObjectIcons cell ESI (array 0x00BF8098 + cell * 0x10; disassembly 0x0057F8CC..0x0057FABC):
- game objects (type 0x21): the tracking menu's GO mode (0x0070F850, 0x00BEBA64 type 2) -> 8; the quest giver
  status +0x90: 10 -> 10, 8 -> 9, 7 -> 11, 2 and 4 -> 9 and 11 only with the "low level quests" tracking (type 3);
  else TrackResources (0x006DCA90) -> 8: a fishing hole or a usable object (0x007112A0) whose lock (the type's lock
  data field, table 0x00A36F34 property 4; Lock.dbc) has a skill key whose index's bit PLAYER_TRACK_RESOURCES has;
- units and players (a party or raid member left to the party blips): charmed or summoned by us -> 15; dead, unless
  the template's type flags have 0x80 (0x00715E30) -> none; the menu's NPC mode (0x0071ACF0, type 1, npc flags) -> 8;
  the quest giver status as above; +0x94 -> 13; else TrackCreatures (0x006DCA00: not BYTES_1 byte 2 0x4; dynamic
  flag 0x2, a stealthed unit with PLAYER_FIELD_BYTES 0x2, or the creature type's bit in PLAYER_TRACK_CREATURES): a
  player we can attack -> 2, else 4 on our side or 3 (race -> FactionTemplate group, 0x006D6E90); a creature by its
  reaction to us: 4+ -> 7, 2-3 -> 6, else 5.
The record's source byte (dimmed 0xB0) is set for an object in another transport or indoor group (0x0077F160).
openwow: `app::trackedMinimapBlips` with `ui::GameWorld::trackingSelection()` / `app::TrackingState`. The tracking
menu's three static modes are wired: type 1 marks NPCs whose `UNIT_NPC_FLAGS` match the selected record and files
them under cell 8 (0x0071ACF0, ESI=8), type 2 marks game objects whose type matches, and type 3 marks low-level quest
givers (quest giver status 2/4). Not done: the +0x94 units (cell 13), the dimmed source 1 / indoor-group split, the
vehicles the draw adds itself, and some per-cell draw details. Checked against the original: Owbot with Track Beasts
in Northshire, the same tracked dots.

**T-0531 live parity (2026-11-30):** Owgrpa (openwow account, human in Northshire Valley) in both clients: the
dropdown is the same 13 rows in the same order with the same textures (Repair first, Low Level Quests last), and
`SetTracking(1)` selects Repair in both. The original's `0x00BF80BC + 6*0x10` array (ObjectIcons cell 8) held three
records with GUIDs `f13000004e000dae`, `f1300004bd000dad`, `f1300000be000dac`; our visitor produced the same three
GUIDs. A premature first dump, while `GetZoneText()` was still empty, showed 12 rows: `FUN_0057E980` had read the
player descriptor's race byte (+0x45) before it was initialised. No race-mask rule change was needed.

**The dynamic POI slots**: slot 0 the quest log's selected quest (0x007F4930), slot 1 SMSG_GOSSIP_POI (0x007F4870,
8 minutes), slot 2 our corpse (0x007F4990, "CORPSE_RED", POIIcons 8, importance -1, flag 0x2; its ring arrow comes at
any distance), slot 3 the spirit healer (0x007F4A00). The corpse slot is set from MSG_CORPSE_QUERY's answer when it
is on our map (0x00523DB0); 0x00524A30 (world entry and every ghost change) empties it and, for a ghost, sends the
query. openwow: `minimapDynamicPois` (slots 2 and 3), `Session::askWhereOurCorpseIs`; checked: Owcastbar's corpse
tombstone where the original draws it. Slots 0 and 1 not done.
### Sizes and party sources, corrected (T-0516)

- **One unit.** The constructor 0x0057DCA0 scales every size by `g_ddcHeight * 0x00A0B634` (5/3); on the 140-unit
  Minimap (of 768) that is 9.143 map squares (`ui::kMinimapUnit`). The blip quad corners 0x00BF7FC8 are +/-
  0x00BEBA58 = half of 0x00A11F94 (0.0125) units: the class, POI and tracked blips are **0.114** of the square, and
  the hover test 0x0057C720 uses the same half-size. The ring arrow's quad (0x00BEBA48) is 0.045 units (**0.411**)
  and its ring 0.8 * 0x00BEBA44 (0.055) units (**0.402**). T-0425/T-0493 had read 0.0375 as a fraction of the square
  (blips a third of the size, ring at 0.132 beside the player arrow). Measured in the original (Owshield, zoom 3,
  1920x1200, UI scale 0.9): the ring arrow's centre 79.1 px from the map's on a 196.9 px square (0.402); the class
  blip, the ring arrow and their look match ours side by side (`.re-cache/T-0516/mm-grid2.png`).
- **Where a member is** (0x007F3F40): with its unit object (a Player: T-0425 had kept only Unit objects), the
  object's position and class byte (UNIT_FIELD_BYTES_0 byte 1); without it, the group record SMSG_PARTY_MEMBER_STATS
  fills (FUN_00572420(index) for the party): only when its zone's AreaTable continent is our map, status 0x1 is set
  and 0x20 clear; the position is the record's i16 x/y, the class from the name cache (+0x148). Members of a vehicle
  we are in are skipped (not done). Ours: `app::partyMinimapBlips`; the raid records (0x00BF8398) are not built.
- The original also draws two blue crest arrows on the ring that keep their bearings when the player moves 140
  yards: not party members (the POI/guide arrows of 0x0057D860?), T-0527.

### Party/raid ring arrows (T-0493)

- `Minimap_FillPartyRaidRecord` **0x007F3F40** fills each 0x50-byte member record: `+0x38` outside flag, `+0x3C`
  inside flag, `+0x40/+0x44` the member's x/y, `+0x48` `Math_AngleTo(player, member)` (0x004F5130) and `+0x4C`
  the icon. It sets the outside flag when `dist / radius > 0.8` (0x00A34C18). `CGMinimapFrame_Draw` then skips the
  class blip when `+0x3C` is clear (0x00582E93) and draws the ring arrow when `+0x38` is set (0x00580B40 for the
  8 party records at 0x00BF8208, 0x00580EC0 for the 40 raid records at 0x00BF8398, both stride 0x50).
- Both arrow passes use the GroupArrow texture at 0x00BEBA20 (`Interface\Minimap\Rotating-MinimapGroupArrow`,
  string at 0x00A120B3). Their centre is `scale * (camera * 0.5 + ringOffset)`, where `ringOffset` is
  `(-0.8 * R * sin(angle), +0.8 * R * cos(angle))` with `R = 0x00BEBA44 = (g_ddcHeight/3) * 0.055`
  (0x00A11F84 = -0.8, 0x00A11C4C = 0.8). The party function reads the camera through vtable `+0x28` twice
  (0x00580B83), while the raid (0x00580F34) and POI (0x0057D9B3) passes use `+0x28`/`+0x2C`; we do not model the
  absolute camera term, only the offset relative to the map square, which is already centred on the player.
- The quad corners at 0x00BF8028 are four triples `(-h,-h,0)`, `(h,-h,0)`, `(-h,h,0)`, `(h,h,0)` with
  `h = 0x00BEBA48 = (g_ddcHeight/3) * 0.045/2`; `h` is also half the arrow's 0x00A11F8C (0.045) size. Relative to the
  class blip's 0x00A11F94 (0.0125) size this makes the ring radius 0.132 and the arrow 0.135 of our map square.
- UVs use `a = angle - 0x00ACEC64` (2.3561945 = 3pi/4), with `s=sin(a)`, `c=cos(a)`. The client writes four pairs in
  quad-corner order `(-,-)`, `(+,-)`, `(-,+)`, `(+,+)`: `(s+.5,.5-c)`, `(.5-c,.5-s)`, `(c+.5,s+.5)`,
  `(.5-s,c+.5)`. Draw2d's UL,UR,LR,LL order is the client's third, fourth, second and first pair. `0x0057D860`
  (corpse/guide POI arrows, records at 0x00BF8090 stride 0x4C, type at `+0x48`: 2 corpse, -2 rotating arrow, else
  guide) uses the same ring and UV arithmetic; it remains unimplemented.
- Ours: `minimapRingArrowPosition` and `minimapRingArrowUv` in `ow::ui::minimap`, exercised by hand-derived doctests.
  `MinimapMap::paint` draws the group texture after the class blips. Geometry/UVs are binary-derived only: no live
  original-client comparison was made for this slice.

### Mouse-over tooltips (T-0494)

`CGMinimapFrame_OnMouseOver` **0x0057C720** is vtable +0x7C, one combined mouse-over/tooltip routine, not a
separate helper. `0x0048F950` runs first: on a fresh move (squared distance from the frame's last mouse position
at +0x4A/+0x4B at least 0x00AC1264 = 0.0001) it calls vtable +0xB8, then `CSimpleFrame_IsPointOn` decides whether
the mouse is on the frame. `0x00489230` copies the viewport from frame+0x44/+0x48 into the local offsets; the
mouse at frame+0x24/+0x28 is then compared directly against blip x/y in those same view units (ours maps them
to 0..1 of the map square).

- The 0x40-byte static POIs at 0x00BF5FC0 (count 0x00BF5FBC, x/y +0x34/+0x38) and the 23 arrays of 0x28-byte
  class-blip records at 0x00BF80A0 (counts at 0x00BF809C + i*0x10, x/y +8/+0xC, guid +0/+4) use an axis-aligned
  square: `x-H < mouseX <= x+H && y-H < mouseY <= y+H`, H = 0x00BEBA58. The constructor 0x0057DCA0 derives H
  from 0x00A11F94 (0.0125) and the drawn blip's half-size 0x00BEBA50 from 0x00A11F90 (0.0375), both times
  0.6 (DDC height at 768 UI units) * 0x00A0B634 (0.4166667) * 0.5: **the hit box is one third of the drawn quad
  per axis**, not its full size. Other masks: 0x00BEBA78 for the 0x00BF8090 records (stride 0x4C), 0x00BEBA7C
  for five arrays around 0x00BF8210, 0x00BEBA80/84 for 40 arrays at 0x00BF83A0; those use
  `abs(mouse - position) < scale * 0x005` (0x009E3000) instead.
- Every hit ORs a bit into 0x00BEBA74/78/7C/80/84 and 0x00BEB9A8: there is no closest-blip selection, and one
  0x1000-byte string accumulates **every** hovered name. The sequence is hide (0x0048F620), SetOwner
  (**0x0061EA00**, anchor 8 = ANCHOR_CURSOR from the table at 0x0061EB40), one **0x006201C0** AddLine per name
  (gold 0x00AD2D2C = 0xFFFFD200), then 0x0048F660/show. Class-blip names come from `ObjectManager_FindByGuid`
  (lo, hi, 1, ".\\MinimapFrame.cpp", 0x25C) with a 0x0067D770 name-cache fallback; record flags +0x18..+0x1A
  add `|cffb0b0b0` for dimmed members and optional localized `<...>` lines. No hit skips the tooltip entirely.

Ours: `ow::ui::minimapBlipAt` applies the same square at one third of our drawn blip size to the vectors
`MinimapMap` draws, skipping members drawn as ring arrows; `MinimapBlip::name` carries the party packet's name
(the client reads it from the blip's guid). `GameUi::updateMinimapTooltip` maps the mouse into the frame's
bottom-anchored map square (the geometry `paint` uses) and drives GameTooltip at ANCHOR_CURSOR. Only the first
hit is shown, and POIs/tracked blips have no names in our vectors yet. Hand-derived doctests in
`tests/ui_minimap_test.cpp`; no live original-client comparison for this slice.

## Not done yet

Feeding the POI/tracked blip vectors from the client's records and tracking arrays (the Lua tracking state), the
vehicle icons (0x00580720), corpse/guide ring arrows (0x0057D860) and pings. The indoor WMO maps (0x00581740,
the 252 other tile slots) and the `MinimapCompassTexture` are not drawn either. Ours loads a tile's texture
synchronously when the block moves (IconCache-style), a brief hitch at a tile border. The mouse-over shows one
name, not every simultaneously hovered blip, and has no tooltip lines for POIs or tracked objects.

## Ours (T-0340)

`ow::ui::minimap` (md5translate, radius, block, quads, tint; tests/ui_minimap_test.cpp), `ow::app::MinimapMap`
(four Draw2d images replaced as the block moves, Draw2d::replaceImage; masked quads, Draw2d::maskedImage), drawn
from the DrawList item the Minimap frame gets after its BACKGROUND layer. Checked against the original at
Northshire (Owshield, 1920x1200, zoom 3): same tiles, placement and mask; colour within ~10% (each client's own
light).

### The arrow (T-0424)

`ow::ui::minimapArrowUv` turns the texture's four UVs as 0x00483120 does; `MinimapView::facing` carries the
player's orientation from `PlayerController::orientation()` and `MinimapMap::paint` draws the texture at the frame
centre (40 UI units, offset 1.449) after the tiles, tinted by the item's alpha. `GameUi` reads the
`minimapPlayerTexture` CVar and keeps the client's default when it is unset. Compared at 1920x1200 in Redridge
(Owtwo, facing 3.14, zoom 3): the down arrow sits over the map centre in both clients. Captures stay outside git.

### Party blips (T-0425, first slice)

`ow::ui::minimapPartyBlipIcon`, `minimapBlipUv` and `minimapBlipPosition` hold the atlas/placement arithmetic
(tests/ui_minimap_test.cpp). `main.cpp` fills `MinimapView::blips` from the session's online party members, skipping
the local player; the class byte comes from `UNIT_FIELD_BYTES_0` byte 1 (0x0017). `MinimapMap::paint` draws the
cell UVs from `Interface\Minimap\PartyRaidBlips` after the tiles and before the arrow, clipped to the map square.
Only outdoor positions are used: the client transforms indoor coordinates at C44Matrix_TransformPointRowVector @ 0x004C2300, which we do not do yet.

### POI and tracked blips (T-0492, draw paths)

`ow::ui::minimapPoiBlipUv` and `minimapTrackedBlipUv` hold the two atlas rules (tests/ui_minimap_test.cpp). Their
same placement helper `minimapBlipPosition` and one Draw2d quad helper serve all three passes; `MinimapMap::paint`
draws POIIcons before the party blips, then ObjectIcons after them, then the arrow. `MinimapView::pois` and
`trackedBlips` carry the records (brightness 0xB0/0xFF for a tracked source-1 blip); `main.cpp` fills them each frame
from `MinimapPois::update` (T-0527) and `trackedMinimapBlips` (T-0531).

### rotateMinimap (T-0426)

`GameUi` reads the `rotateMinimap` CVar at paint time and passes it to `MinimapMap::paint`, which turns every tile
quad about the map square's centre with `ow::ui::minimapRotatePoint` while keeping the tile's and mask's texture
coordinates at their unrotated corner (orig: 0x0057D5F0). The blip and ring-arrow passes turn the same way; the ring
pass uses `angle - facing` as the client's does (0x00580AE0), and the arrow's UV angle becomes 0 (0x0057BCC0).
T-0494's mouse-over hit test applies the same turn, so the tooltip follows the blip that was drawn.
`Draw2d::maskedImage` gained a four-corner overload so a turned quad keeps its own mask coordinates. Doctests cover
the rotation, its inverse, the ring-arrow identity and the rotated hover; no live original-client comparison was
made for this slice.
Neither the compass texture nor indoor tile selection has a host data feed yet.

## Indoors (T-0528)

`Minimap_PlaceTiles` (0x007F5BA0) checks the player's map-entity link (+0xB8). `CMapEntity_GetWmoAreaRows` 0x0077F1B0
-> 0x007A1640 hands back two WMOAreaTable rows (WmoAreaTable_FindRow 0x00990560 with MOHD's WMO id, the placement's
nameSet and the group's MOGP id, then group -1); the call at 0x007F5CC2 pushes the group's row slot before the WMO's
own (T-0650 corrected this paragraph, which had the two rows the other way round). Indoors when the WMO's **own** row
has 0x1 or 0x18 (0x18 is also kept in 0x00D39450) or the linked group is interior (MOGP 0x8 clear, 0x007A1480),
unless the **group's** row has 0x20. Stormwind (WMO 61): its own row has 0x10, so the whole city, exterior groups
included, is indoors except the Valley of Heroes (group 2539's row 0x20); no other WMO's own row has 0x18 (5164 has
0x9, 5612 and 5686 0x1). Indoors (0x00D39434; a change fires MINIMAP_UPDATE_ZOOM, 0xA9) GetZoom/SetZoom use minimapInsideZoom
(0x00AF4E50; 0x007F3B40 / 0x007F3AE0) and its radius (0x00A41E1C: 150, 120, 90, 60, 40, 25 yards).

The tiles: the query box is the radius's square holding the player (floor(p / r) * r), z from the player down half a
radius, grown by r on every side (0x0070BD70), into model space (0x007F9430), its top then the player's group's max z
(0x007B00A0). From that group, 0x007AFC70 walks the portals whose vertices are not all beyond one side of the box
(outcodes 0x007AE1F0), into groups without MOGP 0x80 (and not group id 0x59E7/0x59E8; at most minimapPortalMax = 99
deep), keeping those whose flags & 0x48 equal the start group's & 0x40 and whose box meets the query box in x/y
(0x007AE2B0). Each kept group's MOGP box gives its tiles (0x007AF8D0): ceil(extent / 128) per axis, each
clamp(1 << ceil(log2(extent / 128 * 256)), 32, 256) pixels at 0.5 yards a pixel from the box's minimum, the outer edges
pushed out a yard; up to 256 kept in the slots at 0x00BEBB10 (stride 0xA4: +0x70 x0, y0, z, x1, y1, z, +0x8C order,
+0x90 texture, +0x94 flags, +0x98 col, row, +0xA0 group). The texture is md5translate's
"<WMO path from WMO\ without .wmo>_<group:03>_<col:02>_<row:02>.blp" (0x007F5070, format 0x00AF4E60).

**The whole-WMO map (0x18, T-0650).** 0x007A17E0 keeps 0x00D39450 only when the start group has MOGP 0x8 or 0x40;
0x007B00A0 then calls 0x007AFE70 instead of the portal walk: `CMapObj_GroupMinimapTiles` over the root box (CMapObj
+0x1A8, MOHD's bbox) with group index +0x16C, the MOGI count (`CMapObj_ReadRootChunks` 0x007D7470: MOGI size / 32).
Stormwind has 286 groups and md5translate 81 tiles `Stormwind_286_xx_yy`: MOHD's box is 1058 x 1060 yards, 9 x 9
tiles of 128 yards. Without the flag the walk keeps, from an interior start group, the groups whose flags & 0x48
equal its & 0x40, and from an exterior one (indoors by its own row's 0x1) the groups with MOGP 0x8 (0x007AFC70's
mask 8 or 0x48, chosen by the interior flag 0x0077F130 passes).

The draw: 0x00581290 renders the tiles into the 256x256 "MinimapRenderTarget" (0x005831C0; cleared to black at the
frame's alpha, 0x00581CD0) over +/-1.5 radii about the cell's centre, sorted by +0x8C (group centre z less the
player's; the player's own group FLT_MAX, last), each a quad (x0,y0)..(x1,y1) with half-texel-inset UVs (u along
x, v from 1 at y0 to 0 at y1; 0x0057E7F0), through 0x00BF5F38 = (sin, cos; -cos, sin) of the WMO's yaw on the model
offset (not the WMO's own rotation). 0x00581740 then draws the target through the mask with the texture matrix
translate (0, 1), scale (1, -1), the player's offset ((V / r) / 3 + 0.5, 0x00ACECFC), a third, and rotateMinimap's
turn: V.x to the right and V.y up, one radius to the square's edge, untinted. The ring arrows draw indoors only for
the records of +0x44 (flag 0x100, the corpse and guide slots).

Verified (Owbot in Northshire Abbey's Main Hall, -8895 -175, inside zoom 3): the original's slots (OWPEEK) hold groups
0, 1, 2, 3, 7, 8, 9, 11, 12, 13 with the same model-space corners ours computes, and our minimap shows the same
picture side by side. openwow: `world::wmoMinimapTiles` (wmo_minimap.cpp), `WmoRenderer::indoorMinimap`,
`MinimapMap::paintIndoorTiles`, `app::minimapIndoorRule` (minimap_indoor.cpp). Verified side by side in Stormwind
(T-0650): the Trade District (-8804.198 622.448 94.894, the whole-WMO map) and the keep (-8417.944 334.134 123.191,
interior) match the original. Not done: the group-id stop, and the link walk's skip of an exterior group of a WMO
whose CMapObj +0xC has 0x400 (0x007A1640, 0x007A1480; ours takes the highest link).

**The outdoor tiles' texture coordinates (T-0650).** Each quad shows its tile from uvMin at its min corner to uvMax
at its max (`ui::minimapQuadCorners`). From T-0426 to T-0650 ours interpolated with the corner's fraction of the whole
view instead, so a quad that did not span the view showed a stretched, shifted part of its tile: seams at every tile
edge. Below the cathedral (-8483.5 860 59.457, ADT tiles in both) ours and the original now show the same picture;
the original's tint there is warmer (per channel about 1.08, 0.92, 0.81 of ours), a light difference, not the tiles.
