# Mounts (T-0517)

How the client draws a unit on its mount, names it, frames its camera, and takes it off. Ours: `app::MountRig`
(mount_rig.hpp), `Scene::setPlayerMount` / `placePlayerUnit`, `ObjectPresenter` (other units), `Session::mountDisplay`
/ `cancelMountAura`, `M2Renderer::attachRider`.

## The model swap

`UNIT_FIELD_MOUNTDISPLAYID`'s callback `0x007419C0` calls `0x00740450(display)`, which acts only when the value differs
from the unit's `+0x9C0`: the old mount goes (`0x0073D940`), `+0x9C0` takes the value, and `0x0073D5D0` builds the new
one:

- CreatureDisplayInfo (`0x00AD34C8`) -> CreatureModelData (`0x00AD3510`) ModelName (+8), loaded as a new CM2Model
  (`0x0081F8F0`) with the display's textures (`0x004E7790`); `+0x990` = the display's CreatureModelScale (+0x10).
- `CGObject_C_SetModel(mount)`: the mount becomes the unit's model (`+0x98C`); the unit's own model (`+0xB4`) is the
  rider.
- The rider hangs on the mount: `CM2Model_AttachToParent(rider, mount, 0, 0, 0)` (attachment 0, through the lookup
  table); the mount takes the rider's old parent (a vehicle seat or transport). The rider's matrix is a scale by
  `1 / +0x990` (`0x004E26F0`) so it keeps its own size.
- A loaded mount without attachment 0 logs `MOUNTDISPLAYIDNOMOUNTATTACHMENT|%d` (`0x0073E840`).

## Animations

`CGUnit_C_PlayAnimation` (`0x007385C0`) with a mount (`+0x98C` set): the mount plays the chosen animation, mapped
through AnimationData's fallback chain against the mount model (`0x007176F0`); the rider plays `+0xB7C` mapped against
its own model whenever its current animation's BehaviorID (`0x007176B0`) differs. `+0xB7C` is 91 ("Mount") from the
constructor (`CGUnit_C_Ctor @ 0x0073F660`) and on aura removal (`0x0071E9F4`); an aura can set another (`0x00724ACF`, not read yet).

## Animation fallback (T-0529)

`CGUnit_C_MapAnimation` (`0x007176F0`) maps every animation a unit plays onto one its model has, over
AnimationData.dbc (in memory: +0x14 Fallback, +0x18 BehaviorID, +0x1C BehaviorTier). The unit's behaviour tier is
UNIT_FIELD_BYTES_1 byte 3, copied to `+0xB80` by `CGUnit_C_PostInit` (`0x0073FCC0`) and on changes by `0x0073AF00`
(which plays ToFly 458 going up from tier 0 and ToGround 460 coming down). For that tier:
1. `0x00717540`: the animation's variant for the tier (on the ground the row at that index when it is its own tier-0
   behaviour; an animation already of a tier, itself; else the row whose BehaviorID is the animation at this tier);
   kept when the model has it;
2. else the next id down the Fallback chain (each id once, ids up to 0x1F9), from 1;
3. when the chain ends, the tier's Stand (`0x00717600`: BehaviorID 0 at that tier) when the model has it;
4. else the parent tier (`0x00A349B4`: 2 -> 3, the others -> 0) and again from the requested animation.
Flying (tier 3) rows are 229..505 (FlyStand 229, FlyWalk 233, ...). The swings go through it too: Attack2HL
19 -> 18 -> 17 -> 16, AttackOff 87 -> 88 -> 16, AttackUnarmedOff 117 -> 87 -> 88 -> 16, Attack1HPierce 85 -> 17.

openwow: `world::AnimationMap` (`M2Renderer::setUnitAnimation`, `unitSwingAnimations`), the tier from
`ObjectPresenter::placeModel`. Not done: the ToFly/ToGround one-shots and a mount's own tier (its rig plays at tier
0); a model without Stand ends at the ground tier (the client would loop).

## The name

`CGUnit_C_GetNamePosition` (`0x0071FEF0`) asks the unit's own model (`+0xB4`, the rider) for its posed attachment
0x1D while mounted (`+0x9C0 > 0`, not `+0xA30 & 0x10000000`) when the model has one, else 0x12 (disassembly: `MOV
ECX,[ESI+0xB4]` before both `0x008273D0` tests). T-0380 had read 0x1D from the mount's M2 in bind pose; that was the
wrong model and is gone.

## The camera

On the swap the camera is retargeted (`0x005186A0` -> `0x004F6F50` -> `0x006066E0`), which recomputes its heights
(`0x00604E00`): the standing pivot height `+0x150` is the rider's attachment 0x11 height; mounted, it loses the
difference between the rider's Stand and Mount sequence tops (bounds max z, `0x0082CED0`) and gains the mount's
attachment 0 height times the unit and mount scales. `0x00604640` picks `+0x14C/+0x150/+0x154` (close, standing,
swimming) plus a CVar offset as the target, and `0x00603D30` eases `+0x128` towards it (`cameraHeightSmoothSpeed`).
Ours keeps its fixed eye height for the rider part and adds the mounted terms (`MountRig::cameraLift`); no easing.
Measured (Owcastbar, Brown Horse 2404, human male): original pivot 1.8643 standing, 2.7146 mounted (+0.850);
ours +0.886 (saddle 1.8657, Stand top 2.1292, Mount top 1.1494).

The camera's pivot also keeps at least 0.75 times the unit's collision height (`+0x854` = CMovement (`+0x788`)
`+0xCC`), which `SMSG_MOVE_SET_COLLISION_HGT` (0x516) sets: `Unit_HandleForcedMove` reads a packed guid, u32 counter
and float, queues move event 0x3A (`0x006EE760`); `CGUnit_ApplyMoveEvent` stores it (`0x006E9600`) and acks with
`CMSG_MOVE_SET_COLLISION_HGT_ACK` (0x517), the speed-ack layout with the height in place of the speed. Ours stores
the last height on `Session` and sends that 41-byte ack (T-0521); the camera pivot and collision code still use
their existing constants rather than this value.

## Dismounting

`Dismount()` (`0x0051D170`): the player, unless its vtable `+0x128` says no, then `0x007412E0`: not on a taxi
(UNIT_FLAG 0x100000); `CMSG_CANCEL_MOUNT_AURA` (0x375, no body); the mount comes off at once (`0x0073D940(1)`,
`+0x9C0 = 0`) unless a vehicle state holds it back (`+0xA30 |= 0x10000000`). Turning the mount spell off
(`Spell_C_TurnSpellOff` 0x00802F80) also takes the model off at once (`0x00740450(0)`). The field's later change to 0
does nothing (`0x00740450` compares). `IsMounted()` (`0x006125A0`): 1 while `+0x9C0 > 0` and not `+0xA30 &
0x10000000`.

## Verified (2026-11-23)

Owcastbar, `CallCompanion("MOUNT", 1)` (Brown Horse) at (-8935, -128), ours next to the original (captures in the
T-0517 log): the horse drawn with the rider in the Mount pose, the camera pivot within 4 cm, the name over the rider
within a few pixels, `IsMounted()` 1, after `Dismount()` nil at once and the rider standing again; another player's
mount drawn from Owplain's client. The rider's seat checked from the side (T-0526): both clients mounted as Owcastbar
at (-8935, -125) facing north, `FlipCameraYaw(90)`: the rider sits on the saddle at the same place in both
(`.re-cache/T-0526/self-pair2.png`; the attached child's matrix is the parent bone times the attachment's translation,
0x00830DC0, as ours). An earlier three-quarter view had suggested the rider sat forward; it did not.
