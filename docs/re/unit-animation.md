# Unit animation: CGUnit_C_PlayAnimation's split (T-0630)

A unit's model plays on two parts: the **whole model**, and the **key bone set**, meaning the unit's key bone
(`CGUnit_C +0xB84`, 4 = SpineLow for characters) and the bones under it. `CGUnit_C_PlayAnimation 0x007385C0`
decides what each part starts, and `CGUnit_C_StartAnimation 0x00737EF0` starts it. Decompiles:
`.re-cache/t0632/playanim.c`, `startanim.c`, `pa-helpers*.c`. Code: `src/world/src/unit_split.cpp`
(`animationSplits`, `splitAnimation`, `upperAfterEnd`), `M2Renderer::playSplit`, and
`ObjectPresenter::splitPose`/`splitSelf`.

## PlayAnimation

1. Map the animation (`CGUnit_C_MapAnimation`, unless flags & 4). `FUN_007173F0` reads the current records:
   `local_f4` for the whole model and `local_114` for the key bone set (-1: none, so it follows the whole model).
   `current` is the key bone set's animation, else the whole model's.
2. Set the speed. It is 1.0, except for a movement animation (`0x00714E80`) on a moving unit, where it is the move
   speed over the sequence's. Swings and emotes always play at 1.0.
3. **The split rule** `0x00723E30(next, current)`. It never splits for a death-like `next` (`0x0071DDE0`). It
   splits when one of these holds:
   - `next` may play on the upper body (`0x0071D800`) and the unit is turning, moving (move flags `0x2E000FF`),
     airborne, or not standing, or `next` is a ready animation (`0x0071DAE0`) while the unit has a mount display
     (descriptor `+0xFC`: the descriptor at `+0xD0` starts at the unit fields, so this is `UNIT_FIELD_MOUNTDISPLAYID`;
     read live, `+0xE0` held BASEATTACKTIME's 1900);
   - a jump animation follows a combat or ready one;
   - a combat animation plays while falling (`0x1000`);
   - a precast plays while moving.

   It does not split for:
   - a jump end (BehaviorID 39/187);
   - a sit-down or stand-up (133/134) outside the standing states;
   - a precast, channel or melee target while only strafing or turning.
4. Which part plays what (`splitAnimation`):
   - **Whole model only:** a special attack (`0x0071D550`), a death-like animation, or `+0xA38 0x20000`.
   - **Mounted:** the rider's key bone set takes what may play there and is not a mount behaviour (`0x0071D6B0`);
     the rest is MountRig's (docs/re/mounts.md).
   - **EmoteEat (0x3D):** always on the key bone set (`0x00738B84`).
   - **EmoteWork (0x3E)** while swimming or flying: on the key bone set, and the whole model starts nothing.
   - **Split:** the key bone set plays `next` in two cases: an emote other than Dance, or a current animation that is
     no combat/ready/spell one while the stored sheath state is not 2. It also plays `next` when `next` is not
     movement, ready or Stand; then a swimmer or flier standing still plays SwimIdle on the whole model. Otherwise
     the whole model plays `next`, and the key bone set either keeps its own animation or takes the whole model's
     with its time.
   - **No split** (`0x00738FF0`):
     - a movement `next` over a combat or spell whole model: the key bone set takes the whole model's animation and
       the whole model plays `next`;
     - a ready, Stand or spell-prep `next` over a combat or spell key bone set: the whole model takes the key bone
       set's animation and the key bone set follows it again;
     - otherwise the whole model plays `next`.
   - **A state kit's animation** (`FUN_0071E400`: a kit whose instance has flag 0x1000, not 0x800000, and not a
     mount aura) replaces `next` on every part, except for a death-like `next`.
5. Start the parts in order, key bone set first. A start of the animation a part already plays only sets its speed;
   -1 starts nothing. Then `CGUnit_C_SheathForAnimation 0x00738180` runs (docs/re/character.md).

## The key bone set's end

`CGUnit_C_OnModelAnimationEnd 0x0073BBD0` with the key bone calls `0x00737BD0`, which plays
`CGUnit_C_ChooseAnimation`'s choice on the key bone set when:
- that choice may play there;
- it still splits from the whole model;
- and it differs from the whole model's.

Otherwise the key bone set follows the whole model again. Not modelled: the vehicle seat parts (`+0xF60`, `+0xF5C`),
the player's `+0x1944`, and the key bone set's cross-fade.

## The ready stance (T-0631)

