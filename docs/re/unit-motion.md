# Unit motion: the movement animation and the model yaw

How the client shows a unit moving (our player and every remote unit alike): which animation it plays for its
movement flags, and the yaw its model is drawn at, which lags behind the facing, turns towards a strafe, and has
the spine and head twisted back towards the facing. Reimplemented in `ow::world::moveAnimation`, `turnAnimation`
and `UnitModelYaw` (`src/world/include/ow/world/unit_motion.hpp`); T-0382.

## The animation (CGUnit_C_ChooseAnimation 0x00724500)

The chooser tries its sources in order; the movement ones are `0x00717050` (moving) and, later, `0x0071E180`
(turning in place), both before the stand state (`0x0071E1F0`, docs/re/stand-state.md). Movement flags are the
unit's `CMovement +0x44` (`CGUnit_C +0x7CC`).

**Moving, 0x00717050** (needs flags & 0xF):

| Condition, in order | AnimationData id |
|---|---|
| swimming or flying (0x2200000), no strafe bit | backward (2) ? 45 SwimBackwards : 42 Swim |
| swimming or flying, a strafe bit | strafe left (4) ? 43 SwimLeft : 44 SwimRight (forward/backward ignored) |
| a server spline with Flying 0x2000 and not NoSpline 0x400 (`0x004F5290`) | 135 Fly |
| backward (2) | 13 WalkBackwards |
| unit fields (`+0xD0`) `+0x112` & 2 | 119 StealthWalk |
| current speed (`CMovement_CurrentSpeed`) > 11.0 (`0x00A34B20`) | 143 Sprint |
| current speed > 2 x walk speed (`+0x818`) | 5 Run |
| otherwise | 4 Walk |

`0x004F5290` reads `CMovement +0xBC`, the server spline (MoveSpline, as docs/re/spell-rules.md has it), and its
flags `+0x20` (AzerothCore's `MoveSplineFlag` names: 0x200 Falling, 0x400 No_Spline, 0x2000 Flying); T-0382 took it
for a vehicle seat. Its other caller is `Camera_Update`. Unit fields `+0x112` is `UNIT_FIELD_BYTES_1` (index 6 +
0x44) byte 2, the visibility flags; 0x02 is AzerothCore's `UNIT_VIS_FLAGS_CREEP`, which stealth sets
(`object::isCreeping`). openwow: our player on a server path plays Fly for a flying spline, else Run as before;
remote units on a spline have no movement flags in our estimate, so the spline's flags are not read for them.

So **a strafe, straight or diagonal, plays run or walk**; the model turns towards it (below). The ids were checked
with `owtool dbc dump AnimationData --csv` (119 StealthWalk, 135 Fly, 143 Sprint).

**Standing, the chooser's fallback 0x0071E340** (after every other source of `CGUnit_C_ChooseAnimation` 0x00724500,
the stand state included): a passenger seated (`+0xF60 +0x14` state 3) whose seat has a ride animation
(`0x00747B20` not 0x1FA) keeps it; so does a unit with `+0xA38 & 0x800004` (JumpEnd playing, or 0x800000: a flying
unit's JumpStart, set by the move-event handler `0x0073ED10` for event 0x346); with argument 0 (the chooser's call)
a playing animation of BehaviorID 0x1D0 (464 Settle) is the idle itself (`0x0071E386` returns the animation id the
BehaviorID lookup kept in EDX); else **41 SwimIdle while the flags (`+0x7CC`) have Swimming
or Flying (0x2200000)**, 120 StealthStand for unit fields `+0x112 & 2`, 193 Hover (`0x0071C6C0`) or 0 Stand. So a
unit flying on foot hovers in SwimIdle and flies with the Swim set (T-0318; openwow: `idleAnimation`, for our player
and, after the stand state, remote units). `0x0071C6C0` answers Hover for: a moving spline (not NoSpline) with
Flying; unless the spline has Falling, MovementFlags2 & 4 or DisableGravity 0x400; and Hover 0x40000000.

