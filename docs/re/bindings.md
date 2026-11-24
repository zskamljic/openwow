# Key bindings and the movement keys

How a key reaches the world in the original (3.3.5a 12340), and what openwow does with it (T-0341; the action keys
came first in T-0328, docs/re/action-bar.md "Keys"). Code: `ui::Bindings` (bindings.hpp), `ui::InputControl`
(input_control.hpp), `src/ui/src/movement_api.cpp`, `app::GameUi::handle` and `app::playerInput`.

## A key's way

1. CSimpleTop hands the key to the frames, top strata first (key down 0x004943C0). One that takes it keeps it until
   its release; an edit box with the focus takes every key.
2. What no frame took reaches WorldFrame, which runs the key's binding: CGBindings_RunKey 0x00563150.
3. **Fewer modifiers.** The key is named `ALT-CTRL-SHIFT-KEY` (`ALT-`, `CTRL-`, `SHIFT-` in that order, LSHIFT/RSHIFT
   folded). 0x005622E0 tries the name with subsets of its modifiers until one is bound to a command (0x00562140).
   It keeps a bit per prefix from left to right, in its table's order:

   | modifiers | subsets tried (bit set = prefix kept) |
   |---|---|
   | 0 | 0 |
   | 1 | 1, 0 |
   | 2 | 3, 2, 1, 0 |
   | 3 | 7, 6, 5, 3, 4, 2, 1, 0 |

   So SHIFT-W runs W's MOVEFORWARD when SHIFT-W is not bound. ALT-CTRL-SHIFT-1 tries CTRL-SHIFT-1 before ALT-SHIFT-1,
   and ALT-SHIFT before SHIFT alone. 0x00563150 keeps the name it ran (+0x130), and the key's release runs that same
   name. Ours: `Bindings::resolve`, and `GameUi::handle` keeps the resolved name per key.
4. The command's script runs with the global `keystate` "down", and also "up" on the release for `runOnUp` commands.

WTF\DefaultBindings.wtf's movement keys: W/UP MOVEFORWARD, S/DOWN MOVEBACKWARD, A/LEFT TURNLEFT, D/RIGHT TURNRIGHT,
Q STRAFELEFT, E STRAFERIGHT, SPACE/NUMPAD0 JUMP, X SITORSTAND, NUMLOCK/BUTTON4 TOGGLEAUTORUN, INSERT PITCHUP,
DELETE PITCHDOWN, NUMPADDIVIDE TOGGLERUN, ESCAPE TOGGLEGAMEMENU. Ctrl, C and "/" move nothing by default. Our
interim keys, used only when Bindings.xml is missing, still sink and walk on them.

## The input control

g_inputControl (0x00C24954) is CGInputControl; its flag word at +4 holds the movement keys and the mouse buttons.
The movement functions of Lua table 0x00AD1938 each call the protected-function check Script_CheckProtected 0x005191C0(0)
first. Then they set (InputControl_SetFlags 0x005FA170) or clear (InputControl_ClearFlags 0x005FA450) a bit, and the
mover is updated from the word (0x005FBBC0):

| bit | set by | cleared by |
|---|---|---|
| 0x1, 0x2 | right, left mouse button | their release |
| 0x10 | MoveForwardStart 0x005FC200 | MoveForwardStop 0x005FC250 |
| 0x20 | MoveBackwardStart 0x005FC290 | MoveBackwardStop 0x005FC2E0 |
| 0x40 | StrafeLeftStart 0x005FC440 | StrafeLeftStop 0x005FC490 |
| 0x80 | StrafeRightStart 0x005FC4D0 | StrafeRightStop 0x005FC520 |
| 0x100 | TurnLeftStart 0x005FC320 | TurnLeftStop 0x005FC360 |
| 0x200 | TurnRightStart 0x005FC3B0 | TurnRightStop 0x005FC3F0 |
| 0x400 | PitchUpStart 0x005FC8E0 (also VehicleAimUpStart) | PitchUpStop 0x005FC570 |
| 0x800 | PitchDownStart 0x005FC920 (also VehicleAimDownStart) | PitchDownStop 0x005FC5C0 |
| 0x1000 | ToggleAutoRun 0x005FC190 (flips it) | ToggleAutoRun; forward, backward, both buttons |
| 0x2000 | JumpOrAscendStart 0x005FBF80 | AscendStop 0x005FC0A0 |
| 0x4000 | 0x005FC0F0, from SitStandOrDescendStart 0x0051B1D0 | DescendStop 0x005FC140 |

- SetFlags does nothing and returns 0 when any of the bits is already set. ClearFlags does the same when none is set.
- Setting forward or backward (0x30) clears the autorun, and so does the second mouse button coming down while the
  first is held.
- JumpOrAscendStart always sets 0x2000, which swims or flies up while held. Unless the player swims or flies
  (movement flags 0x2200000), the press also jumps (0x0072EB80) when the player is alive and able to.
- MoveForwardStart, StrafeLeft/RightStart, JumpOrAscendStart and ToggleAutoRun (on) call 0x005FAA40, which cancels
  a cast whose spell is interrupted by moving.
- ToggleRun 0x005FAAE0 flips the walk flag 0x100 of the player's movement (0x0071AE50). It refuses this unless
  0x005FA9E0 passes (alive, no movement flags 0x100A00, stand state not dead), and on a vehicle without seat
  flag 0x400.
- SitStandOrDescendStart sets 0x4000. Unless the player flies, it then asks to sit when standing and to stand
  otherwise (CGPlayer_C_RequestStandState).

Ours: `ui::InputControl` keeps the word, `movement_api.cpp` has the functions, and `app::playerInput` reads the bits
each frame into `world::PlayerInput`. The autorun counts as forward, 0x2000 as jump and 0x4000 as sink. The mouse
buttons also go into bits 0x1 and 0x2, so pressing both ends the autorun. T-0101 added the taint check: every
movement entry goes through the `allowProtected` registration wrapper with kind 0 and raises
`ADDON_ACTION_FORBIDDEN` (or `MACRO_ACTION_FORBIDDEN` for a macro source) instead of setting a bit. Still not done:
pitching from the keys (our controller pitches with the mouse while swimming), the cast cancelling of 0x005FAA40,
and ToggleRun's vehicle and movement-flag conditions.

## Escape

ESCAPE runs TOGGLEGAMEMENU, which calls FrameXML's ToggleGameMenu (UIParent.lua). In order, it closes a static
popup or an open window, then stops a cast (SpellStopCasting), then drops a spell waiting for its target
(SpellStopTargeting 0x00809E30), then closes all windows, then clears the target (ClearTarget 0x00525FC0). Only when
none of these applied does it open GameMenuFrame. ClearTarget and SpellStopTargeting answer 1 or nil.

## How it was checked

- `tests/ui_movement_test.cpp`: the flag word's rules, the subset order, every function, and FrameXML's W, SPACE and
  ESCAPE through `Interface::runBinding` (data test).
- In the world (2026-11-10, Owcastbar):
  `openwow -v --login owtest:owtest --char Owcastbar --lua-after 8 "MoveForwardStart()" --lua-after 11
  "MoveForwardStop()" --press-key-after 13 ESCAPE ...` made the player run (animation 5, moves sent) and stop.
  `--press-key-after 8 ESCAPE` showed GameMenuFrame, the second ESCAPE hid it, and ENTER opened ChatFrame1EditBox,
  as screenshots and `--lua-after` probes showed.
