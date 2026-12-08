# Detail doodads (ground clutter)

The grass, flowers and pebbles near the camera aren't stored in the ADT. The client generates them
per map chunk with a seeded random generator, so every player sees the same clutter in the same places.
Reimplemented in `src/world/src/detail.cpp` (`generateDetailDoodads`, `DetailDoodadRenderer`) and
`src/core/include/ow/core/random.hpp` (`LaggedRandom`).

## When

`CMapChunk_RenderDetail` (0x7D3FE0) builds a chunk's doodads lazily, the first time the chunk's
distance (chunk +0x88) drops below `groundEffectDist` (0x00ADEEB8; CVar default `"70.0"`).
`groundEffectDensity` (0x00CD773C, range 16..256, default 16) sets how many cells get sampled.

## Random generator (0x464580 next, 0x4C1510 seed)

State is two u32: an accumulator, plus four byte cursors into the u32 table at 0x009F1700.
- Seed `s`: the accumulator is `s`. The cursors are `(s%61)*4`, `(s%59)*4`, `(s%53)*4`, and
  `((s/47*17+s)*4) & 0xFF`, packed from byte 0 upwards.
- Each step moves each cursor back by 0x1C, 0x18, 0x0C or 4 bytes. On underflow the cursor wraps
  by adding 0xF4, 0xEC, 0xD4 or 0xBC (lags of 61, 59, 53 and 47 entries).
- Each step adds `rotl(T[c1],3) ^ rotl(T[c2],2) ^ T[c0] ^ rotl(T[c3],1)` to the accumulator and
  returns the result.
- Signed float (inlined): take the 23 mantissa bits as a float `m` in [1, 2). The result is
  `2 - m` when the sign bit is set, and `m - 2` otherwise. The range is [-1, 1].

The table is data from Wow.exe, so we don't ship it. `core::loadRandomTable` reads it from the
player's own executable (the PE timestamp must be 0x4C2452FE). Without it, a stand-in table keeps
the algorithm working, but the clutter lands in different places.

## Generator (0x7D3390)

`U` = 4.1666665 (0x40855555), one of the chunk's 8×8 cells.

1. Reseed with `(globalY << 16) | globalX`, where global = tile × 16 + chunk index
   (chunk +0x34/+0x38, set in 0x7D6B30).
2. Pass 1: sample `density` cells as `x = next() & 7`, `y = next() & 7`. Repeats are allowed;
   each sample is handled separately.
3. Pass 2, for each sample `i` at (x, y), skip the cell if any of these hold:
   - the MCNK header byte `0x50 + y`, bit x, is set (the "no effect doodad" map);
   - the cell is a hole: bit `(x>>1) + (y>>1)*4`;
   - the dominant layer `(u16 at header 0x40 + 2y >> 2x) & 3` has no `MCLY.effectId`, or that
     id has no `GroundEffectTexture` row.
4. Build a 16-entry pick table. Each of the 4 doodads takes `weight[d]` slots, with the slot index
   stepping by 13 (mod 16). Unclaimed slots cycle through `doodad[n & 3]`.
5. Repeat `density` times (field 9; 0 means 8), with `j` counting the repeats:
   - `ox = f()*U/2 + U/2` (along -y) and `oy = f()*U/2 + U/2` (along -x), where `f()` is the
     signed float.
   - The doodad is `slot[(j+i) & 15]`. If it is 0, skip this repeat.
   - The cell is a fan of 4 triangles around its centre vertex. Pick the triangle
     `(oy<ox) + 2*(ox+oy>U)`. Skip if its plane normal has z < 0.4 (too steep).
   - Colour: interpolate MCCV, ×2, clamp to 255. If `GroundEffectDoodad.flags & 2` is set, use
     white instead.
   - Shadow: look up the MCSH bit at `round((ox + x*U)*1.92 - 0.5)`,
     `round((oy + y*U)*1.92 - 0.5)`. The index is linear, so x = 64 reads the next row. In
     shadow, the colour alpha is 0; otherwise it is 0xFF.
   - Position, relative to the chunk: `(-(oy + y*U), -(ox + x*U), plane height)`.
   - Then draw two more numbers: `rotation = (f()+1)*π` and `scale = f()*0.33 + 1`. These two
     draws only happen for doodads that are actually placed.
6. `CDetailDoodad_AddInstance` (0x7B31E0) groups the doodads into batches by texture.

## Drawing (DetailDoodad.cpp, `Shaders\*\DetailDoodad.bls`)

The ARB programs in the MPQs are readable text.
`CDetailDoodad_BuildVertices` (0x7B1B50) tests byte 8 of the instance's `GroundEffectDoodad` DBC row.
- With bit 0 clear, vertices are rotated about z (`cos`/`sin` of instance +0x14) and uniformly scaled.
- Every vertex takes the **terrain triangle's normal**. Lighting is
  `min(ambient + direct * sat(n·l), 1) * colour`.