**Turning in place, 0x0071E180** with `0x0071DE90`: the unit turns when its flags have TurnLeft/TurnRight (0x30) or
`+0xA38` has 0x800/0x1000 (its model catching up, below), unless `0x0071C720` says no, the unit's vehicle kit
(`+0xF5C`, with a Vehicle row at `+0xC`) passes `0x007571C0`, the model plays one of the animations below, or
`+0xA38 & 0x40000C`. TurnLeft or 0x800 plays 11 ShuffleLeft, else 12 ShuffleRight.

`0x0071C720` has `0x0071C6C0`'s shape: a moving spline with Flying says no; unless the spline has Falling,
MovementFlags2 & 4 and DisableGravity 0x400 say no; then 0x42200000 (swimming, flying, hovering).

The animation tests take the **BehaviorID** (AnimationData `+0x18`, `0x1FA` without a row; `AnimationData_BehaviorId
0x007176B0`) of `CGUnit_C_CurrentAnimation 0x00717260` (the model's playing animation, -1 without a loaded model), so
the flying variants count with their ground ones (`ow::world::animationHoldsTurn`, `World::unitAnimationBehavior`):

| Test | BehaviorIDs |
|---|---|
| `0x0071D940` the emotes | 60-74, 76-78, 80-84, 113, 136-138, 178 (DruidBearMaul), 185, 186, 195 |
| `0x0071D380` the spell casts | 2 Spell, 32 SpellCast, 33 SpellCastArea, 53 SpellCastDirected, 54 SpellCastOmni |
| `0x0071DA20` thrown | 107 AttackThrown, 111 HoldThrown, 112 LoadThrown |
| `0x0071DA60` bow | 46 AttackBow, 105 LoadBow, 109 HoldBow |
| `0x0071DAA0` rifle | 49 AttackRifle, 106 LoadRifle, 110 HoldRifle |

`VehicleKit_HoldsTurn 0x007571C0(kit)` (T-0543, `ow::world::vehicleKitHoldsTurn`): kit `+0x58 & 0x4000000`, or the
Vehicle row's flags (`+4`) & 0x10000 with the unit's `+0xA38` bit 10 or `+0xFA4 != -1`:
- kit `+0x58` is a bitset of the vehicle's animation bone slots (`0x00756CD0` tests, `0x00756F80` sets `1 << slot`; a
  slot over 0x22 becomes 0x1A, and 0x1A, bit 26, is the whole model, played on slot -1). The seat animations the
  vehicle itself plays set it: VehicleRideAnimLoop (VehicleSeat `+0x8C`, its bone `+0x98`) for a seated passenger
  (state 3) with seat flag 0x20000 (`0x007489C0`), VehicleEnterAnim (`+0x84`/`+0x90`, flag 0x400000) and
  VehicleExitAnim (`+0x88`/`+0x94`, flag 0x80000, or 0x40000 when `+0x7D0 & 0x40`) in `0x0074BE10`; `0x00757280`
  clears them. While bit 26 is set `CGUnit_C_PlayAnimation` plays nothing for the vehicle (`0x00756C90`). openwow plays
  none of these vehicle-side animations yet, so `VehicleKitState::seatAnimation` is always false.
- `+0xA38` bit 10 (0x400): `0x00715AF0`, called only from `Spell_C_PlayPrecastKit 0x007FA2E0`, cleared at the cast's
  end (`0x0072E430`, `0x0072ED80`): a precast kit plays. `+0xFA4`: the kit animation `CGUnit_C_PlayKitAnimAndProcs
  0x0073B140` stores, -1 for none (the constructor, `CGUnit_C_RebuildModel`, `0x0073BBD0`). openwow: a spell
  animation of the unit (`SpellVisuals::animationOf`).
- The same test also keeps the move-event handler `0x0073ED10` from playing JumpStart (events 0xBB, 0x346) and Fall
  (0xF0) for the unit; openwow's remote units play neither.