`CGUnit_C_EmoteStateAnimation 0x0071E0D0` is the chooser's source for a unit with an **attack target** (`+0xA20`). It
comes after moving, looting (`0x00724280`) and a spell kit (`0x00724330`), and before turning and the stand state.
Its gate `+0xA38 & 0x60` practically always passes: the constructor sets `+0xA38` to 0x70 and every whole-model end
ORs 0x70 back in. With the priority mask's 0x20 it chooses:
1. the swing waiting in `+0xB88` (below);
2. SwimIdle (41) while swimming or flying (0x2200000);
3. else `0x00714DD0`'s stance, by the main hand's item when it is a weapon, else the off hand's: subclasses
   0/4/7/11/13/14/15/20 26 Ready1H, 1/5/8/12 27 Ready2H (26 while the off hand holds any item), 6/10/17 28 Ready2HL,
   anything else 25 ReadyUnarmed. Mapped like every animation, so a model without them stands in Stand.

The attack target is set by SMSG_ATTACKSTART on the attacker (`CGUnit_C_SetAttackTarget 0x00754FF0`, a thiscall on the unit)
and, for us, by `ClientServices_SendAttackSwing 0x006E2610` as CMSG_ATTACKSWING goes out (then RefreshAnimation, so
we stand ready at once). SMSG_ATTACKSTOP clears it (`0x00756770`); SMSG_ATTACKERSTATEUPDATE does not set it.

**A swing over a swing:** `CGUnit_C_PlayAnimation` (0x007387AF), with `+0xA38 & 0x20`, does not start a combat
animation (`0x0071D590`) while a combat one plays. It sets the playing part's speed to 2.0 (`0x00735CC0` ->
`0x00827000`, 0x00A4040C) and stores the new one in `+0xB88`; any other play clears `+0xB88`. At the end the chooser
plays it if the unit still has an attack target and nothing ahead of the source chose (moving drops it).

The ranged stance (`0x00714F90`: auto shot `+0xA38 & 0x200` at sheath state 2, ReadyBow 105 / ReadyRifle 106 /
ReadyThrown 112 / 111 by the ranged subclass) comes after turning and is not implemented.

openwow: `readyAnimation`, `M2Renderer::unitReadyAnimation` (a creature's stance follows its model's swing, as its
swings do), `PlayerController::setReady`/`setAttacking`/`swing`, `ObjectPresenter::unitPose`/`startSwings`.

Live (Owshield, Grandmaster's Training Dummy, 2026-12-08, `.re-cache/t0630/orig-dual.txt`, dual-wielding a 1.9 s
sword and a 2.6 s one): 26 on the whole model at the attack start (before the first packet); a packet late in a
swing starts its swing about half the remaining time later (925 ms into Attack1H: AttackOff 36 ms later; 853 ms:
61 ms; 111 ms with ~445 ms: 445 ms); of two packets during one swing the later one plays; 26 again when nothing
waits; Stand after the attack stops. Not explained: several swings end 1.33-1.59 s after their start although
HumanMale's Attack1H (82/83) and AttackOff (85) are 1000 ms, and a packet early in a swing then gives a later start
than half the rest.

## openwow

- `M2Renderer::setUnitAnimation` is a PlayAnimation once the presenter has given the unit a `SplitUnit`
  (`setUnitSplit`). The per-frame chooser's repeats are deduplicated (the client plays a choice only when it
  changes).
- Explicit plays (text emotes, kit starts) use `playUnitAnimation`, which plays a repeat too.
- An animation sent to the key bone set counts as finished when that set no longer plays it
  (`unitAnimationFinished`). A start still waiting for its keys already counts as started (`layerStarted`, and the
  whole model's pending start).

## Live comparison (2026-12-08)

Recipes are in `.re-cache/t0630/`. The hook logs `anim start` lines from `CGUnit_C_StartAnimation` with
`OW_TRACE_ANIM` (docs/re/hook.md); ours logs `m2: split` with `-v`.

| Case (Owcastbar unless said) | Original | openwow |
|---|---|---|
| /eat, then /drink, standing (via SMSG_EMOTE: `0x00724410` refuses to play them locally while standing) | key bone set 61, whole model keeps Stand | the same (the repeat was missing before `playUnitAnimation`) |
| /wave standing | whole model 67 | the same |
| /wave, /eat while running (played at once, locally) | key bone set 67 / 61 over Run (5) | the same |
| Frost Armor while running / standing | key bone set 54 / whole model 54 | the same |
| Owshield (sword and shield) swinging at a dummy | whole model 26 at the start, 17 per SMSG_ATTACKERSTATEUPDATE, Ready1H (26) between swings | the same (before: 26 on the key bone set, a misread `+0xFC`) |
| Owshield dual-wielding (sword, sword) | a swing during a swing waits for its end; the later of two plays | the same |
| Kobold Vermin (6) swinging at Owcastbar | (not traced) | Attack2H per packet, its stance mapped to Stand between |
| Grimand Elmore's gossip (npc_text 7055: Talk, Bow) | key bone set 60 while turning to us (ShuffleRight 12), whole model 66 ~2.5 s later | whole model 60 (not turned to us), whole model 66 ~2.5 s later |
