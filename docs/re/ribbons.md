# M2 ribbons (original client)

Status: **partially reverse-engineered (T-0107, 2026-11-26)** from `RibbonEmitter.cpp` / `M2Model.cpp`.
File layout: `docs/formats/m2.md` ("M2Ribbon", header `0x120`, stride `0xB0`, 1502 records in this client, parsed
by T-0055). The native side has no ribbon drawing yet; this page records the client addresses so the
simulation can be added without guessing.

## Call flow

| Address | Function | Evidence / behaviour |
|---|---|---|
| `0x00820F40` | `CM2Scene_DrawElements` ribbon case | asserts `Ribbon: model=%s index=%d` (`0x00A454E8`). Reads `M2Model` ribbon array at `+0x124` with stride `0xB0`, and from the record's `textures` M2Array at `+0x20` takes the **first u16 texture index**; the scene element's texture becomes `element+0x74 + index*4`. Then sets GX batch state and calls `FUN_00980B70(model+0x174)`. |
| `0x00828A00` | `CM2Model_RegisterLights` (also ribbon animation) | For each ribbon record (`model+0x120` count, `+0x124` records, `+0x700` runtime emitters, `0x50` stride), samples colour (`0x0097FB60`), alpha (`0x0097FBA0`, scaled by model alpha at `+0x198`), height above (`0x0097F610`), height below (`0x0097F620`) and texture slot (`0x0097F5F0`) tracks; builds the bone-space 4x4 at `FUN_004C1B30` / `C44Matrix_MultiplyRight` and calls `FUN_0097F570` then `CRibbonEmitter_Update` (`0x00980090`, dt in `ECX`, a record flag in `EDX`) **only if model `+0x10` bit `0x8000` is set**. |
| `0x009808A0` | `CRibbonEmitter_Setup` | Called by `CM2Model_InitParticleEmitters` (`0x00832EA0`). Edge count = `round(edgeLifetime * ceil(edgesPerSecond))` (`FUN_0088CF60` then `ROUND(.. + 1.0)` at `0x009E1130`); allocates the ring's index buffer (`[0x4C]` bytes, `[0x50]` u16 indices `i % (2*count)`) and the `0x30`-byte-per-edge vertex buffer (`[0x40]`, capacity `[0x3C]`). Stores `1/lifetime` at `[0x58]`, `1/rate` at `[0x64]`, `1/tileStep` at `[0x68]`, `ceil(rate)` at `[0x10C]`, lifetime at `[0x110]`, gravity at `[0x17C]`. |
| `0x0097F510` | `CRibbonEmitter_SetTile` | Divides the animated texture slot by the sheet's columns/rows (`[0x15C]`, `[0x170]`) and writes the edge's x interval `[0x70]`/`[0x78]` and y interval `[0x6C]`/`[0x74]`. |
| `0x00980090` | `CRibbonEmitter_Update` | Edge ring: `tail [0x14]`, `head [0x18]`, capacity `[0x8]`, age array `[0xC]`. Unless runtime flag `0x10` is set and `ceil(rate) > 0`, the step becomes `1/ceil(rate)` (clamped to `[0, lifetime]`); the tail advances past edges whose `age + step > lifetime`. Each live edge ages by the step, its two z coordinates gain `age * gravity * step` (gravity `[0x17C]`), and its x/y are written from the current tile interval. New edges are written by `0x0097FEF0` when the visibility/flag condition holds. |
| `0x0097F700` | `CRibbonEmitter_BuildEdgeVertices` | From the current bone point `[0x20..0x28]`, previous point `[0x164..0x16C]`, the extruded height vectors `[0x7C..0x90]` and sampled heights `[0x174]`/`[0x178]`, builds two edge endpoints (the strip's top and bottom) at `[0xC4..0xF0]`. |
| `0x0097FEF0` | `CRibbonEmitter_WriteEdge` | Writes one interpolated `0x30`-byte edge (two 3D endpoints, each with a packed colour) to the ring's tail, stores its age in `[0xC]` and advances the tail modulo capacity. |
| `0x00980B70` | `CRibbonEmitter_Draw` | Uploads the `0x18`-stride GX vertex buffer from `[0x40]` (`[0x3C]` vertices) and the u16 index list from `[0x50]` around the ring, then for each material/texture pair in `[0x11C]` (`[0x118]` pairs, 8 bytes each) sets blend/cull/depth state, binds the texture (`[0x12C + texIndex*4]`) and draws indexed triangles. Returns without drawing when `[0x118] == 0` or head == tail. |
| `0x009810E0`, `0x00980B50`, `0x00980590` | `CRibbonEmitter` teardown | Frees the two edge arrays and the material/texture state by refcount; the runtime emitters live at `0x00DCE8D0`. |
| `0x009812B0` | CRibbonEmitter cleanup | Releases the two arrays using the `.PAVCRibbonEmitter@@` string (`0x00B2D6C4`) and deletes the object. |

## Ring buffer and edge shape

- Each edge is `0x30` bytes. `FUN_00980090` writes the first endpoint's x/y at offset `0` / `4`, z at `8`,
  a colour at `0xC`; the second endpoint's z at `0x20`, colour at `0x24`, x/y at `0x28` / `0x2C`
  (the Ghidra decompile presents the fields in memory order, not struct order). `FUN_0097FEF0` writes the
  endpoints' x/y/z at `0..8` and `0x10..0x18`, and their age at `[0xC] + tail*4`.
- `CRibbonEmitter_Draw` uploads contiguous vertices and a ring-wrapped index list rather than copying the
  edges: drawing is a triangle strip over the two endpoints of consecutive edges.
- The ribbon's material/texture pairs and blend mode come from the M2Ribbon's `materials` (`+0x1C`) and
  `textures` (`+0x14`) arrays; `CM2Scene_DrawElements` picks the first texture's global slot.

## Not decoded yet

- The exact insertion condition at `0x00980090` (runtime flags `0x1 | 0x4 | 0x8` and the animated record flag),
  including the interpolated edges it writes before the current one.
- The meaning of model `+0x10` bit `0x8000` (which gates ribbon animation), and the `0x10` runtime edge-rate flag.
- Texture-sheet interpolation (`[0x5C]`, `[0x60]`, `[0x64]`, `[0x68]`) beyond the tile interval;
  per-material GX state bits; model-space vs world-space edge transforms in `FUN_0097F700`.

No original/client screenshot comparison has been made for ribbons; the table above is static decompilation
only. The native implementation follows the unambiguous parts (ring, edge lifetime, gravity, extrusion,
colour/alpha, first texture, visibility) and documents the rest as approximations in code.
