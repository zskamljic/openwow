# Stand / animation variations (T-0099)

The M2 sequence table holds chains of variations: an animation id has several sequences with different
`variation` indices, linked by the word at sequence `+0x3C` (`variationNext`, -1 ends the chain). Each
sequence carries a selection weight at `+0x10`. The client picks one member every time an animation is
requested; openwow now does the same in `ow::world::chooseSequenceVariation` (T-0099).

## The selector: `CM2Model_ChooseSequenceVariation @ 0x00826E60`

Decompiled (Ghidra, original Wow.exe 12340):

```c
void __thiscall FUN_00826e60(int out_count, int* out_sequence, ushort* inout_sequence) {
    *out_count = 0;
    uint roll = _rand();                    // 0x0088B867: MSVC LCG, [0, 0x7FFF]
    ushort seq = *inout_sequence;
    if (seq == 0xFFFF) return;
    byte* table = *(int*)(*(int*)(this + 0x2C) + 0x150) + 0x20; // M2 sequences
    for (;;) {
        uint weight = *(uint*)(table + seq * 0x40 + 0x10);      // unsigned dword!
        if (roll < weight) break;
        seq = *(ushort*)(table + seq * 0x40 + 0x3C);            // variationNext
        roll -= weight;
        ++*out_count;
        if (seq == 0xFFFF) return;                              // no bucket: out_sequence unchanged
    }
    *inout_sequence = seq;
    *out_count = links;
}
```

- The weight is the whole **dword** at `+0x10` (the documented u16 `frequency` followed by a pad word),
  read with `MOV EDX,[EDX+EBX+0x10]` at `0x00826E97` and compared unsigned at `0x00826E9D`.
- `rand()` is `_rand @ 0x0088B867`: `seed = seed * 0x343FD + 0x269EC3`, return `(seed >> 16) & 0x7FFF`
  (`IMUL/ADD/SHR/AND` at `0x0088B86F`, `0x0088B875`, `0x0088B880`, `0x0088B883`). The CRT seed is process-global in the client;
  ours is per-animator and starts at 1, so the bucket boundaries are exact but the roll stream is not.