`+0xA38 & 0x40000C`: `CGUnit_C_PlayAnimation 0x007385C0` -> `0x00737EF0` sets bits by the BehaviorID it starts (39
JumpEnd 0x4, 127 Birth 0x8, 201 Submerge 0x400000; also 192/200 LiftOff/Land 0x40000, 121 0x80000, 0x1CA-0x1CC
0x2000000), and the animation-ended callback `0x0073B510` clears 0x4, 0x8, 0x400000 when those end (`0x0073BBD0` too).
openwow reads the playing animation instead (`turnAnimation`); `World::unitAnimationBehavior` answers 0x1FA for a
one-shot that has played out, as the client has moved on from it by then.

## The model yaw (in the unit update 0x0073DAB0)

`CGUnit_C`: `+0xAA0` facing, `+0xA94` the model's yaw, `+0xA98` its velocity, `+0xA9C` a weight 0..1, `+0xABC` the
time (OsGetAsyncTimeMs) the facing was last set, `+0xA38` bit 0 "the facing turns by keys or the mouse". The yaw
only lags on a model with key bone 4 (SpineLow) or 6 (Head): `0x0073E840` (model loaded) sets `+0xA38` 0x80 / 0x100
from `CM2Model_HasKeyBone 0x008264B0`.

Per frame:
1. Dead, a vehicle seat, swimming or flying, or neither key bone: yaw = facing, velocity and weight 0.
2. Not strafing: standing still (flags & 0x1003 == 0) the weight rises by 2.5/s (`0x009EDCE8`); moving, it falls
   by 2.5/s and the spring (`0x00719660`) pulls the yaw to the facing; at 0 the yaw snaps to it.
3. Strafing: weight 1, the spring pulls the yaw to facing + offset: pi/2 for a pure strafe, pi/4 with forward or
   backward; negative (to the right) when flags & 6 is 6 (backward-left) or 0 (a strafe right).
4. `delta = wrap(facing - yaw)`; at 0.001 or more: past pi/2 the excess is taken at once; not strafing and bit 0
   clear, the yaw also catches up by `min(|delta|, (now - +0xABC) ms * 0.001 * turnRate * 8)`.
5. The rest `|wrap(facing - yaw)|` (below 1e-5: nothing) is twisted back: key bone 4 by `min(rest / 2, pi/4)`, the
   whole rest only for our player (guid `0x00CA1238`) while a click-to-move action is on (`g_clickToMoveAction`
   `0x00CA11F4` not 0xD, none; T-0382 read this backwards); none on a mount; key bone 6 by
   `min(what is left, pi/4)`, about z with the sign of `delta` (`0x004C3460`, `CM2Model_SetBoneOverride 0x008272F0`).
6. Not moving (flags & 0x2E0100F == 0), not our player or our player's `+0x18E0` zero (the loot window's guid:
   `CGPlayer_C_IsLooting 0x0071B6B0`, `Session::lootGuid`), and vtable `+0x138` 0 (not read; openwow uses stand
   state 0): a catch-up step over 1e-5 sets `+0xA38` 0x800 (left), under -1e-5 0x1000 (right), and the animation is
   chosen again when it is not the shuffle already and `0x0071DE90` says the unit turns.

**The spring, 0x00719660(target):** first the yaw is kept within 1.5704 (`0x00A34BBC`) of the facing and wrapped;
then with `x = dt * 20`, `e = 1 / (1 + x + 0.48 x^2 + 0.235 x^3)`, `c = yaw - target`, `t = (c * 20 + vel) * dt`:
`yaw = (c + t) * e + target`, `vel = (vel - t * 20) * e`, and finally `yaw = yaw * w + (1 - w) * target`.

