# M2 ribbons (original client)

Status: **reverse-engineered and reimplemented (T-0107 table, T-0556 algorithm and draw, 2026-12-08)** from
`RibbonEmitter.cpp` / `M2Model.cpp`. File layout: `docs/formats/m2.md` ("M2Ribbon", header `0x120`, stride `0xB0`,
1502 records in this client). Native code: `ow::world::RibbonEmitterState` / `RibbonSystem`
(`src/world/{include/ow/world/ribbons.hpp,src/ribbons.cpp}`), fed by `M2Renderer` like the particles.

## Call flow

| Address | Function | Behaviour |
|---|---|---|
| `0x00832EA0` | `CM2Model_InitParticleEmitters` | Per ribbon record: `CRibbonEmitter_Setup(rate +0x74, lifetime +0x78, colour white, rect (0,0,1,1), rows +0x80, cols +0x82)`, then `0x0097F630(gravity)`. |
| `0x009808A0` | `CRibbonEmitter_Setup` | Lifetime floored at 0.25 s (`0x00AA2D0C`), rate `ceil()`ed. Capacity = `ROUND(ceil(lifetime * ceil(rate)) + 2.0)` (the FADD at `0x009808E7` loads `0x00A4040C` = 2.0). Builds `4 * capacity` u16 indices `i % (2 * capacity)`, so a strip can start at any edge and wrap. The track defaults are heights 10.0 (`0x009E30CC`), white, texture slot 0. |
| `0x00828A00` | `CM2Model_RegisterLights`, ribbon loop | For each ribbon: samples colour (`0x0097FB60`), alpha (`0x0097FBA0`, times the model alpha `+0x198`), height above (`0x0097F610`) and below (`0x0097F620`), texture slot (`0x0097F5F0`); visibility via `0x0097F570`; poses at bone × scene matrix (`0x0097F940`). It calls `CRibbonEmitter_Update` only when model `+0x10` bit `0x8000` is set (the model has a world frame, `CM2Model_SetLocalTransform`). A track is only re-sampled when it has more than one key, or one key past model `+0x90`. |
| `0x0097F570` | `CRibbonEmitter_SetVisible` | Sets runtime bit 4 when visible. When hidden it clears bit 1 (posed), so the next pose restarts the strip instead of drawing a streak from the old position. |
| `0x0097F5F0` → `0x0097F510` | `CRibbonEmitter_SetTextureSlot` → `CRibbonEmitter_SetTile` | column = slot % cols, row = slot / cols. u interval = `[col/cols, (col+1)/cols]`, v interval = `[row/rows, (row+1)/rows]`. Every ribbon in the data has a 1×1 sheet. |
| `0x0097F630` | `CRibbonEmitter_SetGravity` | `[0x17C] = gravity`. |
| `0x0097F940` | `CRibbonEmitter_Pose` | Runs only with runtime flags 4 and 8. Rows of the row-vector matrix: Y = height direction (not normalised), Z = tangent axis, row 3 + offset = attachment point. On the first pose (flag 1 clear) prev = cur = this pose, the fractional edge count is zeroed and flag 1 is set; afterwards prev ← cur, cur ← this pose. If the frame pointer (model `+0x174`) is non-null, the matrix is first multiplied by its rigid inverse (`0x004C2FC0`), and the draw puts the frame back. No writer of `+0x174` was found, so the native side keeps world space. |
| `0x00980090` | `CRibbonEmitter_Update(dt in ECX, EDX = "skip writing")` | See "Update" below. |
| `0x0097F700` | `CRibbonEmitter_BuildEdgeVertices` | endpoints = point ∓ up · height (below at `[0xC4]`/`[0xD0]`, above at `[0xDC]`/`[0xE8]`). Tangents T0 = prevAxis · d and T1 = curAxis · d, with d = \|prev − cur\|. |
| `0x0097FEF0` | `CRibbonEmitter_WriteEdge(age, weight w, advance)` | Each endpoint is `p(w) = (prev + T0·w)·(1−w) + (cur − T1·(1−w))·w` (a cubic between the two poses). The age goes to `[0xC] + tail*4`, and the tail advances modulo capacity when asked. |
| `0x00980B70` | `CRibbonEmitter_Draw` | See "Draw" below. |
| `0x009810E0`, `0x00980B50`, `0x00980590` | teardown | Frees the edge arrays and material state by refcount; the runtime emitters live at `0x00DCE8D0`. |
| `0x009812B0` | `CRibbonEmitter_Destroy` | RTTI `.PAVCRibbonEmitter@@` (`0x00B2D6C4`). |

## Edge ring

The ring buffer `[0x40]` **is** the GX vertex buffer. An edge is two `0x18`-byte vertices: position (12 bytes),
D3DCOLOR (BGRA), uv. Vertex 0 is the endpoint below the attachment and vertex 1 the one above. Edges `head`
(`[0x18]`) .. `tail` (`[0x14]`) are live. The tail slot itself always holds the current position and is drawn
without being advanced, so the strip reaches the attachment.

