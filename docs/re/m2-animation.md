# M2 track evaluation and cross-fades

How the client samples M2 animation tracks and blends sequences (T-0099). Reimplemented in
`src/world/src/m2_animation.cpp` (`sample`, `approxNormalize`, `spline`) and `src/world/src/unit_animator.cpp`
(`blendWeight`, `startAnimation`). Variation choice is in `animation-variations.md`.

## Samplers (called by CM2Model_AnimateBones 0x0082F0F0)

All take `(model, animRecord, M2Track*, out state, default)`; the record (0xAC bytes, model+0x94) holds the
current sequence at +0x40 (time) / +0x44 (sequence) and the cross-fade source at +0x64 / +0x68.

| Address | Values | Interpolations |
|---|---|---|
| 0x00828680 | bone rotation, compressed quaternion (8 bytes) | 0 the key as stored; else lerp+normalize (0x00982630) |
| 0x0082AD50 | texture-transform rotation, float quaternion (16 bytes) | as 0x00828680 |
| 0x0082B0A0 | vec3, stride 12 (bone T/S, lights, texture T/S) | 0 step, else linear, **no spline branch** |
| 0x0082AF40 | fixed16 (/32767, constant 0x38000100) | 0 step, else linear |
| 0x0082B460 | vec3 spline key, stride 0x24: value, in-tangent, out-tangent (camera position/target) | 1 linear, 2 Bezier, 3 Hermite |
| 0x0082B8A0 | float spline key, stride 12 (camera roll) | 1 linear, 2 Bezier, 3 Hermite |

