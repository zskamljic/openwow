# Mirror timers: breath, fatigue, feign death

The bars at the top of the screen while the player is under water (breath), in deep water away from
the shore (fatigue, "exhaustion" in the code) or feigning death. The server runs the timer; the
client is told when one starts, pauses or stops, and works out the value in between itself.

All three opcodes go to one handler, `NetClient_HandleMirrorTimer` @ `0x00519A50` (build 12340).
openwow: `ow::net` `mirror_timer.hpp` (parsing), `client::Session::mirrorTimers()` (state),
`app::Hud::drawMirrorTimers` (the interim bars, until T-0114's real UI).

## Types

| Value | Name the UI gets | Label (GlobalStrings) | Bar colour (MirrorTimerColors) |
|---|---|---|---|
| 0 | `EXHAUSTION` | `EXHAUSTION_LABEL` "Fatigue" | 1.00, 0.90, 0.00 |
| 1 | `BREATH` | `BREATH_LABEL` "Breath" | 0.00, 0.50, 1.00 |
| 2 | `FEIGNDEATH` | `FEIGNDEATH_LABEL` | 1.00, 0.70, 0.00 |

Any other value is logged as `UNKNOWN` and not stored.

## Packets

| Opcode | Payload |
|---|---|
| `0x1D9` SMSG_START_MIRROR_TIMER | u32 type, u32 value (ms), u32 max (ms), i32 scale, u8 paused, u32 spell id - 21 bytes |
| `0x1DA` SMSG_PAUSE_MIRROR_TIMER | u32 type, u8 paused |
| `0x1DB` SMSG_STOP_MIRROR_TIMER | u32 type |

Seen live (AzerothCore, Lake Everstill): breath starts as `01000000 60ea0000 60ea0000 ffffffff 00
00000000` (60 s of 60 s, -1 per ms). Surfacing sends a new START with scale `10` (refilling ten times as
fast) from where it got to, diving again another START with -1, and a STOP once it is full. A
character bobbing at the surface gets several STARTs a second.

## What the client does with them

- **START** fires `MIRROR_TIMER_START` (event 0x160: name, value, max, scale, paused, label), triggers a
  tutorial for the first fatigue (0x1A) or breath (0x1C) bar (`0x00530840`), and stores
  `{type, value, max, scale, paused, spell, OsGetAsyncTimeMs()}` in a 28-byte slot per type at
  `0x00BD0B80`.
- **PAUSE** fires `MIRROR_TIMER_PAUSE` (0x161: name, paused) and changes nothing in the slot.
- **STOP** fires `MIRROR_TIMER_STOP` (0x162: name) and clears the slot (its type becomes 3, "none").
- **The value now** (`Script_GetMirrorTimerProgress` @ `0x00517AA0`) is `value + scale * (now - start)`,
  in ms, not clamped; the status bar clamps it to 0..max.
- **The label** (`0x005199A0`) is the spell's name when the slot's spell id is in Spell.dbc, else the
  global string `<NAME>_LABEL`. `GetMirrorTimerInfo(index)` (`0x0051CC10`) returns name, value, max,
  scale, paused and that label.
- **All three are cleared** (`MirrorTimer_StopAll` @ `0x00513EA0`, firing STOP for each) when the active
  player's object goes away (`0x006E6020`), i.e. logout and every map change.

FrameXML's `MirrorTimer.lua` draws them: `MirrorTimer1..3`, 206x26 frames anchored under each other
from 96 px below the top centre, a 195x13 bar on half-transparent black with the label over it. A
new timer takes the frame already showing it, else the first hidden one. `OnUpdate` stops reading the
value while the frame is paused.

Quirk: `MirrorTimerFrame_OnEvent` first checks that `arg1` (the timer's *name*) is the frame's timer,
then for a pause tests `arg1 > 0` - a string against a number, which raises a Lua error. As far as
we can see the original UI never pauses a bar; AzerothCore never sends the pause packet either.
openwow pauses by holding the value reached (`client::MirrorTimer::progressAt`) and runs on from
there when it resumes.

Not done: the tutorials, the Lua API (`GetMirrorTimerInfo` / `GetMirrorTimerProgress`, with T-0114).
