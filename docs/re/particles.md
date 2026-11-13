# M2 particle emitters (original client)

Status: **reverse-engineered and implemented (T-0055, 2026-10-14)** from `ParticleSystem2.cpp`
(`CParticleEmitter2`). File layout: docs/formats/m2.md ("Particle emitters"). Implementation:
`ow::world::ParticleEmitterState` / `particleLook` / `ParticleSystem` (`src/world/src/particles.cpp`,
shaders `particle.*`), driven by `M2Renderer::prepare` for every visible instance with emitters.

**Verified against the original:** a fire elemental (display 1204, `.morph target 1204` on a GM character)
from the original's exact camera (`OWPEEK`, docs/re/hook.md): head and fist flames, glow and rising wisps
match in placement, colour and blending. Remaining visible difference: openwow's rising wisps spread a little
wider.

**Implemented:** plane and sphere spawning (spline: a random point on the polyline, plane direction), rate
with variation and the camera-distance falloff, the accumulator, 0.1 s sub-steps, lifespan variation, wind,
gravity, drag, model-space emitters (0x10), life curves, size variation (0x80000 separate x/y), size × model
scale (0x20), twinkle, spin (0x200 random direction), random start cell (0x10000), flat head quads (0x1000), head (0x20000) and tail
(0x40000) quads, depth sort (0x2), no-emission (0x8000), sphere straight up (0x100), blend modes (3/4
additive; mod/mod2x drawn as alpha - three emitters in the whole client).

**Not yet:** ribbons (`CRibbonEmitter`), emitter-motion flags 0x40/0x800/0x4000, die-on-plane 0x80,
velocity-aligned heads 0x4, 0x2000, bursts (runtime 0x40), geometry-model and
recursion particles, `ParticleColor.dbc` overrides (`colorIndex`), the `particleDensity` setting (rate scale
`0x00B2D678`), lighting/fog flags 0x1/0x4, the exact random generator (`CRandom`).

Notation: `rand01` = `(CRandom_Next & 0x7FFFFF | 1.0f) − 1` ∈ [0, 1); `randSigned` uses the random's sign bit
to give ∈ (−1, 1). Emitter object fields are noted as `[offset]` in the `CParticleEmitter2` object.

## Objects

- One emitter object per M2 emitter, allocated by type (instance setup `0x00832EA0`, which reads record
  byte `0x29`): plane `0x00981310` (0x244 bytes, vtable `0x00AA2D30`), sphere `0x009813F0` (0x248,
  `0x00AA2D5C`), spline `0x009820F0` (0x40C). Base constructor `0x0097E150`, base vtable `0x00AA2CC0`.
- Vtable: slot 2 = spawn one particle, slots 6..9 = per-frame parameter setters, fed in the order
  area length, area width, vertical range, horizontal range:
  - plane: `[0x234]` length, `[0x238]` width, `[0x23C]` polar range, `[0x240]` azimuth range;
  - sphere: `[0x234]` min radius, `[0x238]` max radius (`[0x23C]` = max − min), `[0x240]` latitude range,
    `[0x244]` longitude range.
- A particle is 32 bytes: age f32, position vec3, velocity vec3, `s16` lifespan random (+0x1C), `u16` seed
  (+0x1E). Emitters with a geometry model use 64-byte particles (spawn slot 1). Not handled yet.

## Flags: file → runtime

The instance setup remaps the file's flags into the emitter's runtime flags `[0x134]` (base value 0x6):