- A roll past every bucket leaves the caller's sequence as-is, but still writes the number of links
  walked (which becomes the animation record's "frame" at `model instance +0x94`).
- The client loops forever on a malformed zero-weight cycle; our reimplementation bounds the walk by
  the sequence count.

## Where the pick happens

- `CM2Model_SetAnimation @ 0x00832AB0` (called by `CGUnit_C_PlayAnimation 0x007385C0`) and the deferred
  request `FUN_00831FC0 @ 0x00831FC0` (called from `0x008321E0`) both run the same sequence:
  map the AnimationData id (`0x00826350`), find the first sequence with that id
  (`CM2Model_FindSequenceByAnimation @ 0x008260C0`, third argument 0 = no links walked), select a variation
  (`0x00826E60`), then load/play it (in-M2 data through `0x00826C40`, external `.anim` through
  `FUN_00831C30 @ 0x00831C30`). The chosen link count is stored at the animation record's `+0x94`
  (`0x0083215E` / `0x00832173`). Alias (`flags & 0x40`) resolution happens later, in the loader
  (`CM2Shared_LoadSequence 0x0083DA10`).

## Real chain, extracted from the client's MPQs

`CHARACTER\HUMAN\MALE\HumanMale.M2` (sequence table at 0x150, 64 bytes each):

| index | id | variation | weight `+0x10` | `+0x3C` | duration |
|---|---|---|---|---|---|
| 0 | 0 | 0 | 9830 | 22 | 2667 |
| 22 | 0 | 1 | 2184 | 23 | 2667 |
| 23 | 0 | 2 | 2184 | 136 | 2500 |
| 136 | 0 | 3 | 18569 | -1 | 2667 |

The four weights sum to 32767, so every `rand()` value except 0x7FFF maps to one of the four Stand
variations. Bucket edges: 0..9829 → 0, 9830..12013 → 1, 12014..14197 → 2, 14198..32766 → 3.
Extracted with `owtool --client ... mpq extract`, bytes decoded with Python `struct`; the same numbers
are asserted in `tests/unit_animator_test.cpp`.

## Every cycle re-picks (units only)

A unit's looping animation is requested again at the end of every cycle, so an idle unit draws a new Stand
variation each time (T-0099):

- The per-model tick `0x00832260` (runs only when the model has an end callback, flag 0x400000 at +0x10, set by
  `CM2Model_SetEndCallback 0x00823FE0` when the callback at +0x78 is non-null) walks the animation records; for a
  looping sequence (flags bit 1 clear) the end of cycle n is `start + (n + 1) * duration - 1`, and passing it
  calls `0x0082E790`, which queues the callback (`0x0082E720`; the queue at `0x00D411C8` runs in `0x008321E0`).
- Units register `0x0073C090` (CGUnit_C_PostInit 0x0073FD65, CGUnit_C_RebuildModel), mounts `0x0073C140`. With
  "ended" (last argument 0) it reaches `CGUnit_C_OnAnimationEnded 0x0073B510` → `CGUnit_C_RefreshAnimation` →
  `CGUnit_C_PlayAnimation` → `CM2Model_SetAnimation 0x00832AB0` → the pick, then a cross-fade from the old cycle.
- Doodads and other models without a callback never run the tick: they keep their first variation.

openwow: `UnitAnimator::advance` sets `cycleEnded()` when a looping sequence wraps and
`M2Renderer::advanceUnitAnimations` calls `replay()`, which re-requests the playing animation through the
normal (pending-aware) path. The refresh in between can choose another animation in the client; ours re-plays
the same one, and the app's own requests change it as before.

**Roll stream.** The client's `rand()` is one process-wide stream. openwow first gave every animator its own
LCG from seed 1, so all units with the same model rolled identical sequences in lockstep (17 HumanMale NPCs in
Northshire); now every pick draws from one shared atomic stream (seed 1). The client's other `rand()` callers
interleave with its picks, so the exact stream is not reproducible.

## Live comparison (2026-12-01, T-0099)

Hook group `anim` (`OW_TRACE_ANIM=1`, docs/re/hook.md) logs every `0x00826E60` call. Owcastbar (owtest) idling in
Northshire Valley, original client, 7.5 minutes: an idle HumanMale NPC re-picked at 40805, 43471, 46144, 48825,
51492, 54174 (variation 2, 2500 ms), 56680, 59346 ms, i.e. once per cycle of the variation it was playing; 329 of
362 consecutive intervals over all HumanMale models equal that variation's duration (+0..40 ms, one frame), the
rest are spawns and the player's own actions. Calls come from `0x00832CE4` (SetAnimation) and `0x008320FB`
(the deferred request).

| HumanMale Stand variation | weight | original (376 picks) | openwow, 90 s, 17 NPCs (568 picks) |
|---|---|---|---|
| 0 | 30.0% | 28.5% | 27.5% |
| 1 | 6.7% | 6.9% | 7.7% |
| 2 | 6.7% | 7.2% | 7.2% |
| 3 | 56.7% | 57.4% | 57.6% |

openwow with `-v` logs `m2: unit N cycle ended: animation A replays as sequence S variation V`; its 568 picks over
17 units in 90 s are one per unit every 2.64 s. (With the per-animator streams the same run gave 31.2 / 9.4 /
3.1 / 56.2%: lockstep units.) Commands:

```sh
OW_TRACE_ANIM=1 OW_HOOK_DISABLE=packets tools/run-original.sh --hook <worktree>/build/hook/hook/openwow_hook.dll
tools/orig-lua.sh 'DefaultServerLogin("owtest", "owtest")'
tools/orig-lua.sh 'CharacterSelect_SelectCharacter(8); CharSelectEnterWorldButton:Click(); OwPrint("ok")'
grep "humanmale.m2" .re-cache/client-run/openwow-hook.log | grep "asked=0 "
gamescope --backend headless -W 1280 -H 800 -- build/debug/src/app/openwow -v --script-string \
    'login("owtest", "owtest", "Owcastbar") sleep(90) quit()'
```

## Status

- **Reimplemented:** the frequency/chain selector and its integration into `UnitAnimator::setAnimation`,
  including the pending-key path; the per-cycle re-pick of units; one shared roll stream. Unit tests cover the
  HumanMale bucket edges, the dword read, the link count carried into playback and the cycle-end replay.
- **Not matched exactly:** the client's roll stream (its seed and its other `rand()` callers). Track evaluation
  and cross-fades: `m2-animation.md`.
