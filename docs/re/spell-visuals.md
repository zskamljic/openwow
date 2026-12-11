# Spell visuals

How the original client makes a spell visible: the kits of `SpellVisual.dbc`, what plays when,
and where each model goes. Packets: docs/protocol/spell.md. Our code: `src/app/spell_visuals.*`
(the kits), `src/world` (`World::addModel` / `attachModel`, particles) and
`PlayerController::setSpellAnimation`. Found for T-0126.

## The tables

`Spell.dbc` names up to two `SpellVisual` ids (`kSpellVisual0`; the second is not used here). A
**SpellVisual** (reader `0x008B93F0`, 32 u32s) lists the kits for each moment of a cast:

| field | when |
|---|---|
| PrecastKit (+4) | while the cast runs (`Spell_C_PlayPrecastKit` `0x007FA2E0`, kit kind 4) |
| CastKit (+8) | when the spell goes off |
| ImpactKit (+12) | on each target the spell reaches |
| State / StateDone / Channel kits | auras and channels (not played by us yet) |
| HasMissile (+28), MissileModel (+32) | a `SpellVisualEffectName` that flies from caster to target |
| CasterImpactKit / TargetImpactKit (+56/+60), area kits (+92..+100) | not played by us yet |
| MissileCastOffset / MissileImpactOffset (+104/+116) | 3 floats each (zero for Fireball) |

A **SpellVisualKit** (reader `0x008B9120`, 152 bytes) is an animation plus the models to hang
on the unit. A **SpellVisualEffectName** (7 columns, 28-byte rows, checked by its loader) is a
name and a model path (`.mdx`, read as the `.m2`) with a scale.

## The kit player (`CGUnit_C_PlaySpellVisualKit` `0x00745230`)

Every effect field of the kit is passed to `0x00744790` with an **M2 attachment id** as its first
argument. The ids are the attachment table's own (`HumanMale.m2` has 0..22, 26..38 and 47..49;
`Kobold.m2` has 0..2 and 15..22, plus 34):

| kit field | attachment | name |
|---|---|---|
| HeadEffect (+0x0C) | 20 | Head |
| ChestEffect (+0x10) | 34 | Chest |
| BaseEffect (+0x14) | 19 | Base |
| LeftHandEffect (+0x18) | 21 | SpellLeftHand |
| RightHandEffect (+0x1C) | 22 | SpellRightHand |
| BreathEffect (+0x20) | 17 | Breath |
| SpecialEffect[0..2] (+0x2C..+0x34) | 23, 24, 25 | Special1..3 |
| WorldEffect (+0x38) | - | a model placed in the world at the unit (`0x006F7C40`) |
| Left/RightWeaponEffect (+0x24/+0x28) | ? | through a virtual call (vtable +0x100), not read yet |
| SoundId (+0x3C) | - | a SoundEntries id, played when the kit is placed (below) |
| ShakeId (+0x40) | - | a camera-shake id (`0x007FA620`), not implemented |

The kit's `AnimId` (+8) is the animation the unit plays: for Fireball (visual 67) the precast kit
30 has 51 (ReadySpellDirected) and `Fire_Precast_Hand` on both hands; the cast kit 38 has 53
(SpellCastDirected) and `Fire_Cast_Hand`. The impact kit 286 has 9 (CombatWound) and
`MoltenBlast_Impact_Chest` on the chest. The missile is `Fireball_Missile_Low` at Spell.dbc's speed
(24 yards/s).

**Most effect models have no geometry**: `Fire_Precast_Hand.m2` and its kind have an empty skin (48
bytes) and only particle emitters. A loader that drops meshless models silently shows nothing at all,
which is what ours did before T-0126.

## A kit's sound (T-0150)

- `CGUnit_C_PlaySpellVisualKit` `0x00745230` reads `SpellVisualKit +0x3C` and passes it through
  `FUN_004C5BF0` `0x004C5BF0`: `FUN_004CC180(soundId) != 0 && *(runtime + 0x3C) & 0x200` (SoundEntries'
  loop-on-a-channel flag) sets kit flag `0x1` before the vtable +0xFC call. `ShakeId (+0x40) > 0` sets `0x10`.
- `CGUnit_C_PlayKitAnimAndProcs` `0x0073B140` (vtable +0xFC) hangs the effects, applies the CharProcs and
  only then, after testing `flags & 0x400` and `kit + 0x3C`, calls `FUN_006F7E40` at `0x0073B4C2`. The
  disassembly there gives the stack as (sound id, 0, kit flags, explicit position or 0, unit, caller param).
  `0x00745230` sets `0x400` for an effect placed at an explicit position (`0x006F7C40`), which suppresses
  the sound and the shake at that site.