| File | Runtime | Meaning |
|---|---|---|
| 0x2 | 0x20 | sort particles back to front (`0x0097E580`) |
| 0x4 | 0x200000 | velocity-related head orientation (not decoded) |
| 0x10 | 0x200 | particles stay in model space; otherwise spawn position/velocity go through the bone's world matrix |
| 0x20 | 0x400 | size × model scale `[0x1EC]` |
| 0x40 | 0x800 | add the emitter's motion to new particles' velocity |
| 0x80 (sphere) | 0x1000 | a particle dies when it crosses the emitter plane |
| 0x100 (sphere) | 0x8000 | sphere velocity straight up instead of outward |
| 0x200 | 0x10000 | random spin direction |
| 0x400 | 0x20000 | the tail is no longer than the particle's age: `length = min(tailLength, age)` (`0x0097BE80`; set through `0x00978D00`) |
| 0x800 | 0x2000 | spread spawn positions along the emitter's motion this frame |
| 0x1000 | 0x4000 | head quads lie in particle space's XY plane instead of facing the camera (see "Drawing") |
| 0x2000 | 0x40000 | `0x00979740` after spawning (not decoded) |
| 0x4000 | 0x80000 | particles follow the emitter's motion |
| 0x8000 | clears 0x1 | emitter does not emit |
| 0x10000 | 0x100000 | random start cell (if the sheet has > 1 cell) |
| 0x20000 | 0x4 | draw the **head** quad |
| 0x40000 | 0x8 | draw the **tail** quad (length `tailLength`) |
| 0x80000 | 0x800000 | separate x/y size variation |

The record's `particleType` and `headOrTail` bytes are 0 in every 3.3.5a emitter; flags 0x20000/0x40000 decide.
File flags 0x1/0x4 also feed the render state (lighting, fog); file blend modes 0..6 map to GX blend
0, 1, 2, 10, 3, 4, 5.

## Emission (`0x0097D8C0`)

```
rate = g_rateScale (0x00B2D678, 0..1, set by 0x00980F70)
     * (rate[0x9C] + randSigned * rateVariation[0xA0])
     * distanceFactor
distanceFactor = clamp(1 − (cameraDistance − 50) * 0.02, 0.25, 1)   unless runtime 0x400000
```
`cameraDistance` is the camera-to-emitter distance (written in `0x0097EB10`). Then:
- runtime 0x40 + 0x2: one burst of `round(rate)` particles, then 0x40 is cleared;
- runtime (0x1 | 0x2) set: `acc += rate * dt; n = round(acc + 0.5); acc −= n`, emitting up to the free slots.

## Spawning (slot 2: plane `0x009815C0`, sphere `0x00981950`)

- `age = rand01 * dt` (particles are spread over the frame); seed = random u16.
- `speed = speed[0xB0] * (1 + randSigned * speedVariation[0xB8])` (`0x009792D0`).
- **Plane:** `pos = (randSigned·length/2, randSigned·width/2, 0)`. Direction: polar `p = randSigned·polarRange`,
  azimuth `a = randSigned·azimuthRange`, `dir = (cos a·sin p, sin a·sin p, cos p)`.
- **Sphere:** `r = minRadius + rand01·(max − min)`, latitude `φ = randSigned·latRange`, longitude
  `λ = randSigned·lonRange`, `dir = (cos λ·cos φ, sin λ·cos φ, sin φ)`, `pos = dir·r`; velocity `dir`
  (or +z with runtime 0x8000).
- If `zSource [0xBC] ≠ 0`: `dir = normalize(pos − (0, 0, zSource))`.
- `vel = dir · speed`. Unless runtime 0x200, `pos` and `vel` are transformed by the emitter's bone/world matrix.
- runtime 0x800: `vel += emitterMotion · (1 + randSigned · speedVariation)`.

## Update (`0x0097ACB0` → `0x0097DD20` per sub-step)

- Frame time is split into sub-steps of at most **0.1 s** (`0x009E3004`).
- Each sub-step: emit first, then for every particle `age += dt`;
  `life = max(ε, lifespan[0xA4] + s16(p+0x1C)/32767 · lifespanVariation[0xA8])`; if `age ≥ life` the particle
  is removed (swap with the last), else physics (`0x00979BB0`):
  - while `age < windTime [0x178]`: `vel += wind[0x16C] · dt`;
  - `pos += vel·dt`; `pos.z −= ½·gravity[0xB4]·dt²`; `vel.z −= gravity·dt`;
  - `drag [0x168]`: `vel −= vel · min(drag·dt, 1)`;
  - tiny components (< ~1e-8) snap to 0 (`0x00978B70`).

