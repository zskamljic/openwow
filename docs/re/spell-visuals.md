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

Kit `SoundID` is played through `ow::sound` (above); `MissileSound`, camera shakes, the character procs
(glows and colour changes, `CharProc`/`CharParam*`; only CharProc 14 of state kits, below), the weapon
effects, the state kits' models and animations, channel/area kits, missile
arcs (`SpellMissile`/`SpellMissileMotion`), the missile's start at the hand bones (ours starts at
the caster's chest height), and `MissileCastOffset`/`ImpactOffset`.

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
