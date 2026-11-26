# Game-object state animations (T-0100)

The `go_anim` ids in `src/app/online.cpp` are **AnimationData.dbc ids**, not M2 sequence indices. The
client reaches them through a second state machine: `GAMEOBJECT_BYTES_1` byte 0 (0 active/open,
1 ready/closed, 2 destroyed) selects a **type-handler animation state**, which is then looked up in a
table at `0x00ADA938` and finally passed to `CM2Model_SetAnimation`.

## State machines

`FUN_0070D690 @ 0x0070D690` (type handler vtable slot `+0x68`, reached through
`CGGameObject_C_SetState @ 0x00712EB0`) maps the object's state to a handler state stored at
`handler+0x10`. The one-shots are 2 Open, 4 Close, 5 Destroy; the held states are 3 Opened,
1 Closed, 6 Destroyed. `FUN_0070D7E0 @ 0x0070D7E0` advances a finished one-shot to its held state
(case 2 → 3, case 4/7 → 1, case 5 → 6).

`FUN_0070D1E0 @ 0x0070D1E0` reads `0x00ADA938[handler+0x10]`:

| handler state | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| id | 145 Spawn | 147 Closed | 148 Open | 149 Opened | 146 Close | 150 Destroy | 151 Destroyed | 152 Rebuild |

`FUN_00825EE0 @ 0x00825EE0` is the model's sequence lookup. The chooser only substitutes an
alternative when the table's sequence is **absent**: Opened→Close (non-looping) or Destroyed,
Closed→Stand/Open (non-looping), Open→Opened/Destroy. Loading a GO that already has its final state
goes straight to the held sequence: no one-shot.

AnimationData.dbc, dumped from the client MPQs with `owtool dbc dump AnimationData`:

```
145 Spawn    146 Close -> 148   147 Closed   148 Open   149 Opened -> 148
150 Destroy  151 Destroyed      152 Rebuild
```

Model sequences (`owtool mpq extract` + Python `struct` on the M2 sequence table, 64 bytes/entry):
`StormwindDoor.m2` (display 4413, Officer's Door 176576) has Stand 1000 ms, Closed 1000 ms,
Open 3000 ms, Close 667 ms, Opened 667 ms. `Chest02.m2` (display 1, Storage Chest spawn 26242)
has Open 667 ms, Opened 433/667 ms, Close 667 ms, Closed 200 ms.

## Live verification (our own hooked copy only)

An unpatched `Wow.exe.bak-2026-11-23` ran in a private overlay with the landed hook; the user's
client was never driven. `OWGO <guid>` found the object and its type handler, `.gobject set state
<spawn> 0 <state>` changed the server state, and `OWPEEK <handler+0x10> 1` sampled the handler on
successive frames (`tools/orig-lua.sh` with an `OnUpdate` script under Wine, ~1 frame/s):

| object | change | handler states sampled |
|---|---|---|
| Officer's Door (GUID `0xf11002b1c0000ae9`, handler `0x1548fc40`) | Opened → closed | 4 Close at t≈1 s, 1 Closed at t≈2 s |
| same | Closed → opened | 2 Open at t≈1, 2, 3 s, 3 Opened at t≈4 s |
| same | → destroyed | 6 Destroyed at t≈1..4 s |
| Storage Chest (GUID `0xf110000618000e26`, handler `0x1c2d7460`) | → opened / closed / destroyed | 3 / 1 / 6 already at t≈1 s |

The chest's one-shots are 667 ms, so they finished before the first sample. The door's 3000 ms Open
is long enough to show the one-shot and the following held state; its timing matches the M2 duration
above. Screenshots are in `/tmp/opencode/t0100-frames/original/` (session scratch, not committed).

The native client was then run against the same server states with:

```sh
OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal build/debug/src/app/openwow \
  --size 1280x800 --novsync --script /tmp/opencode/t0100-frames/native/compare.lua
```

`compare.lua` logs in as Owdk, teleports to the same door/chest positions, faces the door, sets states
through `.gobject set state`, and captures `screenshot`/`shot_every(1, ...)` PPMs under
`/tmp/opencode/t0100-frames/native/`. A centre-crop diff (x 220..1060, y 100..620, ignoring the HUD)
shows the door changing during both one-shots (mean abs diff 0.17→11.05 over six Open frames, 1.37→11.72
over six Close frames) and between the held poses; the chest's smaller lid changes show a smaller but
nonzero diff. The views were not pixel-aligned, so this establishes state-driven poses on both clients,
not pixel equality.

## Conclusion

The `146/147/148/149/150/151` ids, the one-shot-then-held flow, and the use of the sequence duration
as the hold time all match the original. No id or timing change was warranted. The ids and the state
mapping now live in `ow::app::goAnim` (`online_helpers.hpp`) so a test asserts them; `gameObjectPose`
still plays the one-shot on a state change, holds it for `world.unitAnimationDuration`, then uses the
held id.
