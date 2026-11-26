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

### The `flags & 1` path (T-0046)

When DBC byte 8 bit 0 is set, the z-rotation is replaced by a terrain-aligned transform. Each instance carries
the plane normal at +0x1c/+0x20/+0x24 and the terrain triangle index at +2. The triangle index is split into
`tri & 0xfc` (which shared normal group) and `tri & 3` (one of four cached 3×3 matrices). Changing the group
invalidates all four. A cache miss builds a horizontal basis from the normal (normalised by
`1/sqrt(n.z*n.z + n.y*n.y)`, with the constant at 0x009E418C), then calls a helper at 0x007B1000 to fold in the
instance's rotation and a z-scale term `(1-cos)*n.z*n.z + cos`. Every model vertex is transformed by that matrix
instead of the simple z-rotation. This changes the doodad's orientation on steep ground, not its placement;
our `detail.vert` still uses the plain rotation, so this remains a rendering gap, not a generator one.

## Status

- The generator is implemented as described above. `tests/detail_test.cpp` checks the bounds and
  determinism of every placement on Elwynn 32_48.
- Per-instance comparison (T-0046): with `OW_TRACE_DETAIL=1`, the `detail` hook group logged 3945
  `CDetailDoodad_AddInstance` calls at density 64 in ten Elwynn 32_48 chunks (514/776 through 518/779).
  All 3945 matched `generateDetailDoodads` in id, position, rotation, scale, normal and colour. The first
  16 calls in chunk 515/778 are embedded in `tests/detail_test.cpp`; no generator change was needed.
- Doodads with `GroundEffectDoodad.flags & 1` take the terrain-aligned vertex path described above.
  That path is reverse-engineered but **not** reimplemented: it changes orientation, not placement,
  and the per-instance comparison found no placement difference to fix.