- `FUN_006F7E40` `0x006F7E40` links a sound-play object onto the unit (`+0x2A`), stores the unit's position,
  and calls `SoundInterface2_PlaySoundKit` `0x004C6A40` at `0x006F7F97` with the SoundEntries id, that
  position and a play-params struct initialised by `FUN_004C5990` `0x004C5990` (category `0` = SFX, file
  pick mode 2, volume 1). When the listener position matches the sound's x/y (`0x006F7F56`..`0x006F7F75`)
  the category becomes `2` (AMBIENCE) and a play-params field becomes `0x6E`; the reason for that field was
  not decompiled.
- openwow reads `soundId` into `SpellKitData` and calls it from `SpellVisuals::playKit` only when the kit is
  actually placed (a kit waiting for its models is silent); `main.cpp` binds the callback to
  `SoundSystem::playGameKit`, which uses the client's SoundEntries loop flag. Not reproduced: positional
  sound, rolloff, the listener category switch, and the explicit-position `0x400` suppression. `MissileSound`
  (`SpellVisual +0x2C`) is a separate item: `Spell_C_HandleSpellGo` `0x0080E1B0` and
  `Unit_GetMissileCastPoint` `0x00720BF0` read other fields, but no playback site for `+0x2C` was identified.

## Missiles (`CMissile`, Missile_C.cpp, T-0150)

**Queued, then released by the cast animation.** `Spell_C_HandleSpellGo` `0x0080E1B0` calls `0x00733E20` per unit
hit: it builds a `CMissile` (`0x00702B10`) on the caster's queue (`CGUnit_C+0x9EC`, queued at `+0x9E8`):

- model: SpellVisual MissileModel (+0x20) through SpellVisualEffectName (scale at +0x10); -1/-2/-3 the caster's
  weapon models (`0x00732400(0/1/2)`), -4/-5 `0x00732100`, 0 an item display; none: `Spells\ErrorCube.mdx`. Alpha 0
  while the caster's animation has behaviour 0x31/0x6A/0x6E.
- speed: Spell.dbc's; destination attachment `g_missileAttachmentIds[MissileDestinationAttachment (+0x28)]`
  (the raw value when SpellVisual flags (+0x34) & 0x200); MissileImpactOffset (+0x74, y negated) beside it.
- follow ground: FollowGroundHeight/DropSpeed/Approach (+0x44/+0x48/+0x4C) × 0.001 (height at least 0.25, drop
  speed at least 0.01, approach held to 0..1), FollowGroundFlags (+0x50) (bit 1 sets missile flags 0x7800).
- MissileMotion (+0x54): flags 0x3800, its script compiled (`0x006FF0A0`), and MissileCount copies
  (`0x00702B60`, SpellMissileMotion +0x10, index and count kept per copy).
- SpellVisual flags & 4: released at once.

The unit tick `0x00734390` releases the queue (`0x0072DF00`): at the point the model event handler `0x00732650`
stored (`0x00715A50`) when the animation passed `$CSL`, `$CSR` or `$CST` (the event's world position), or `$BWR`
(attachment 0x23 with a bow animation, 0x24 with a rifle one); else 2000 ms after it was queued; else at once when
the caster's animation (`+0xFA4`) is not a spell cast one (`0x0071DCC0`: AnimationData_IsSpellCast, behaviour 0x6B,
0x2E or 0x31). Each missile leaves from `Unit_GetMissileCastPoint` `0x00720BF0` (MissileAttachment +0x40 with
MissileCastOffset) when it has one, else from the given point. M2 events fire in `0x00830FB0`: when the playing
sequence's time passes one of the event's keys (a global-sequence event uses key array 0).

**Launch** (`0x007022D0`): totalDistance, three random numbers (rand1..3), the speed re-solved for the time already
spent (`(distance / speed) - elapsed`, at most twice the speed); the missile model plays animation 0x90 (144) at a
rate fitted to the flight; SpellVisual MissileTargetingKit (+0x58) plays on the target (kind 2) or at the
destination (kind 7); MissileSound (+0x2C) plays at the missile (category switch 0x6E when the caster or target is
the active player).