**The facing setter, 0x00735F60**, runs for every unit every frame, after the unit update: `Camera_Update` ->
`0x00604490` for the camera's unit, `WorldFrame_Update 0x004FA5F0` -> `0x00739630` -> `0x007395C0` for the others.
With turn flags or mouse steering (`InputControl_IsMouseSteering 0x005FA6B0`) it sets bit 0, else it clears it and
stamps `+0xABC`. So the catch-up in step 4 is one frame's time x 8 x the turn rate (0.43 rad at 17 ms), and only
starts the frame after a turn by keys or the mouse ends: while turning, the legs trail up to pi/2 behind and the
spine and head carry the rest.

**The bone override:** `CM2Model_SetBoneFlags 0x008265E0` (flag 0x80) and `0x008272F0` keep a matrix at the bone
record's `+0x88` (records 0xAC bytes). `CM2Model_AnimateBones 0x0082F0F0` builds the local matrix as scale x rotation,
then multiplies the override on the right (`0x004C2370`, row vectors), adds pivot + translation and subtracts the
pivot: in column-vector terms `T(pivot + t) * O * R * S * T(-pivot)` (`ow::world::computeBoneMatrices`, `extra`).

**Vehicles in the unit update** (T-0543): step 1 also holds for a unit whose kit's Vehicle flags (`+0xF5C +0xC +4`)
have 0x200 or 0x1000 (162 rows have 0x1000, 51 have 0x200: siege tanks, turrets, the Storm Peaks' Frostworgs and
frost giants) and for a passenger boarding or leaving (`+0xF60 +0x14` state 2 or 5; openwow seats passengers at once,
so it has no such state). With 0x200, after the twist, `0x0073E273` sets key bone 4's override to a turn about y by
minus vtable `+0x14C` (`0x006E6FC0`: `+0x7AC`, CMovement `+0x24`, the unit's pitch, which `GetUnitPitch` and
`VehicleAimGetAngle` read); the yaw is the facing then, so there is no twist on that bone to replace
(`UnitModelYaw::Result::spinePitch`). openwow takes the pitch of the unit's last MovementInfo, 0 when it carried none,
and for a vehicle we drive keeps 0 (the aim angle, T-0460).

## Not done

Vtable `+0x138`, and the one-frame lag of `+0xAA0` behind the movement facing. Remote units on a server spline have no
flags; they keep the walk/run-by-path-speed choice. The vehicle-side seat animations (kit `+0x58`), a passenger's
boarding states, and our own player as a vehicle (its kit is not read for `PlayerController`).

## Checked against the original (T-0543, 2026-11-25)

The original (hook, `OWUNIT <guid> <offset> [count]` sampled from a Lua OnUpdate every frame, docs/re/hook.md) at
(7290, -2500, 760) in the Storm Peaks, Owcastbar as GM: Frostworg `0xF1500072AE0044D3` has a kit (`+0xF5C` non-zero)
whose row is Vehicle 177 (`0xB1`), flags `0x21027`. Over 1200 frames it moved in 384 and showed 74 facings, and
`+0xA94` (the yaw) equalled `+0xAA0` (the facing) in every frame with `+0xA9C` (the weight) 0. Our player there (no
kit) turning by keys for 30 frames: up to 1.517 rad of lag, weight 1. openwow as Owbot at the same spot (a temporary
log in `unitPose`): 21 vehicle units with flags `0x21027`/`0x1027`, the same worg among them through 21 facings, yaw
always the facing. The 0x200 pitch twist and the 0x10000 spell-kit hold were not seen live (no pitching or casting
vehicle at hand); doctests only.

## Checked against the original (T-0382, 2026-11-12)

The original (hook, `tools/orig-lua.sh` `StrafeLeftStart()` etc., `tools/orig-capture.sh`) and openwow side by side at
Northshire (-8913, -136, 81): a strafe left/right runs with the hips and legs turned a quarter towards the motion and
the shoulders kept forward; forward-right runs turned an eighth; backward-left walks backwards turned an eighth; a key
turn twists the body with the legs trailing, and they catch up after the release. Our client showed the same for our
player and for the original's Owtwo as a remote unit.