## Drawing (`0x0097E580` → `0x0097BE80` per particle)

- `t = age / life`. The particle's seed re-seeds the random generator, so its variations are stable.
- **Life curves** (`0x009794F0` & co.): piecewise linear in `t`; one key = constant; cells round the
  interpolated u16.
  - colour (vec3 0..255) and alpha (× `[0x130]`, an alpha multiplier) → vertex colour;
  - size (vec2) × `max(0.0001, 1 + randSigned·scaleVariation)` (separate x/y with runtime 0x800000);
  - head cell / tail cell (u16); without a head-cell curve, runtime 0x100000 picks a random cell.
- **Twinkle:** `i = (particle address >> 5 + round(twinkleSpeed·age)) & 127` into a 128-entry random table
  (`0x00DCE690`); if `twinklePercent < 1` and `table[i] > twinklePercent` the particle is skipped; size ×=
  `twinkleMin + table[i]·twinkleRange`.
- **Spin:** angle `= baseSpin + spin·age` with per-particle variation (`0x0097A130`); runtime 0x10000 makes
  the direction random.
- **Cells:** `col = cell & (columns − 1)`, `row = cell >> log2(columns)` (power-of-two sheets only,
  `0x00978C70`); UV = (col, row) / (columns, rows) plus the corner.
- **Head quad** (runtime 0x4): a view-space billboard of half-size `size` around the particle, rotated by the
  spin angle. **Tail quad** (runtime 0x8): from the particle back along −velocity (view space), length
  `tailLength` × velocity (so `tailLength` is in seconds), width `size`. With runtime 0x20000 the length
  is `min(tailLength, age)`: Spells\Fire_Precast_Hand's converging sparks (tail 5.45 s) would otherwise be
  nine-yard streaks.
- **Flat head quads** (runtime 0x4000, file 0x1000; T-0383): `0x0097A390` (from `0x0097E730`, per emitter
  per frame) builds `0x00B2D550` = `X · translate(−[0x1C4]) · view` (row vectors), X = `[0x184]` (the
  emitter's frame) for model-space emitters, else the call's matrix argument (our world-space particles are
  in world axes, so identity). With 0x4000 it copies that matrix's 3×3 (`0x004C51B0`) to `0x00B2D590`, divides
  it by the model scale `[0x1EC]` for model-space emitters (when `|scale| ≥ kAngleEpsilon`) and keeps row 2
  normalised in `[0x20C]`. BuildQuads then places the corners at `centre + cx·sx·row0 + cy·sy·row1`
  instead of the view-space `(cx·sx, cy·sy, 0)`; with spin it first rotates them by `0x004C5820` (axis-angle
  about `[0x20C]`, stored transposed, so by −spin in view space). The view matrix is improper (right-handed
  world to left-handed view), so in world terms that is the billboard's spin sense with right/up replaced by
  the emitter's X/Y axes (`detail::headAxes`). Tail quads ignore 0x4000. Example: the fishing schools'
  `SPELLS\WATERWAKE3` ripple (Tradeskill_FishSchool_*, flags 0x21139), which stood upright as a billboard.

## Tracks keyed for one sequence (T-0405)

CM2Model's emitter update (0x008309C0) copies a parameter (speed, variation, ranges, gravity, lifespan, rate, area,
z source) from the animated values only for a track with more than one sequence sub-array (or exactly one, under a
condition on the model's +0x90 not read yet); otherwise the emitter keeps the value it has. Many models key their
emitters for sequence 0 only: Creature\Imp\Imp.m2's flames are keyed for its Walk (sequence 0) and burn while it
stands (sequence 1) in the original's character screen. openwow's `sampleEmitter` reads such a track's first
sequence when the playing one is past its sub-arrays - the same as keeping a value while sequence 0 is the only
keyed one, the case seen.