**Key search, 0x008284D0.** A sequence index at or past the track's sequence count uses **sequence 0's**
keys (the caller's `seq < count ? seq : 0`); an empty key list gives the default. A global-sequence track
reads its time from the model's global clock array (+0x70). Fewer than 2 keys: key 0 with factor 0. It
caches the last key index: a time within 500 ms after it scans forward, one within 500 ms before it scans
backward, otherwise binary search (a linear scan from 0 when the time is under 500). At or past the last key both indices are the last key, factor 0. Otherwise
`f = (t - t0) / (t1 - t0)` with both differences taken unsigned (a time before the first key would wrap; the
data's first keys are at 0, so openwow clamps there).

A global-sequence track takes its key **times** from sub-array 0 (above) but the sampler picks its **values**
by the record's sequence (`seq < valueCount ? seq : 0`): with one sub-array, as every global-sequence track in
the data has, both are sequence 0. With more, sequence 1 would pair sequence 0's key indices with its own
values; openwow reads sub-array 0 for both (T-0549, seen with the oracle below). `owtool m2 scan` counts them:
all 29492 global-sequence bone tracks in this client have one sub-array.

Because the end cases still go through the mixer with factor 0, a linear quaternion track's lone or end key
is normalized while a step track's key is not.

**Quaternions.** Compressed components are read as u16 and mapped `u * 0x38000080 - 1` (1/32767.5: 0 → -1,
65535 → +1; wowdev's split `v < 0 ? v + 32768 : v - 32767` over 32767 differs by up to 1.5e-5). Keys mix by
0x00982630: componentwise lerp, **no hemisphere flip**, then 0x00982570, an approximate normalize:
`k = 1.02143 - 0.53252 (len2 - 0.95906)` (0x3F82BE62, 0x3F0852F8, 0x3F758559), one Newton step
`k = (1.02143 - 0.53252 (k^2 len2 - 0.95906)) k` when `len2 <= 0.91521` (0x3F6A4B55), another when
`len2 <= 0.65212` (0x3F26F151). A unit quaternion comes out 0.999637 long. The matrix (0x004C1DE0 →
0x004C1C40) is the unit formula `1 - 2(y^2 + z^2)` …, the same as `glm::mat4_cast`, applied to that length.

**Splines** (only the camera samplers): between keys P (value, out-tangent at +2 elements) and N (value,
in-tangent at +1 element), 2 is the cubic Bezier `(1-f)^3 P + 3f(1-f)^2 P.out + 3f^2(1-f) N.in + f^3 N`
(the tangents are control points); 3 is Hermite `(2f^3 - 3f^2 + 1) P + (f^3 - 2f^2 + f) P.out + (f^3 - f^2) N.in
+ (3f^2 - 2f^3) N`, tangents not scaled by the key span. `owtool m2 scan '*.m2'` on this client: no bone track
uses 2 or 3 (R 107827 step / 70436 linear; T 143244 / 35019; S 166393 / 11870), so the fixed bone strides
never misread; camera position 35 and target 37 tracks are Bezier (the race fly-bys `Cameras\FlyBy*.m2`,
some portrait cameras), roll 10; none Hermite.

## Cross-fade

Each sampler, when the record's weight +0xA8 is non-zero and the track is not on a global sequence, samples
the source (+0x64/+0x68) the same way and mixes `current + (source - current) * w`; rotations use
Quaternion_Slerp 0x00982460 (shortest arc; returns the first unchanged when sin θ < 2^-21, 0x35000000, where
glm::slerp would lerp; `ow::world::slerp`).

The weight (AnimateBones, per record): `f = (end +0x9C - now) * rate +0xA0` clamped to [0, 1], then
`w = (3 - 2f) f^2 * scale +0xA4` (a smoothstep, not linear); 0 when the source and current are the same
time and sequence or the end has passed.

**Starting a sequence, 0x00826C40** (from CM2Model_SetAnimation 0x00832AB0 for the main record): when the
request blends and a cross-fade is running whose weight is **over 0.5**, the source and its timer are kept;
otherwise the current record (9 dwords from +0x40) becomes the source, `end = now + sequence.blendTime`
(+0x1C), `rate = 1 / blendTime` (1.0 when 0), scale 1.0. A non-blending request clears the source (+0x6C =
0xFFFF). 0x00826DD0 is the other branch (CM2Model_SetAnimation's last argument 0): it loads the *source*
record with the new sequence at scale 0.75 (0x3F400000); not reimplemented (no caller in openwow yet).

## Precision

The client evaluates all of this on the x87 FPU with the **precision control at double** (control word 0x027F,
read on the main thread at the login screen and again in the world; Direct3D does not lower it) and stores
floats only where the code writes memory: the decoded key components, each mixed component, each sampler
output. openwow therefore computes the lerp, the approximate normalize, the spline weights and sums and the
slerp in `double` and rounds once per value, which reproduces the client bit for bit. In plain float the
normalized quaternions were off by up to 173 ulps on near-zero components (12 ulps for Bezier points).
The one place that is not exact: a cross-fade mixes toward the *source* value while it is still a double on
the x87 stack, and ours is rounded first, so translation/scale/spline fades can differ by 1 ulp.

## Live oracle (T-0549)

`OW_TRACE_ANIM_EVAL=1` (hook group `anim`, `hook/dll/hooks/anim_eval.cpp`) calls the client's own 0x00828680,
0x0082B460, 0x00982460 and 0x00982570 on synthetic tracks built in local buffers (model +0x70 clocks, a 0xAC
record, M2Track with pointer arrays) and logs each result as hex: once from `OwHookInit` (control word 0x007F,
not representative), on the first `CM2Model_ChooseSequenceVariation` call (main thread) and again 20 s later.
`tests/m2_oracle_test.cpp` holds the same inputs and the main-thread results: 36 compressed-quaternion samples
(step and linear, the key cache carried across calls), 5 rotation cross-fades, a global-sequence track,
30 spline samples (linear, Bezier, Hermite) and 3 spline fades, 5 normalizes, 3 slerps. All are bit-identical
except the fades noted above (1 ulp once). Run (2026-12-02):

```sh
cmake --build --preset hook
OW_TRACE_ANIM_EVAL=1 OW_HOOK_DISABLE=packets tools/run-original.sh --hook <worktree>/build/hook/hook/openwow_hook.dll
# "main" appears at the login screen; for "late", log in and enter the world:
tools/orig-lua.sh 'DefaultServerLogin("owtest", "owtest")'
tools/orig-lua.sh 'for i=1,GetNumCharacters() do if GetCharacterInfo(i)=="Owcastbar" then CharacterSelect_SelectCharacter(i) end end; CharSelectEnterWorldButton:Click()'
grep -a "animeval main" .re-cache/client-run/openwow-hook.log
```