**Flight** (`0x007015D0`, every frame): step = dt × speed towards the destination (`0x006FF6D0`: the target's
destination attachment with the offset, or the target's position plus the offset with z + 0.75 × height × scale,
through the unit's matrix; a moving target is led by solving the intercept with its velocity; FollowGroundFlags 1+8
put z at the target's z + the follow height). Arrived when the remaining distance <= step: impact (`0x00703410`).
Follow ground (flag 0x4000, `0x006FFFC0`): the step (at most 50) is swept against the world (`World_Intersect`
0x111) up to 4 times, the missile kept FollowGroundHeight above what it hits, dropping by DropSpeed, and past
Approach it blends towards the destination (FollowGroundFlags & 4: towards the straight-line point). The model's
matrix (`0x00701230`): at the position, facing its travel direction (flag 0x800: from the last drawn position),
scaled by the effect scale; with a motion script (`+0x17C != -1`) the script's outputs move the model off the
line (`0x00700350`/`0x00700550` on the environment at 0x00ADA828). The motion progress (`0x006FFED0`) is
1 - remaining / start distance, never decreasing.

**Impact** (`0x00700700`): the model plays 0xBF (191) and is attached to the target's destination attachment
(it sticks), the sound stops; then the impact kit plays (`0x00700E20`).

**SpellMissileMotion.dbc** (204 rows): Lua bodies run per frame with `progress`, `time`, `missileIndex`,
`missileCount`, `distanceToFirePos`, `distanceToImpactPos`, `startDistance`, `totalDistance`, `rand1..3`, `spellID`
(table at 0x00ADA7C0) and set `transAngle`, `transMag`, `transRight`, `transUp`, `transFront`, `speedScalar`
(0x00ADA7F4...).

**Area targets** (`0x008022D0`, from SpellGo with a destination): InstantAreaKit (+0x5C) plays its BaseEffect
(+0x14) and WorldEffect (+0x38) at the destination (`0x006F7D60`); with a missile it flies to the point (no
target unit); without one ImpactAreaKit (+0x60) plays there after the delay.

## Camera shakes (T-0150)

A kit's ShakeId (+0x40) is a SpellEffectCameraShakes row (three CameraShakes ids); `0x0073B140` calls
`SpellKit_PlayShake` `0x007FA620` with the explicit position or the unit's (vfunc +0x2C) unless its last argument
is set. Each CameraShakes row goes to the active camera's list (`0x00606410` -> `0x00606330`, record 0x34 bytes:
type, direction, amplitude x 1/36 (0x00A3F854), frequency, duration, phase, coefficient, position, start time).
`Camera_Update` `0x00606F90` calls `0x00606970` with the eye (focus - forward x distance): per direction the
strongest live shake (t = elapsed + phase < duration; none past 80 yards from the eye, x 0.7^((d - 9) / 9) past 9,
`0x006004B0` with the CRT pow) becomes `0x005FE6C0`'s offset: sin(2 pi f t) x amplitude (type 1 x exp(-t x
coefficient)) along the camera target's facing (`0x00717E50`, through transports), across it, or up. The offset
is added to the focus that `Camera_Collide` gets. Ours: `SpellVisuals::cameraShake` into
`PlayerController::setCameraShake` (the pivot), one frame late since our spells update after the camera.

## Weapon effects (T-0150)

The kit player's CGUnit_C vtable +0x100 call is `0x0073A6C0`: LeftWeaponEffect (+0x24) on attachment 2 and
RightWeaponEffect (+0x28) on attachment 1, each only when the unit's CreatureModelData (`0x00717A20`) lacks flag
0x10 (39 creature models have it), and each puts the weapons away first (`CGUnit_C_SetSheathState(0, 1, 0)`
`0x00736D30`, fromServer 0: for the active player it **sends CMSG_SETSHEATHED**, T-0601 corrected "no packet")
unless the kit instance has flag 0x40000. It runs before the kit's animation (`0x00745931` before `0x00745D47`), so
the override reads the animation playing before it. Ours: `ObjectPresenter::kitSheathe` / `applySheath`; the
stored state and its other writers: docs/re/character.md "The stored sheath state". A kit's EmoteEat plays on the
upper body (`SpellVisuals::startKit`, `0x00738B84`).

## Impact kits and area kits (T-0150)

`0x00800D00(visual, onCaster)`: CasterImpactKit (+0x38) for the caster, TargetImpactKit (+0x3C) for any other unit,
either falling back to ImpactKit (+0x0C). Area kits (`0x006F7D60`): a kit at a point places its BaseEffect and
WorldEffect models there. A spell aimed at a point (`0x008022D0`) plays InstantAreaKit there at once; its missile
flies there carrying the go's hits and on landing (`0x00700E20`) plays ImpactAreaKit there and each hit's impact
kit (and the StateKit on a hit that has the aura); without a missile ImpactAreaKit plays at once.

## Character procs (`CGUnit_C_ApplyKitCharProcs` `0x007265C0`)