- Pixel: `tex.rgb * colour * (0.7 + 0.3*shadowAlpha)`.
- Alpha is `tex.a * fade`, where fade is a linear ramp from `0.85 * groundEffectDist` to
  `groundEffectDist`. The alpha test reference is 0x80 (default at 0x00781048).
- Models live in `World\NoDXT\Detail\`. The DBC names end in `.mdl`, and the matching files are `.m2`.

### Batches (`CDetailDoodad_AddInstance` 0x7B31E0, T-0555)

Each chunk has four batches. An instance goes to the first batch that has its model's texture handle and room for
the whole model: `vertices + V < cap` and `indices + I < cap`, where V and I are the skin's vertex and index counts
(skin +4, +0xC) and `cap = min(groundEffectDensity * 64, 0x1000)` (0x007B2A80, globals 0x00D1C4D0/0x00D1C4CC).
Failing that, it takes the first batch whose texture is still 0; when all four are taken, **the instance is
dropped**. The texture handle (doodad +8) is loaded from the M2's `textures[0]` filename by the model's loaded
callback 0x007B1B10. At density 64 the cap binds: the Desolace capture filled all four batches of every chunk
with ~136 instances (about 30-vertex models), so a chunk draws about 450 of its ~510 placements.
Ours: `layoutDetailDoodads`, with `detailBatchModel` for the model inputs.

### The `flags & 1` path (`CDetailDoodad_BuildVertices` 0x7B1B50, T-0046, T-0555)

With `GroundEffectDoodad` byte 8 bit 0 set, the plain z rotation is replaced by a terrain-aligned matrix built
from the instance's triangle normal n (+0x1c) and rotation r (+0x14):

- `t = (0, n.z, -n.y) / sqrt(n.z² + n.y²)`, which is n × (1,0,0) normalised. The x term is a 0.0 constant
  (0x009E418C) times the same factor.
- `b = n × t`, and the basis rows are (b, t, n). This basis is **left-handed**.
- `CDetailDoodad_BuildTerrainMatrix` 0x7B1000 is `__stdcall` (`RET 0x14`). Its fifth argument is a constant up
  vector (0, 0, 1), so its z term `(1-c)·up.z² + c` is 1. Its result rows are `c·b + s·t`, `c·t − s·b` and `n`.
- A model vertex v lands at `(v.x·row0 + v.y·row1 + v.z·row2) · scale + position`. The lighting normal is still
  the triangle's.
- On flat ground this is the plain rotation mirrored in x: `(−c·x + s·y, s·x + c·y, z)`. Detail doodads draw
  without culling, so the mirror shows only as handedness.

**Cache.** BuildVertices runs once per batch, and at its start it clears a cache of four matrices. The
`tri` argument is `(cellX + cellY·8)·4 + t`, where t is the cell's triangle (0 left, 1 top, 2 bottom, 3 right).
`tri & 0xfc` is the cell key: when an aligned instance has a different cell, all four slots are cleared. Slot
`tri & 3` is built on a miss and then **reused**, together with the rotation of the instance that filled it, by
every later aligned instance on that triangle until the cell key changes. Unaligned instances leave the cache
alone. So most aligned doodads on one triangle of a batch share one orientation; only their scale differs.

Ours: `detailTerrainMatrix` builds the matrix and `layoutDetailDoodads` simulates the cache. They run once per
chunk, and each instance carries its 3×3 transform (scale included) to `detail.vert`.

**Verification (T-0555).** `OW_TRACE_DETAIL=1` (see docs/re/hook.md, group `detail`), stock Wow.exe, Owbot
teleported to Desolace, density 64. The capture had 5247 AddInstance calls, 44 batch builds and 40
BuildTerrainMatrix calls:
- All 40 output matrices matched `detailTerrainMatrix` within 7e-8, and their bases within 3e-8.
- Three chunks are embedded in `tests/detail_test.cpp`: 27_33 (13,1), 27_32 (13,15) and 27_33 (12,2). Their
  batch counts and per-batch miss rotation sequences match `layoutDetailDoodads` exactly.

Flagged rows: 367–369 and 590–594 (`DslBon*`, Desolace bones), 666, 681–687, 694–695, 698–707 and 795–798
(Zul'Drak, Grizzly Hills, Crystalsong and Ruby Sanctum clutter).

Not modelled: a model the client fails to load. Ours drops its instances (they need no batch room).

## Status

- The generator is implemented as described above. `tests/detail_test.cpp` checks the bounds and
  determinism of every placement on Elwynn 32_48.
- Per-instance comparison (T-0046): with `OW_TRACE_DETAIL=1`, the `detail` hook group logged 3945
  `CDetailDoodad_AddInstance` calls at density 64 in ten Elwynn 32_48 chunks (514/776 through 518/779).
  All 3945 matched `generateDetailDoodads` in id, position, rotation, scale, normal and colour. The first
  16 calls in chunk 515/778 are embedded in `tests/detail_test.cpp`; no generator change was needed.
- Batching (including dropped instances) and the `flags & 1` orientation are reimplemented and verified against
  the hooked original (T-0555, above).