Colour bytes are `trunc(x * 255 + 0.5)` (the FPU control word is OR-ed with `0xC00`, and `kHalf` at
`0x009E2EC4` = 0.5).

## Update (`0x00980090`)

1. **Step.** While runtime flag `0x10` is clear (the first update after the setup), step = `1/ceil(rate) + 1e-4`
   (`0x009E8CD0`); afterwards step = dt (model `+0x8C` tick delta × 0.001). The step is clamped to `[0, lifetime]`.
2. **Expire.** The head advances while `!(age[head] + step <= lifetime)`.
3. **Write.** Edges are written only when EDX is 0 and flags 4 (visible), 8 (enabled) and 1 (posed) are all set.
   - owed = step · ceil(rate) + frac (`[0x1C]`).
   - If owed ≥ 1, write `floor(owed − 1) + 1` interpolated edges, oldest first. Edge k (1-based) has weight
     `w = (k − frac) / (owed − frac)` and age `−w · step`, and each one advances the tail.
   - Then frac = owed − floor(owed), and `WriteEdge(age 0, w 1, no advance)` writes the current position at the
     tail with uv `(u0, v0)` / `(u0, v1)` and the current colour.
4. **Age.** Every live edge before the tail gets `z += (2·age + step) · gravity · step` (the 2.0 is `0x00A4040C`,
   loaded at `0x0098033B`), then `age += step` and `u = age · tileW / lifetime + u0`. The same loop also builds a
   bounding box `[0xF4..0x108]`; the native side doesn't cull ribbons by it.
5. **Flags.** At the end, `flags = (flags & ~0x20) | 0x10`.

Runtime flags: 1 posed, 4 visible, 8 enabled, 0x10 stepped once, 0x20 dirty (initially `0xE`).

## Draw (`0x00980B70`, called from `CM2Scene_DrawElements` `0x00820F40`)

- It returns without drawing when there are no material pairs or head == tail.
- Otherwise it draws a triangle strip of `((tail − head) mod capacity) · 2 + 2` indices starting at `head · 2`.
- The pair loop runs over the ribbon's **texture** count (`[0x118]`), using material i for texture i.
- Material flags become draw bits: lit = !(f&1), fogged = !(f&2), depth test = !(f&8), depth write = !(f&0x10),
  cull = !(f&4).
- The bits set GX states 0xD (test), 0xF (write), 0x11 (cull) and 6 (blend). The blend goes through the table at
  `0x00A45570` = {0,1,2,10,3,4,5}.

Data survey (`owtool m2 scan '*'`):
- 1502 ribbons, every one with 1 texture, 1 material and a 1×1 sheet.
- Material flags/blend: 0x17/4 987, 0x15/4 312, 0x17/2 114, 0x16/4 48, 0x17/6 12, 0x1f/2 8, 0x1f/4 8, 0x14/4 5,
  0x13/4 4, 0x14/2 4.
- So every ribbon is two-sided with no depth write, 16 have no depth test, 57 are lit, and 12 use mod2x.

## Native differences (deliberate)

- **Coordinates.** Edges are kept relative to the instance's first position (for float precision) rather than in
  absolute world coordinates. The model `+0x174` frame is not applied, because its writer is unknown.
- **Lighting.** It is not applied to the 57 lit ribbons: the vertices carry no normal.
- **Culling.** Not applied; every ribbon in the data is two-sided.
- **mod2x.** The 12 mod2x ribbons are drawn alpha-blended, as for M2 batches; blend modes 3/4 are additive.
- **Shaders.** Ribbons use the particle shaders, with a push-constant flag that turns fog off for unfogged
  materials.

## Verification

- Unit tests: `tests/ribbons_test.cpp` covers capacity, the first step, interpolation with dt, the gravity formula,
  expiry, restart after hiding, colour bytes and track defaults.
- Side-by-side check (2026-12-08): a Containment Crystal (creature 31131, display 22506,
  `Creature\QuestObjects\Creature_ScourgeCrystal02.M2`, 6 GHOST1 ribbons, additive) at (−600, −2500, 92.8) in
  the Barrens at 22:26 game time.
  - Original: `.npc add temp 31131` there, the camera 12 yd west in first person.
  - Ours: `openwow --map Kalimdor --pos -612 -2500 94.3 --yaw 0 --time 22:26 --creature 22506 --unit-at -600 -2500 92.77 0`.
  - Result: the swirls match in colour, width, texture, fade-out along the length and arc shape; only the
    animation phase differs.
  - One mismatch outside ribbons: the crystal body is dark purple in the original and white in ours (an M2
    material/texture difference).