For each of the kit's four CharProc / CharParamZero..Three (3.3.5a use: 0 x745, 1 x335, 8 x130, 14 x93, 11 x90,
9 x55, 12 x37, 13 x36, 7 x24, 2 x21, 17 x14, 15 x7, 6 x6, 10/3 x2-3, 16/5 x1; 2, 3, 5, 7, 9, 10 have no case):

| proc | what |
|---|---|
| 0, 12 | an Effect_C (`0x006F8040`) and a chain/beam (`Math_TruncateToInt` 0x... -> `0x007FC950`) from the unit to its target(s) |
| 1 | drop the unit's colour nodes of the spell (`0x007178E0`), push an Effect_C with colour param0 \| 0xFF000000 on list +0xAFC (unit +0x2BF) |
| 6 | `0x007FA450`: a global colour (0x00D39798..) timed by the spell's cast time x param1 (+100 ms) |
| 8 | unit +0xB34 = param0 \| (param3 << 24), +0xB38 = param2 |
| 11 | an Effect_C (`0x006F80B0`) that plays the unit's (and its mount's) animation for param0 seconds |
| 13 | unit +0xB10.. = {now, param0 \| 0xFF000000, param2 x 1000, param1 x 1000}: a timed colour flash |
| 14 | the alpha node (above, "Unit alpha") |
| 15 | `CGUnit_C_FadeToAlphaTimed(display alpha x param0, param1, 500, param3, param2)` |
| 16 | an Effect_C (`0x006F9670`, type 0x13) from the spell's effect 6 / aura 0x4E |
| 17 | an Effect_C (`0x006F8650`) for the item param1 (DBCache ItemStats) |

## What we do, and what is left out

`SpellVisuals` plays the precast kit from `SMSG_SPELL_START` (cast time > 0) until the cast ends,
the cast kit at `SMSG_SPELL_GO`, then a missile to every unit hit (or the impact kit at once when the
spell has no missile). An effect that is not held by a state is removed after its model's animation
(0.5..3 s). The animations go through the presenter (other units) and the player controller (us)
while the unit stands; moving and swinging win.

**Effect models load off the main thread** (T-0156). `World::modelReady` has the world's model loader
thread read an M2, its skin and its textures into the file system's prefetch cache, the way the tile
streamer reads a tile's; placing the model then only parses and uploads it. A kit whose models are not
read yet waits (its animation starts at once) and is placed on the first frame they are: a precast for
as long as its cast lasts, anything else for at most 1 s, after which it is dropped (a missile that
waits that long is skipped and its impact plays). `SMSG_SPELL_START` asks for all of the spell's kits
and its missile, so a cast-time spell has them read before it goes off. Live with Fireball: the first
precast waited 161 ms, the first cast/impact kit 33 ms, later casts not at all.

Since T-0150: kit sounds; missiles as above (queued on the caster and released by its hand event, the cast
point and offsets, the destination attachment and offset, catch-up speed, InFlight/Impact, MissileSound,
MissileTargetingKit, SpellMissileMotion scripts and copies, follow-ground, leading a moving target, AdjustMissile
arcs, area missiles with their hits); caster/target impact kits; Instant/ImpactArea kits; camera shakes; weapon
effects with the weapons put away; state kits held per aura and StateDone kits; channel kits from
UNIT_CHANNEL_SPELL; CharProcs 1, 6, 11, 13, 14 and 15; SpellVisual[1] at violenceLevel < 2. Live (2026-12-01, our
client): Fireball's missile left on the cast animation's `$CSL` 361-450 ms after the go; `.aura 31256` held its
state kit 6820's model on the unit and `.unaura` took it away. No player Frost Armor or Ice Armor rank has a state
kit in 3.3.5a (only the NPC spell 31256), so the "Frost Armor ice" the ticket named does not exist for players.

Left (filed): CharProcs 0/12 beams (T-0593), 8 swing trails (T-0594), 16/17 (T-0595), and the missile details
listed in T-0596 (weapon-model missiles, targeting kits at a point, transports, InFlight rate, seat cast point).

## Unit alpha (T-0412)

A unit's model alpha is its display's opacity times the alpha of the newest state kit with a CharProc 14 among its
auras, faded to (`ow::app::AuraFades`; an invisible player at half alpha: spell 44856, SpellVisual 7964, state kit
3450, CharProc 14 with CharParamZero 0.5).

