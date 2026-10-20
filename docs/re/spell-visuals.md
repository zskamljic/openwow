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

The kit's `AnimId` (+8) is the animation the unit plays: for Fireball (visual 67) the precast kit
30 has 51 (ReadySpellDirected) and `Fire_Precast_Hand` on both hands; the cast kit 38 has 53
(SpellCastDirected) and `Fire_Cast_Hand`. The impact kit 286 has 9 (CombatWound) and
`MoltenBlast_Impact_Chest` on the chest. The missile is `Fireball_Missile_Low` at Spell.dbc's speed
(24 yards/s).

**Most effect models have no geometry**: `Fire_Precast_Hand.m2` and its kind have an empty skin (48
bytes) and only particle emitters. A loader that drops meshless models silently shows nothing at all,
which is what ours did before T-0126.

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

Not done yet: sounds (`SoundID`, `MissileSound`), camera shakes, the character procs (glows and
colour changes, `CharProc`/`CharParam*`), the weapon effects, state/channel/area kits, missile
arcs (`SpellMissile`/`SpellMissileMotion`), the missile's start at the hand bones (ours starts at
the caster's chest height), and `MissileCastOffset`/`ImpactOffset`.
