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

## Status

- **Reimplemented:** the frequency/chain selector and its integration into `UnitAnimator::setAnimation`,
  including the pending-key path. Unit tests cover the HumanMale bucket edges, the dword read, and the
  link count carried into playback.
- **Not matched exactly:** the process-wide CRT roll stream (we cannot know the client's startup seed).
  The interpolation evaluator is still the separate T-0054 remainder; see `docs/formats/m2.md`.