- **Aura applied** (`CGUnit_C_OnAuraApplied` `0x00724820`, the second pass of `CGUnit_C_ReadAuraUpdate`, slot by
  slot): nothing if the slot's handle (`CGUnit_C+0xEDC[slot]`) is this spell already. `0x007FE3E0` gives the aura
  visions the spell needs (RequiredAuraVision n as bit n-1, 0x20 for an effect applying aura 17, 0x40 for aura 19 with
  misc value 0 or 10); if any and the active player's `PLAYER_FIELD_BYTES2` byte 3 has none of them, nothing plays
  and no handle is kept. Otherwise the handle becomes the spell id and the spell's visual (`0x007FA290`: SpellVisual[0],
  or [1] when `*0x00D3920C < 2` and it is set) plays its StateKit as kit type 2 (unless the visual has a missile still
  in flight: it plays on impact).
- **violenceLevel** (T-0671): `*0x00D3920C` is set only by the CVar's callback `0x007F39B0`, registered with the
  world CVars (`0x007F3A10` under `0x0051D9B0`): `String_ToInt` of the new value; below 0 or above the locale's entry
  of `0x00AF4E14` (2; 1 in koKR and zhCN, which is also the CVar's default), that entry. Level 2 clears the blood
  texture swap (`0x004B5730(0, 0)`), 0 and 1 swap `BloodSpurtSmall01.blp` for its `_Low`/`_Medium` version (not
  done by us). Ours: `ow::app::bindViolenceLevel`, after the game UI registers the world CVars.
- **CharProc 14** (`0x007265C0`, for each of the kit's four procs in order): drop the unit's alpha nodes keyed by the
  spell (`0x0071AB80`); if `0 < CharParamZero <= 1` push a node {alpha, fade = CharParamTwo × 1000 ms} at the **front**
  of the list `CGUnit_C+0x984` (`0x006F76C0`); then refade (`0x0071ABE0`): `CGObject_C_FadeAlpha(opacity × head
  alpha, head fade or 1000 ms)`. The opacity is CreatureDisplayInfo's CreatureModelAlpha × float 1/255 (vtable +0xE8,
  `0x00715B50`), refaded the same way when the display changes (`0x0073E410`).
- **Aura gone or replaced** (`0x0071E930`, the first pass): a slot with a handle drops its nodes, refades, plays the
  StateDoneKit and clears the handle.
- **The fade** (`CGObject_C_FadeAlpha` `0x00744030`, stepped by `0x0071AC30`): a byte; the target is
  `float(alpha × 255.0f)` rounded to nearest even, reached linearly from the current byte (integer lerp) over the ms;
  0 ms sets it at once. The M2's alpha (`+0x178`) = the camera-proximity byte `+0xCB` (`0x00737390`) × this byte /
  65025.

openwow diffs each aura update against the slot handles instead of reading the packet's two passes, so an aura the
vision test held back is tried again on any later update of the unit (the client retries it only when its slot is in
an update). The camera-proximity fade and a new unit's fade in are T-0420's (below). Not done: SpellVisual[1], a kit held back by `0x0072AF60` (kit flag 1), a kit with flag 0x400 (the alpha goes to the model at
`CGUnit_C+0xB4`), SpellPriority between two auras in one slot, and the state kits' other effects. The tint goes
through `World::setUnitTint` (its children too); drawn as one layer by the zfill depth prepass (docs/re/m2-scene.md, T-0468). Checked on Owshield with `.aura
44856` in Elwynn (T-0419, 2026-11-18): torso against the road beside it 44/23 in the original, 60/30 in ours
(red; the same ratio). Ours is about 25% brighter overall with or without the aura: scene lighting, not the unit.

**A new unit fades in** (T-0420): the constructor (`0x00745E60`) leaves the fade byte 0 and `+0xCB` 255;
`CGObject_C_PostInit` (`0x00744A50`) then fades to the display's opacity (vtable +0xE8) over 1000 ms when vtable
+0xE4 says so, else at once. For units that is `0x00716650`: no fade with UNIT_FIELD_FLAGS_2 0x20 (instantly appear),
UNIT_FIELD_FLAGS 0x2 or UNIT_FIELD_BYTES_1 byte 2 bit 0x2; a unit carried by a vehicle or a player (`0x0074B8B0`: the
movement's transport guid is of type 0xF050 or a player) fades only when that carrier is a unit we have (and then the
seat's VehicleSeat +8 sign and the carrier's own running fade `+0xC4` decide, which openwow does not read: it fades
in). A unit that leaves and comes back fades in again. openwow: `AuraFades::display(..., fadeIn)` with
`fadesIn()` (online.cpp). Not compared live (the second-long fade is hard to catch in a capture); doctests.

**The camera's fade** (`+0xCB`, `CGUnit_C_SetCameraFadeAlpha` `0x00737390`): docs/re/camera.md "The fade as it
closes in".
