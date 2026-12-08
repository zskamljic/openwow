# Spell rules: what the client refuses before it sends a cast

The client checks a cast itself before it sends `CMSG_CAST_SPELL` (0x0080AC90). A refused cast shows the
same text the server would send for that `SpellCastResult` (through `Spell_C_CancelCast` 0x00808200), and
no packet goes out. The same checks colour the action buttons: Lua's `IsUsableSpell` and `IsSpellInRange`.
Our version is `ow::app` `spell_rules.hpp` (pure functions, `tests/spell_rules_test.cpp`), used by the
interim HUD's `SpellBar` (T-0151).

## SpellRec in memory

`ClientDb<SpellRec>::GetRecord` (0x004CFD20) copies a 680-byte record. Up to the locstrings the layout is
the disk one (`db::schema::Spell` offsets: 0x11C `Effect[0]`, 0x158 `EffectImplicitTargetA[0]`). Each
locstring is one pointer in memory instead of 17 dwords, so after them **memory = disk − 256**: 0x230 is
`ManaCostPercentage` (disk 816), 0x258 `PreventionType` (856), 0x284 `SchoolMask` (900), 0x290 `PowerDisplayId`.

Unit update fields are read through `unit+0xD0`, which points at the unit block (field index − 6):
+0x48 health, +0x4C power[type], +0xD4 `UNIT_FIELD_FLAGS`, +0xF0 `UNIT_FIELD_COMBATREACH`, +0x124
`UNIT_DYNAMIC_FLAGS`, +0x1C8 `BASE_MANA`, +0x1D3 `BYTES_2` byte 3 (form), +0x1F4/+0x210 the power cost
modifier/multiplier arrays.

## The cast path: `Spell_C_CastSpell` 0x0080CCE0

Lua `CastSpell`/`UseAction` → 0x0080DA80 (a toggled aura cancels; the current melee swing, autorepeat or
cast spell stops) → 0x0080DA40 → **0x0080CCE0**, which refuses in this order. T-0397: `SpellBar::cast` now does the
toggled-aura part first through `SpellBar::turnSpellOff` (0x00802F80), so a stance or companion that is on is turned
off instead of being cast again.

1. passive (`Attributes & 0x40`): nothing.
2. lost control (charmed/vehicle bits): `CANT_DO_THAT_RIGHT_NOW`.
3. dead (unit vtable +0x128) unless `Attributes & 0x800000`: `CASTER_DEAD`.
4. `Effect[0] == ATTACK (78)`: starts the swing instead.
5. a cast in progress: `SPELL_IN_PROGRESS`.
6. on cooldown: `Spell_C_CheckCast` (0x00739650) asks the cooldown list (0x00809000; through an item, the
   item's: 0x008090C0) and refuses with `NOT_READY` (`ITEM_NOT_READY`); 0x00805F60 only stops a second attempt of
   a cast still being tried, with the error sound.
7. reagents, totems, equipped items (0x008091D0, 0x008093D0) — **not done by us**.
8. `Spell_C_CheckTargetAndRange` (0x00809610) with report on: when the target is one the spell takes and
   is out of reach, `OUT_OF_RANGE` (too far) or `TOO_CLOSE`.
9. `Spell_C_CheckCast` (0x00739650), below.
10. target resolution (0x0080C790): a target that does not fit gives `BAD_TARGETS` ("Invalid target");
    none at all `BAD_IMPLICIT_TARGETS` ("No target"; the original's Fireball without a target, T-0523), or the
    targeting cursor; both refusals go through Spell_C_CancelCast and post SPELL_CAST_FAILED. A helpful spell with
    no friendly target goes to the caster (autoSelfCast).

### `Spell_C_CheckCast` 0x00739650

Each refusal goes through 0x00808200. In order (what we do is marked ✓):

| Check | Result |
|---|---|
| arena rules | NOT_IN_ARENA / ONLY_IN_ARENA |
| cooldown | NOT_READY ✓ (done before, step 6) |
| `Spell_C_HasPower` 0x008017E0 | NO_POWER ✓ |
| per effect: summon pet (56), tame (55) or an aura MOD_CHARM (6) / MOD_POSSESS (2) while `UNIT_FIELD_CHARM` or `UNIT_FIELD_SUMMON` is set, unless `AttributesEx & 1`; an implicit target A or B of 5 (our pet) without either |  ALREADY_HAVE_CHARM (charm first) / ALREADY_HAVE_SUMMON, NO_PET ✓ |
| alive: charmed | CHARMED |
| stunned (`UNIT_FLAGS & 0x40000`), unless `Ex5 & 8` or `Ex7 & 0x100000` | STUNNED ✓ |
| silenced (`0x2000`) with `PreventionType == 1` | SILENCED ✓ |
| pacified (`0x20000`) with `PreventionType == 2` | PACIFIED ✓ |
| fleeing (`0x800000`), unless `Ex5 & 0x20000` / `Ex7 & 0x100000` | FLEEING ✓ |
| confused (`0x400000`), unless `Ex5 & 0x40000` / `Ex7 & 0x100000` | CONFUSED ✓ |
| (each of the above lets through an aura the spell ignores) | PREVENTED_BY_MECHANIC |
| sheathed, mounted-only | NOT_UNSHEATHED, ONLY_MOUNTED |
| mounted, unless `Attributes & 0x1000000`, or the player's own cast with `autoDismount` (not on a taxi; a flying mount also needs `autoDismountFlying`) | NOT_MOUNTED ✓ |
| not standing (vtable +0x138), unless `Attributes & 0x8000000`, or the player's own cast with `autoStand` | NOT_STANDING ✓ |
| day/night, under/above water | ONLY_DAYTIME, ... |
| moving (`movement flags & 0xC0100F`, no location target): a channel with `ChannelInterruptFlags & 0x18`, or `InterruptFlags & 1` without `Ex2 & 0x20` and a cast time (0x007FF180) or `AuraInterruptFlags & 0x18` | MOVING ✓ |
| shapeshift (0x0072BAC0) | ONLY_SHAPESHIFT / NOT_SHAPESHIFT ✓ |
| stealth (0x0072BC20) | ONLY_STEALTHED ✓ |
| in combat with `Attributes & 0x10000000` | AFFECTING_COMBAT ✓ |
| caster aura state / not / aura spell / exclude aura spell | CASTER_AURASTATE ✓ |
| reputation, skills, ... | REPUTATION, ... |

0x0072BAC0: a form in `StancesNot` → NOT_SHAPESHIFT; in `Stances` → fine; shapeshifted with
`Attributes & 0x10000` → NOT_SHAPESHIFT (also when the form's SpellShapeshiftForm flags have 0x400; the
flags are SpellShapeshiftForm.dbc's u32 after the name, in memory at +0xC); unshifted with `Ex2 & 0x80000` → fine; otherwise any `Stances` → ONLY_SHAPESHIFT. Aura
275 (ignore shapeshift) overrides each. The cast path forgives NOT_SHAPESHIFT when 0x0071B130 says so
(0x0071B130: the player's own cast with `autoUnshift`, not on a taxi, unless the form's SpellShapeshiftForm flags have 0x100). Its flying-mount case (a second CVar, movement flag 0x2000000) waits for flying.

## `IsUsableSpell`: `Spell_C_CanCast` 0x0080B5D0 + `Spell_C_HasPower`

`Script_IsUsableSpell` (0x00541680) returns `usable, notEnoughMana`: usable when 0x0080B5D0 and
0x008017E0 both pass; `notEnoughMana` when only the power fails. 0x0080B5D0 is a quieter twin of the
cast checks: trade skills (`Effect[0] == 47`) always usable; dead; arena; lost control; form; stealth;
combat; caster aura rules; then **the target's** aura rules, and only when the spell has one of them
does it ask the target's relation by `ImplicitTargetA[0]` (6 attackable, 21 friendly, 35 party, 57/61
raid).

ActionButton.lua colours the icon from it: usable white, not enough mana `(0.5, 0.5, 1.0)`, otherwise
`0.4` grey. Its range dot / hotkey turns `(1.0, 0.1, 0.1)` when `IsActionInRange` is 0.

## Power cost: 0x008012F0, 0x008017E0

```
cost  = ManaCost + (vt+0x13C(spell)/5 - BaseLevel) * ManaCostPerLevel     ; per level: creature spells
cost += ManaCostPercentage * basePower(type) / 100                          ; 0x0071B770
cost  = round((cost + min modifier[school]) * (1 + min multiplier[school])) ; 0x005EE050, 0x005EE0B0
cost  = (cost + flat) * pct / 100 if SPELLMOD_COST (0xE) applies, in integers   ; 0x007FD970
cost  = creature level scaling; max(cost, 0)
```

`basePower`: mana `BASE_MANA`, health `BASE_HEALTH`, rage and runic power 1000, focus and energy 100,
runes 1. Enough power: health `cost < health`, runes the rune state, otherwise `cost <= power[type]`.
We do not apply the rune state yet.

The refusal text for NO_POWER is not `SPELL_FAILED_NO_POWER` (GlobalStrings has none): 0x00808200 posts
the game error `0x12F + powerType` from the table at 0x00A439C8 — `ERR_OUT_OF_MANA`, `_RAGE`, `_FOCUS`,
`_ENERGY`, `ERR_NOT_HAPPY_ENOUGH` (pet happiness, 0x180), `_RUNES`, `_RUNIC_POWER` — and
`ERR_OUT_OF_HEALTH` (0x133) for health. A spell with a `PowerDisplayId` names that power instead.
ONLY_SHAPESHIFT's "Must be in %s" is filled with the names of the forms in `Stances`, joined by ", ".

## Targets and range: 0x00809610, 0x007FF480, 0x00803850

**Target mask.** `Targets` (read as a u16) plus, per `EffectImplicitTargetA`: 6, 53 → enemy 0x80;
21, 45 → ally 0x100; 25, 63..71, 74, 75 → any unit 0x2; 35 → party 0x8; 57, 61 → raid 0x4; 23 →
gameobject 0x800; 26 → gameobject item 0x4000; 1 clears dead-unit 0x400; 5 (pet) clears 0x8000 and
checks the pet instead.

**A unit target fits** unless it is untargetable (`UNIT_FLAGS & 0x10000`, unless `Ex6 & 0x1000000`),
the wrong creature type (`TargetCreatureType`), dead without `UNIT_DYNFLAG_DEAD`/corpse bits/`Ex2 & 1`,
or alive for a dead-unit spell. Then it must match one of: party/raid member and friendly, ally and
friendly, enemy and attackable, any-unit and not `UNIT_FLAGS & 0x100`; a dead player's corpse fits the
friendly-corpse (0x8000) or enemy-corpse (0x200) bit by reaction.

**Range** (0x007FF480; the friendly half of SpellRange when the target is friendly):

- `Attributes & 0x404` (on next swing): max 100 yards.
- SpellRange flags 1 (melee): min 0, max `max(5, reachA + reachB + 4/3)`.
- otherwise min/max from SpellRange; flags 2 (ranged) adds `max(5, reaches + 4/3)` to the min; a unit
  or corpse target adds both combat reaches to the max (and to a non-zero min unless ranged).
- both units moving forward, strafing or falling (movement flags `0x100D`) and each faster than twice its walk
  speed (0x00716FA0 is 0: its current speed, 0x00987570, `> 2 * walkSpeed`; walking and swimming never are),
  for melee or at a player: +8/3 (0x00A437D0) on the max.
- `Attributes & 2` from a player: max `*=` the ranged slot's (inventory slot 17) `RangedModRange` / 100 (ItemStats
  +0xFC, from the item cache; T-0257); then
  SPELLMOD_RANGE (5): max = `(max + flat) * pct / 100`. The reaches and the leeway are added after both.

## Spell modifiers (SPELLMOD_*)

SMSG_SET_FLAT_SPELL_MODIFIER 0x266 / SMSG_SET_PCT_SPELL_MODIFIER 0x267, both 0x007FDC60: u8 bit (a
SpellFamilyFlags bit, 0..95), u8 op (0..30), i32 value, stored as the new total at `bit * 31 + op` in the flat
table 0x00D3C658 or the percent table 0x00D397D8.

0x007FD970 (spell, op) → (flat, pct): nothing (0, 100) unless the spell's SpellFamilyName is the player's
(0x00D397B4, ChrClasses.SpellClassSet) and it lacks `AttributesEx3 & 0x20000000`; else it sums both tables over
every family bit the spell has, and if either sum is non-zero, pct = `max(sum + 100, 0)` and it applies.
0x007FDB50 applies it to an integer: `(value + flat) * pct / 100` (rounding towards zero; ours:
`ow::app::modifiedValue`). The ops the cast path uses (T-0219):

| op | what | where |
|---|---|---|
| 5 | range | 0x007FF480 |
| 10 | cast time | 0x007FF180 |
| 11 | cooldown: the spell's RecoveryTime and CategoryRecoveryTime | 0x00806DD0, 0x007FEF60 |
| 14 | power cost | 0x008012F0 |
| 21 | global cooldown (StartRecoveryTime) | 0x00806DD0, 0x00805D70 |

The tooltips use more (0, 1, 2, 3, 6, 8, 12, 22, 23: durations, radius, ...).

**The cast time** (`Spell_C_GetCastTime` 0x007FF180; ours `ow::app::castTime`): SpellCastTimes' base plus its
per-level term (by the level 0x007FF070 gives: the unit's vtable +0x13C over 5; the rows with one have minimums of
half a second or more), op 10, then times the caster's `UNIT_MOD_CAST_SPEED` (unit +0x128, rounded to nearest
even) unless `Attributes & 0x30` (an ability or a trade skill) or `AttributesEx3 & 0x20000000`; `Attributes & 2`
(a ranged attack) adds 500, and for our own cast (not a pet's) with a ranged weapon worn whose delay (ItemStats
+0xF4) and our UNIT_FIELD_RANGEDATTACKTIME are both set, the whole becomes `time * rangedAttackTime / delay`,
truncated (0x007FF340..0x007FF354: FILD, FIDIV, FIMUL, `_ftol` 0x0088B9C0) - haste on the weapon. Never below 0. The moving check (above) asks this,
so a spell a modifier made instant (a -100% op 10) may be cast on the move.

**The cooldowns**: SMSG_SPELL_COOLDOWN's 0 ms means the spell's own: RecoveryTime with op 11, and
CategoryRecoveryTime through 0x007FEF60: SpellCategory.dbc flag 1 scales it by the main hand's delay (inventory slot
15, ItemStats +0xF4) over 1000; a ranged attack (`Attributes & 2` without `AttributesEx2 & 0x20000`, which Arcane
and Multi-Shot have) adds UNIT_FIELD_RANGEDATTACKTIME; then op 11 unless `AttributesEx6 & 0x80000000`. The global
cooldown takes op 21.
Ours: `ow::app::recovery`, `categoryRecovery`, `globalCooldown`, used by the spell bar.

0x00803850 compares 3D squared distance: `min² > d²` is too close, `max² < d²` out of range.

## Cooldowns

The client keeps its cooldowns in a list (ours at 0x00D3F5B0; added through 0x00805230). An entry is 0x30 bytes:
+8 spell, +0xC item entry, +0x10 start, +0x14 recovery, +0x18 category, +0x1C category start, +0x20 category
recovery, +0x24 "starts on its event", +0x28 global-cooldown category, +0x2C global cooldown.

**Who adds them** (T-0265). The server sends SMSG_SPELL_COOLDOWN only in special cases (AzerothCore's
`needsCooldownPacket`); for an ordinary cast the client starts the cooldowns itself in `Spell_C_HandleSpellGo`
(0x0080E1B0), for our own cast (the caster is the active player, 0x0080F5EC):
- **No item** (the cast item guid is the caster's, 0x0080F86D): recovery = RecoveryTime with op 11, category =
  `Category`, category recovery = 0x007FEF60 (above). Both starts are the time of the GO.
- **Through an item** (0x0080FA4A): only when the item's use spell (`Item_GetUseSpell`) is this one. 0x00707E90
  gives the item's cooldown, category cooldown and category: an on-use enchantment's spell first (0x00706EC0, its
  raw values), else the first on-use ItemStats spell (0x00706C50). A negative cooldown or category cooldown is the
  spell's raw RecoveryTime / CategoryRecoveryTime (no modifiers), a category below 1 the spell's. An item not in the
  cache yet waits for its record (0x0080E060).
- **On its event** (0x00801220): through an item whose use slot's category is a SpellCategory with flag 4, else
  `Attributes & 0x02000000`. Such an entry blocks the spell until SMSG_COOLDOWN_EVENT starts it.
- Nothing is added when recovery, category recovery and the event flag are all 0.
- Our charm's or summon's cast (0x0080FC4C) goes through 0x00805230 with the global cooldown (op 21, the haste rule
  as in 0x00805D70) **on the pet's list** (T-0366, below). The owner check reads the caster's field array from
  `UNIT_FIELD_CHARM` (unit fields +4 dwords): `CHARMEDBY` at +0x18/+0x1C and `SUMMONEDBY` at +0x20/+0x24, falling
  through to the second when the first is empty. Its recovery/category come from the spell record without an item.

**SMSG_COOLDOWN_EVENT** (0x00802970): every entry of the spell waiting for its event starts now (both starts) with
no GCD; an entry not waiting is left alone, and nothing is added. **SMSG_CLEAR_COOLDOWN** removes every entry of
the spell.

**The walk** (0x00807980, behind 0x00809000 and 0x008090C0) matches an entry by (spell, item) when it has a
recovery or waits for its event; by **category** when it has a category recovery and its category is the asked
spell's (the item's own category for that spell when it gives one above 0) or a SpellCategory with flag 2; and by
global-cooldown category (`StartRecoveryCategory`). So one spell's category cooldown holds every spell of that
category. An entry waiting for its event counts from now + 1 and reports a start of now and a duration of 1. The
latest end wins.

**The pet's list** (T-0366). `Spell_C_SpellCooldownLeft` (0x00809000) takes a bool selecting the list: ours at
0x00D3F5AC, the pet's at 0x00D3F5C4. SMSG_PET_SPELLS (0x005D6B90) resets the pet list on *every* bar update
(0x00804420 -> 0x00802A50) before adding the cooldowns the packet carries: a spell's time is the longer of its
`cooldownMs` and `categoryCooldownMs`; an `onHold` (flag bit 31) entry waits for its event instead. A zero pet guid
takes the bar and its cooldowns away. The server's later SMSG_SPELL_COOLDOWN / _COOLDOWN_EVENT / _CLEAR_COOLDOWN for
the pet's guid go to that list too (0x00806DD0). A pet's GO is routed there by the owner check above (0x0080FC4C);
a GCD started by a press (`PetInfo_SendPetAction` 0x005D4210 -> `FUN_00805D70` 0x00805D70) is on that list as well.
Its category is 0x85/1500 ms unless the spell state permits otherwise or Attributes byte +4 has 0x12 (a damage
ability); `round(modCastSpeed * 1500 - 0.5)` clamped to 1000..1500 ms. `GetPetActionCooldown` (0x005D5280) checks
1-based slots 1..9, then reads the slot's spell action and calls 0x00809000 with `pet = 1`; it pushes three zeroes
when there is no pet, no action or no index in range. Its third value is the walk's `notEvent`: 0 while waiting on
an event.

**The refusal's text** (0x00807F10, the game error 0x00808200 shows): NOT_READY and ITEM_NOT_READY by the spell's
Category - 4 and 9 `ERR_POTION_COOLDOWN`, 10 and 11 `ERR_FOOD_COOLDOWN` - else ITEM_NOT_READY `ERR_ITEM_COOLDOWN`
("Item is not ready yet.") and NOT_READY `ERR_ABILITY_COOLDOWN` with `Attributes & 0x10` or `ERR_SPELL_COOLDOWN`
("Spell is not ready yet."). The server's NOT_READY for a spell the client thinks ready also clears its entries
(0x00807DA0 -> 0x00802970): the caller passes the *player's* list pointer (0x00D3F5AC), so only entries still
waiting on their event are dropped, matched by (spell, item, recovery) or by (category, category recovery); the
pet's list is not touched. ITEM_NOT_READY has no such branch.

Ours: `client::SpellState` keeps the server's (`cooldowns()`) and the ones we started (`startedCooldowns()`,
`client::StartedCooldown`); `app::SpellBar::startCooldown` fills the latter on our GO and `SpellBar::cooldown` walks
both. Checked live (2026-11-10, Owcastbar): Frost Nova's 25 s category cooldown, the second press refused with
"Spell is not ready yet." and nothing sent; Food's 1 s ("You are too full to eat more now."); the Hearthstone's
30 minutes on `GetActionCooldown` and "Item is not ready yet.". The bag and inventory item cooldowns
(`GetContainerItemCooldown`, `GetInventoryItemCooldown`, `GetItemCooldown`, T-0349): docs/re/ui.md "Bags".

**An event right behind the GO** (T-0349): out of combat the server sends a potion's `SMSG_COOLDOWN_EVENT` straight
after its `SMSG_SPELL_GO`. The client has made the waiting entry by then (it does so inside the GO's handler); ours
is made a frame later by `SpellBar`, so `SpellState::cooldownEvent` remembers an event that found nothing waiting
and `SpellState::startCooldown` starts the entry with it when it came at or after the GO.

## Facing

None of these paths checks facing; `UNIT_NOT_INFRONT` comes from the server. The client's player turns
by hand long before casting, so the facing packet is always first. Our scripted `--cast-every` turns
the character and now casts a frame later, after `MSG_MOVE_SET_FACING` went out.

## What it needs carried or worn (T-0165)

`0x008091D0`, in this order:
- **Totems** (Spell.dbc Totem[2], item ids): each must be carried (bags or backpack), not used up - else 0x83
  `TOTEMS` ("Requires %s").
- **Totem categories** (TotemCategory[2], "tools"): `0x007548F0` takes the needed TotemCategory.dbc row's type (+8,
  file byte 72) and mask (+0xC, byte 76); `0x007541F0` walks the inventory (worn items too, buyback 74..85 skipped,
  into the bags) and for every item whose own TotemCategory (ItemStats +0x1BC) has the same type clears that row's
  mask bits from the needed mask - done when none are left. So a mask 0xF item covers each of a type's 1/2/4/8, and
  two items may cover a mask between them. Else 0x82 `TOTEM_CATEGORY` ("Requires %s", the category's name).
- **Reagents** (Reagent[8], ReagentCount[8]): enough of each carried - else 0x64 `REAGENTS`. Waived by `0x00800D60`
  in an arena's preparation (UNIT_FLAG_PREPARATION 0x20) for AttributesEx5 0x2 spells, and when our
  PLAYER_NO_REAGENT_COST_1..3 flags meet the spell's SpellFamilyFlags for a spell of our class's family
  (ChrClasses.SpellClassSet). One more is needed for each of the reagent's own five ItemStats spells (+0x100..)
  that is this spell with charges (+0x128..): the item being used is not a reagent.

`0x008093D0`: the **equipped item**, skipped for a spell on an item (Targets 0x10) or without EquippedItemClass /
SubClassMask. The slots looked at: the main hand for AttributesEx3 0x400, the off hand for 0x1000000, the ranged slot
for Attributes 0x2 (ranged), else any of the 23. `0x006DE230` skips a disarmed hand (UNIT_FLAG_DISARMED for the main
hand, UNIT_FLAG2 0x80 the off hand, 0x400 ranged) and a broken item (durability 0 of a maximum above 0), then wants
the item's class and its subclass bit in the mask. Else 0x1E (main hand), 0x1F (off hand) or 0x1D - "Must have a %s
equipped", the name from ItemSubClassMask.dbc (that class and mask exactly) or else the first ItemSubClass.dbc row of
the class whose bit is in the mask (DisplayName; `0x007FEA30`). With both hand flags (0x1000400) the off hand must
hold one too, else 0x1F. Then **ammo** (Spell_C_CanCast and Spell_C_CastSpell ask for it): when the found weapon's
AmmoType (ItemStats +0xF8) is set, PLAYER_AMMO_ID must name a projectile and `0x007FFD60` must find one carried
(class 6, subclass = the ammo type, that entry) - else 0x34 `NEED_AMMO` ("Ammo needs to be in the paper doll ammo
slot before it can be fired."). A list at 0x00AD3F4C (0x34-byte entries keyed by the weapon's guid, flag 0x10) lets
a weapon through without ammo; we don't know that list yet.

A reagent's or totem's message names the item from the item cache (`0x00808200`); the client queries an uncached
one and shows the message when the name arrives (callback `0x007FEA80`). Ours says the name when cached, else
`ERR_SPELL_FAILED_REAGENTS_GENERIC` ("Missing reagent"). The session asks for every item's record as its object
is created, as the original does, so ours is usually cached.

**Checked on the server** (T-0257, 2026-10-27, Owdwarf: a level-10 dwarf hunter): with its bullets removed
(`.additem 2516 -1000`) Auto Shot gives "Ammo needs to be in the paper doll ammo slot before it can be fired.";
Skinning (`.learn 8613`) gives "Requires Skinning Knife" until a knife is carried (`.additem 7005`), then goes on
to the target check.

Ours: `checkItems` and `carriedItems` (spell_rules.hpp), `SpellBar::itemRefusal`. Verified live: Owmage, taught
Teleport: Stormwind, is refused "Missing reagent" without a rune and sends no CMSG_CAST_SPELL; Owbot's Sinister
Strike (a dagger) passes with its dagger worn.

## The targeting cursor (T-0201)

Target resolution (0x0080C790) starts a **pending mask** (0x00D3F4E0) from the spell's `Targets` and adjusts
it per `EffectImplicitTargetA` (the bits under "Targets and range"). A mask of 0 sends the cast at once.
Otherwise it tries the current target, ourselves and so on through `Spell_C_ApplyPendingTarget` (0x0080BC80);
when nothing settles it, `Spell_C_CastSpell` keeps the cast (0x00D3F4E4), switches to the cast cursor
(0x00616800(0x1c)) and waits. Small predicates on the mask answer the cursor code: 0x007FD750 is `mask &
0x60` - the spell wants a place (source 0x20 or destination 0x40).

While it waits, 0x004F66C0 takes the world point under the mouse each frame, range-checks it (0x00803EE0)
and shows cursor 2 where the spell may go or 0x1c where not, with the spell's radius for the ground circle.
A left click (0x00527360) hands the point - `{transport guid, x, y, z}` - to **Spell_C_TargetLocation**
(0x0080C340): source first if the mask has 0x20, else the destination, the bit cleared, and the cast sent once
the mask is empty. The click itself is not range-checked; the server answers "out of range".

Spell.dbc: Blizzard (10), Flare (1543), Flamestrike (2120) and Rain of Fire (5740) have `Targets` 0x40.

openwow: `SpellInfo::wantsLocation` (`Targets & 0x60`); `SpellBar` runs the usual checks, then holds the spell
(`targeting()`); the HUD's next left click casts it at `World::rayHit` under the mouse (`castAt`, targets from
`placeTargets`), the right button or Escape drop it (`stopTargeting`).

**The cursor (T-0256).** 0x00803EE0 grades the point under the mouse by its squared distance from the caster
against the spell's range for a place (0x00802C30 with no target: no target reach): within min..max returns 0,
beyond `16 * max²` (four times the range, 0x009E8CCC) 2, anything else - too close, too far, nothing hit - 1. 0x004F66C0
shows cursor 2 for 0 with a ground circle of `min(radius, 20)` (the spell's radius through op 6, 0x008019C0;
0x009F281C), cursor 0x1C and no circle otherwise. The cursors are a table of names at 0x00AD2808 (1 Point, 2 Cast,
4 Attack, ... 28 UnableCast, 54 entries), each loaded by 0x006163B0 from `Interface\Cursor\<name>.blp` as a 32x32
image. Ours: `ow::app::placeState`, `SpellBar::placeState`, the HUD's `Cast`/`UnableCast` SDL cursors from those
BLPs, graded at the mouse-over pick's pace. **Checked on the server** (2026-10-22, a level-20 mage, Blizzard rank 1, `--click-after`):
CMSG_CAST_SPELL with `DestLocation`, then SPELL_START, SPELL_GO with the destination at the clicked point
(-8918.7, -120.3, 82.1), MSG_CHANNEL_START and the waves (spell 42208) once a second.

The hotspot is the top left for every cursor: `Cursor_Apply` (0x006162C0) copies the 32x32 image and calls the
device's +0x12C with (0, 0). A trajectory spell takes no click: below.

## Item targets (T-0522)

A spell whose `Targets` has an item bit (`0x10` item, `0x4000` a trade slot's item) keeps them in the pending mask
(0x0080C790): no unit settles them, so the cast waits like a ground spell. `SpellIsTargeting` (0x007FDCD0) answers 1
for any waiting cast, `SpellCanTargetItem` (0x007FDD10, 0x007FD760) only while the mask has `0x4010`. A
HELD_ITEM_ONLY spell (Attributes `0x200`: the shaman's weapon imbues; rogue poisons do not have it in 3.3.5a and wait
for a click) cast by a player takes a wielded weapon instead, without a click (0x0080C790; `SpellBar::heldItemTarget`):
each effect of 54 looks at the main hand (slot 15) and the off hand (16), drops a hand whose weapon the spell's
`EquippedItemClass` and subclass mask leave out (when the mask is set), and takes the only hand left; the main hand
when it has no temporary enchantment, else the off hand when it has none; of two hands with this effect's enchantment
(`EffectMiscValue`) the one with less time left (0x0080CA65 reads the off hand's first; a tie keeps the main hand);
else the one with it; none when neither has it. With no effect choosing, the main hand's item whatever it is (none:
the cast waits for a click). A soulbound weapon another player may still be given asks `END_BOUND_TRADEABLE`
"spellenchant" first (the spell at 0x00BD08E0, the item at 0x00BD08D8); its yes (`EndBoundTradeable("spellenchant")`)
casts the spell again with that prompt passed. No REPLACE_ENCHANT on this path: the imbue replaces silently.

The click: FrameXML's `ContainerFrameItemButton_OnClick` calls `UseContainerItem` when `SpellCanTargetItem()`;
`PaperDollItemSlotButton_OnClick` calls `PickupInventoryItem`.
- `UseContainerItem` (0x005D8650): after the cursor is emptied, a waiting cast without item bits is dropped
  (0x00809A60: 0x00806200 with reason 0x1B); a waiting one gets the item (0x005210D0); only then the repair, sell
  and use paths.
- `PickupInventoryItem` -> 0x005E85D0: with an empty cursor and item bits, the worn item goes to 0x005210D0.
- `PickupContainerItem` (0x005D7FF0): with an empty cursor, a waiting cast is dropped before the item is taken.

**0x005210D0** (`Spell_C_TargetItem`), for each effect of 53 (ENCHANT_ITEM), 54 (ENCHANT_ITEM_TEMPORARY) or 156
(ENCHANT_HELD_ITEM): a charter (ItemStats flag `0x2000`) does nothing; an item whose Item.dbc class and subclass the
spell's `EquippedItemClass`/`EquippedItemSubClassMask` leave out, or whose inventory type
`EquippedItemInventoryTypeMask` leaves out, cancels the cast with BAD_TARGETS (0xC) unless it is the trade goods (class 7) of the
effect's `EffectMiscValueB` subclass that ItemSubClass.dbc has (0x00681090(7, ..): a vellum, 14 or 15 on the
enchanting recipes); an enchantment of flag 1 on a wearable, not soulbound item asks
`BIND_ENCHANT` (0x189); an item still within its refund time (+0x3D4, two hours) asks `END_REFUND` (0x28C; not done:
no packet we handle fills +0x3D4); a soulbound item another may still be given (0x00708B40: ITEM_FIELD_FLAGS `0x100` on
an item of ours with `ITEM_FIELD_CREATE_PLAYED_TIME` + 7200 above our played time, 0x006CF440, which the client asks
for with CMSG_PLAYED_TIME when it makes our player, 0x006E6B40) asks `END_BOUND_TRADEABLE` (0x28D, "itemenchant"),
except for a temporary enchantment without flag 1; an enchantment giving a use spell (type 7) on an item with its own
use spell and none from an enchantment cancels with ON_USE_ENCHANT (0xAA); an item that
already has an enchantment in the slot the effect fills (`ITEM_FIELD_ENCHANTMENT_1_1` for 53, `_2_1` otherwise:
the item fields at +0xD4, +0x40 + 0xC per slot) asks `REPLACE_ENCHANT` (0x18A) with the current and the new
enchantment's names, keeping the item at 0x00BD08D8. Effects 127 and 158 need ItemStats flags `0x40000`
(prospecting, else CANT_BE_PROSPECTED 0x11) and `0x20000000` (milling, else CANT_BE_MILLED 0x10), the item's
RequiredSkill at RequiredSkillRank (MIN_SKILL 0x96, "Requires %s (%d)" with SkillLine's name) and a stack of the
effect's value (NEED_MORE_ITEMS 0x37, "Requires %d %s" with the item's name); each through Spell_C_CancelCast.
SpellItemEnchantment's flags are its column 32 (the in-memory row's +0x40): `0x1` binds (soulbound, 0x00708520),
`0x2` keeps it out of the combat log (0x00751050).
Then `Spell_C_ApplyPendingTarget` (0x0080BC80) with the item: an item object settles `0x4010` (cast +0x38, flag
`0x10`) and the cast is sent once the mask is empty. `ReplaceEnchant` (0x005167A0) calls
0x0080BC80 on the kept item directly; `BindEnchant` (0x00522F70), `EndRefund(1)` (0x00523370) and
`EndBoundTradeable("itemenchant")` (0x005233D0) call 0x005210D0 again with its third argument 1, which passes the
bind, refund and tradeable prompts but not REPLACE_ENCHANT. `SpellTargetItem(id|name|link)` (0x008007E0) clicks a
carried copy while the mask has `0x4010`.

Verified (T-0522): Owdk, Worn Shortsword already oiled, Minor Wizard Oil (spell 25117: Targets `0x10`, effect 54):
`UseContainerItem` on the oil, then `SpellIsTargeting()`/`SpellCanTargetItem()` 1/1, `PickupInventoryItem(16)`
fires `REPLACE_ENCHANT("Minor Wizard Oil", "Minor Wizard Oil")` (the original's popup "Do you want to replace ...");
`ReplaceEnchant()` casts it (3 s), and the combat log's `ENCHANT_REMOVED` and `ENCHANT_APPLIED` entries match the
original's field for field. The original also logs `SPELL_CAST_START` first (ours has no spell entries yet).

Verified (T-0524), ours next to the original with the same Lua:
- Owbot (rogue): Instant Poison on an unbound Worn Dagger asks BIND_ENCHANT; `BindEnchant()` gives SPELL_CAST_START
  and ENCHANT_APPLIED. On a poisoned dagger REPLACE_ENCHANT "Instant Poison"; `ReplaceEnchant()` gives START,
  ENCHANT_REMOVED, ENCHANT_APPLIED.
- Prospecting with Jewelcrafting unlearned: "Your skill is not high enough.  Requires Jewelcrafting (1)."; with 3
  Copper Ore "Requires 5 Copper Ore."; on a dagger "There are no gems in this".
- Owcastbar (mage, `.learn 8024`): Flametongue Weapon goes on the wielded Bent Staff with no targeting, then
  SPELL_CAST_SUCCESS, ENCHANT_REMOVED, ENCHANT_APPLIED; GetWeaponEnchantInfo's time left 1795 s (the original's 1796).
- The two-hand choice is a data test (Flametongue on two daggers, a shield off hand), from the disassembly.
- The original's `CastSpellByName` casts inside the call, so the same Lua call's `UseContainerItem` is already a
  click on the waiting spell; ours does so too now (`Hud::castSpellNow`).

openwow: `SpellInfo::wantsItem`; `SpellBar::targetItem`/`refuseEnchantTarget`; the Lua side in inventory_api.cpp
and movement_api.cpp. Not done: BIND_ENCHANT, END_REFUND, END_BOUND_TRADEABLE, the condition rows, effects 127/158, the 0xAA
use-spell check, HELD_ITEM_ONLY, and `SpellTargetItem`.

## The ground circle (T-0259)

While a ground spell waits for a place, 0x004F66C0 keeps the point under the mouse at 0x00B74380, the circle's
radius at 0x00B74370 (`min(radius, 20)` for grade 0, else 0) and a state at 0x00AC79A4 (grade 0 -> 0, 1 -> 1, 2 -> 3).
0x004F8A40 draws it when the texture `0x00B74350[state]` exists: index 0 `Spell-Shadow-Acceptable.blp`, 1
`Spell-Shadow-Unacceptable.blp` (loaded by the world frame's ctor 0x004FABD0 from the names at 0x00AC799C); state 3
reads the next dword, which is `g_worldScreenEffect3` (0x00B7435C) and so 0 unless a type-3 screen effect is up (a
client quirk we don't copy: Far draws nothing). It is skipped while the spell's guide model (0x00D3F570, a creature
display Spell_C_CastSpell 0x0080D8DB / 0x007FFE20 makes for some spells) exists and the state is 0. A radius of 0
(state 1) is drawn 25/18 yards (0x009F98DC). The box is the point +- radius in x and y and +- g_defaultStepHeight (2)
in z.

CGWorldFrame_RenderWorld (0x004F8EA0) calls it twice: at 0x004F9130 after CM2Scene_Draw(0) with query flags
0x200122 (terrain 0x100, WMO faces 0x20 under face mask 0x88) and at 0x004F91CC after CM2Scene_Draw(2) with 0x20000
(every liquid). Both go through the texture projector 0x007E4370(box, colour -1, 0, 0.5, flags, mode 5, 0.4) that the
unit shadows use:
- 0x007E2D60 builds two texture matrices: the circle's `uv = rot(-pi/2) * (p - centre) / 2r + 0.5`, and a second
  stage whose u is `dz / 4 + 0.5`, sampled from the ShadowAdd ramp 0x007E36E0 (64x8, alpha up over the box's lowest
  sixth, 1, down over its top sixth) unless the blend is 4 (ShadowMod).
- 0x007E35F0 queries the box: mode & 1 asks for up to 10 M2s (0x0077F350 -> 0x007A2AA0: map entities linked to the
  WMO groups the box meets whose def flags have 0x80; see "M2s under the circle (T-0443)" below), the flags go to 0x007A6AF0: 0x300F0 -> WMO groups (0x007A6940 ->
  CMapObj_QueryGroupCollision -> CMapObjGroup_QueryCollision; its liquid step 0x007C94B0 for flags & 0x30000 gives
  two triangles per MLIQ tile whose low nibble isn't 0xF, `(0, xVerts + 1, xVerts)` and `(0, 1, xVerts + 1)` from the
  tile's first vertex, kept unless all three vertices are outside one face of the box (outcodes 0x007C7790)), 0x30100
  -> terrain chunks (0x007A6830: cells 0x007A6260, MH2O 0x007CE960). Mode & 4: no up-facing filter, so walls in the
  box take the circle stretched.
- 0x007E3E80 draws the triangles with a polygon offset of `2 * 0.4 * 0x00A41170`, then each queried M2 with its
  world matrix (+0xB4) through 0x00829AA0: the skin's batches whose material layer is 0 and whose flags lack 0x20,
  from the model's posed vertex buffers.

Ours: `ow::app::placeCircle` / `spellRadius`, the HUD's `world::GroundCircle`, `ow::world::SpellShadowRenderer` with
the terrain, WMO and liquid triangles (`LiquidGrid::triangles` and `wmoTriangles`) from World::prepareGroundCircle.
**Checked against the original** (2026-11-16, Owcastbar, Blizzard rank 1, at the Duskwood graveyard, cursor at
(0.5, 0.62) of the window): the same glyph circle, colour and size, on the terrain and the WMO slab, not on the ADT
tombstones (in neither). WMO floors: Stormwind, Undercity (ours). Not seen live: the Unacceptable circle in the
original (its mouse driving under Wine missed), WMO liquids (unit-tested only; T-0443 did not get WMO liquid into
the box live either: Undercity's g52 slime lies at model z -127.0 over x -95.8..-12, y -41.7..41.7, `owtool wmo groups`
now prints each group's MLIQ).

**M2s under the circle (T-0443): none, as in the original.** 0x007A2AA0 walks, per map object def (0x00D25440) whose
box (+0x48) meets the projector's box and is not flagged 0x100, its loaded groups (0x007AE4C0) whose box (group def
+0x24) meets it, and each group's **entity list** (+0x78 / +0x80), keeping an entity with a model (+0x34), def flag
0x80 (+0xC as a signed byte) and a box (+0x48) meeting it. Those lists are not the WMO's MODD doodads: they hold the
map entities (game objects, transports: 0x00783500, 0x0077FD60, 0x0077FDD0) that 0x007C2F80 links to whatever is
below them, a WMO group through 0x007C15F0 (0x007C2A70 static, 0x007C2E70 for +0x7C 0x2000). Flag 0x80 is set by
0x007B5740 only when the model is loaded at the moment of placement (CM2Model_IsLoaded(0, 0)); an imm scan finds no
other writer for these defs, so an entity whose model was still loading never gets it unless it is placed again
(a transport is re-placed every move). The same bit means "placed with its data" on a map object def (0x007B5D00)
and a chunk (0x007C64B0); the group-entity cull 0x00799B70 and the load counter 0x007B5E80 read it as "loaded".

Observed (2026-11-16, Owcastbar at (-9459, 16.2, 57.1) facing 3.04 in Goldshire's Lion's Pride Inn, Blizzard, cursor
at (0.5, 0.62) of the 1920x1200 window; `OWPEEK`): circle point 0x00B74380 = (-9464.48, 16.76, 56.96), radius 8; the
query flag 0x00D38010 = 1 and its box 0x00D38058 = (-9472.30, 8.74, 54.96)..(-9456.30, 24.74, 58.96), yet the out
array 0x00D38014 held ten zeros: never written since start-up. In that box: the inn's MODD doodads (barrel, kegs,
candelabras, bottles, mugs), the game object Wooden Chairs (26806, 26259, ...) and two `.gobject add temp 22806`
chairs spawned there (the second with its model already loaded) - none taken. The screenshots show the circle on the
floor and the counters (WMO faces), stretched over the walls, on no model. openwow therefore draws no M2s under the
circle. A first version that drew the WMO doodads' layer-0 batches posed (an M2Renderer projector pipeline, see
T-0443's log; not landed) lit five doodads at the same point: wrong.

**Normal drawing of those linked entities (T-0278):** the same entity lists are culled for the scene by
`CWorldScene_CullMapObjGroups @ 0x00799F80`, which passes each group's portal-rect list (+0x74) to
`CWorldScene_CullGroupEntities @ 0x00799B70`. For an entity with a loaded model and def flag 0x80 the client calls
`FUN_00983FB0(entity position +0x38, radius +0x44)` for each rect, until one accepts: that function tests the sphere
against the six planes built from the rect by `FUN_00790AF0` (via `FUN_00983D20`), then queues the survivor with
`0x00791CB0`. Ours recorded only group visibility, so every loaded game object in a visible group drew; openwow now
keeps the first screen rect that reached each group in `PortalVisibility::rects`, links a gameobject to the group its
placement ray hit in `World::linkMapEntity`, and filters linked M2s in `M2Renderer::shown` with
`portalRectsAllowEntity` (an undrawn group queues nothing; a drawn one tests the sphere against its rect with
`ndcRectIntersectsSphere`). This is what hides `ForgeLavaA/B` at the Great Forge's true camera
(docs/re/liquids.md); the pure rect/sphere, group-visibility and link-filter helpers are unit-tested in
tests/wmo_portals_test.cpp.

## Runes (RE'd in T-0253, implemented in T-0255)

`Spell_C_HasPower` (0x008017E0) asks 0x005EE5B0 for a spell whose power type is 5:
- the percentage is `round((100 + UNIT_FIELD_POWER_COST_MODIFIER[school]) * POWER_COST_MULTIPLIER[school])`, then
  op 14 (0x007FDB50); 0 means free;
- SpellRuneCost (the spell's RuneCostID) gives blood, unholy and frost counts; each is scaled by the percentage
  when that is above 100 (`count * pct / 100`); each type's shortfall is the count less its **ready** runes
  (0x005EE3D0: runes of that type whose bit is set in the ready mask), and the death runes (type 3) that are ready
  must cover the sum of the shortfalls, else NO_POWER.

The client keeps the runes itself (0x00C24304 type[6], 0x00C24324 base type[6], 0x00C24388 ready mask, 0x00C24364
regeneration start, 0x00C24344 ready time; reset by 0x005EDEF0 to types 0, 0, 1, 1, 2, 2, all ready):
- SMSG_RESYNC_RUNES 0x487 (0x005EE440): u32 count, then per rune u8 type (both type and base type) and u8
  regenerated fraction (/255, at most 1): start = now - round(10000 * fraction), ready time re-worked (0x005EE140);
- SMSG_CONVERT_RUNE 0x486: u8 index, u8 new type (0x005EE020);
- SMSG_ADD_RUNE_POWER 0x488 (0x005EE520): u32 mask: each rune in it that is not ready restarts as fully
  regenerated (start = now - 10000, fraction 1); the ready bit itself follows from the time;
- SMSG_SPELL_START / SPELL_GO with cast flag 0x200000 (0x00806700, 0x0080E1B0): u8 ready mask before, u8 after,
  then the regenerated fractions; 0x005EE240(before, after, fractions) sets the mask to `after`, restarts each
  rune that was spent and clears the ones that came back;
- 0x005EE140: ready time = now + (1 - fraction) * 1000 / regen, regen = PLAYER_RUNE_REGEN_1 + type (runes a
  second: 0.1 is 10 s; below 0.01 there is no ready time);
- 0x00728A20 (on our own unit's update): a rune that is not ready becomes ready once the time passes its ready time.

Ours: `ow::client::RuneState` (runes.hpp) kept by `SpellState` from the three packets and our casts' rune lists,
ticked every `Session::update`; `ow::app::hasRunes` behind `hasPower` for power type 5. Checked live (T-0255): a level
55 death knight casting Icy Touch at Ironforge's training dummies every 1.2 s for 80 s - the server's "ready before"
mask in each of 27 rune lists equalled ours ("runes: ... (ours had ...)" in `-v`), and our client refused 28 casts
itself for want of a frost rune (ERR_OUT_OF_RUNES) without the server refusing any.

## The missile trajectory (T-0260)

A spell whose SpellMissile row (Spell.dbc byte 908; in memory spell +0x28C, table 0x00AD492C) has flag 1 is sent in
CMSG_CAST_SPELL's trajectory form. 105 rows have it: vehicle weapons (catapults, cannons, Wintergrasp), jumps (Heroic
Leap 6544, Jump Jets), test spells (TrajTest 44854, no cost: `.learn 44854` to try it).

**Targets.** Spell_C_ResolveTargets (0x0080C790) clears the destination bit 0x40 from the pending mask when the first
effect's implicit target A is 89 and the row has flag 1, so these spells wait for no click (`SpellInfo::wantsLocation`).

**Who may cast it.** Spell_C_SendCastSpell (0x0080AC90) writes CMSG_CAST_SPELL when the caster is the active player
(0x004CEE50 against 0x004D3790), else CMSG_PET_CAST_SPELL (0x1F0) with the caster's u64 guid first. A trajectory
needs the caster to be the active mover (0x00CA1238), else "Missile trajectory does not have active mover caster" and
the cast is cancelled: our player while it moves itself, the vehicle while we drive it. A vehicle's spells come from
its pet bar: PetInfo_SendPetAction (0x005D4210) casts a spell itself, with the pet as the caster, when the pet is our
possessed far sight (the vehicle we drive) or the spell has AttributesEx4 0x20; any other press is CMSG_PET_ACTION.

**The aim.** 0x00809F80 runs the solve (0x006FCD60) and stores into the cast: Targets |= 0x60, the source (+0x58), the
destination (+0x64), pitch (+0x124), speed (+0x128); a failed solve is "Could not compute missile trajectory" (0x20).
It refuses with 0x69 while the caster's +0xF6C and +0xF70 are both set (see "The 0x69 window" below). For an instant
spell whose visual has a missile and a precast kit with an animation it plays the kit first, keeps the cast at
0x00D3F4E8 and sends it later (see "The precast pass" below).

**The solve** (0x006FCD60; `ow::app::solveTrajectory`). Row fields: +8/+0xC pitch min/max, +0x10/+0x14 speed min/max,
+0x18/+0x1C facing spread, +0x20/+0x24 pitch spread, +0x28/+0x2C speed spread, +0x30 gravity, +0x34 duration, +0x38
collision radius.
- Pitch: the middle of the row's range, or with the caster's vehicle kit (+0xF5C, its Vehicle.dbc row at +0xC) of flag
  0x10 the unit's aim angle (vtable +0x14C: +0x7AC, VehicleAimGetAngle), held to Vehicle.dbc +0x10/+0x14 with flag
  0x40. Speed: the middle, or with flag 0x800 `min + (max - min) * power` (0x005F96E0: 0x00C24958,
  VehicleAimSetNormPower). Both start at 0: the original in the Antipersonnel Cannon (27894) said
  `VehicleAimGetAngle()` 0 and `VehicleAimGetNormPower()` 0 on entering.
- The source: the model's `$AIM` event (with the model's +0x10 flag 0x8000, identified below), else 0x0071A720: the
  events
  `$CSL`, `$CSR`, `$CST` (M2 header 0x100, 36 bytes each), a passenger's seat point, the position; then 0x00720BF0:
  the visual's MissileAttachment (+0x40, an index into 0x00ADAA20: 3 -> 21 SpellLeftHand, 6 -> 23, ...) at its
  MissileCastOffset (+0x68, y negated) when the model has it, or without an attachment but with an offset, attachment
  0x26 or the unit's transform.
- The spread and a jitter (CRandom at 0x00B2FA30, `(r & 0x7FFFFF | 1.0f) - 1`): pitch += U(+0x20, +0x24), speed +=
  U(+0x28, +0x2C), facing += U(+0x18, +0x1C); then pitch and speed +- 0.01, the source x and y +- 0.1, z +- 0.01.
- The direction `(cos p cos f, cos p sin f, sin p)`; a step of 0.1 s moves `speed * 0.1` along it, gravity takes
  `gravity * 0.01` off the vertical step each step (half of it before the first). Steps: `min(trunc(duration * 10),
  200)`, 200 for a duration under 1e-4.
- First World_Intersect (flags 0x100111) from the model's collision-box middle to the source: a hit lands it at the
  source with time 0. Then segment by segment; the first hit is the destination, time `(steps used + t) * 0.1`; none
  in all steps: the last end. Not done: the collision-radius sweep, which only the solve's other callers ask for
  (its last argument set: no spread; the original solves that way every frame while we sit in an aiming vehicle,
  for its aim display). The `$AIM` turn is described below.

**$AIM's orientation (T-0463/T-0564).** Between the facing/pitch spread and the flight, 0x006FCD60 turns the direction
when `(unit+0xD8 object +0x44 & 0x2200000) == 0` (not swimming/flying), the unit's model (vtable +0xd4) is loaded and
has `+0x10` flag 0x8000. That flag is set together with the model's local frame by
`CM2Model_SetLocalTransform` (0x0082DD80, the address sometimes called 0x008251D0 in older notes). The solve reads
that frame from `(model+0x28)+0xC4` (a copy of `model+0xB4..+0xF0`) through 0x006F1D20; in the live vehicle
`unit+0xF4` is zero, so it is not a second factor. 0x0082DD80 takes `(position, yaw, scale, up, mode)`; with
`mode & 3 == 3` its helper FUN_00824A80 starts from `Rz(yaw)` and sets
`row1 = normalize(cross(up, row0))`, `row0 = cross(row1, up)`, `row2 = up`; `up` comes from the vtable +0x7c call in
FUN_007193F0. That function smooths unit `+0x9d8..+0x9e0` toward movement `+0x38..+0x40` (FUN_00987490, transported
when present) with FUN_0088D0C0, then passes the result to 0x0082DD80. The raw `[2][2] >= 1` guard skips the turn.
Otherwise the solve scales all three matrix columns by `1/sqrt(column0·column0)` (0x004C1BF0), zeroes the translation,
right-multiplies `Rz(-facing)` (0x004C3380, 0x004C1F00) and applies the upper 3x3 to the direction
`(cos p cos f, sin p cos f, sin p)` (0x0057C2E0). The packet's pitch becomes `asin(turned.z)` (0x0088D9B0); the
turned direction then flies under gravity as above.

M2 events are a separate path: 0x008317E0 poses an event's point through `(bone & 0xffff)*0x40 + model+0x98`; the
matrix above is not an animated bone pose. The `$AIM` event itself is present in
`Creature\ForsakenCatapult\ForsakenCatapult.M2` (event 13, bone 68, point `(0.014, 0, 6.426)`, M2 header 0x100 at
file offset `0x273b0`), `Creature\DemolisherVehicle\DemolisherVehicle.M2` (bone 92) and
`Creature\GLAIVETHROWERVEHICLE\GlaiveThrowerVehicle.M2` (bone 68); the Goblin_Cannon.m2 behind the Antipersonnel
Cannon display 32795 has no `$AIM` (T-0564). Hook10-12 confirmed this by detouring 0x0082DD80: the live catapult at
`(1994.0236, 770.4730, 40.3573)` used yaw `4.727990` and `up=(0.073502,-0.072847,0.994631)`, giving row-major rows
`(0.01019,-0.99722,-0.07379)`, `(0.99724,0.01556,-0.07256)`, `(0.07350,-0.07285,0.99463)` and solve pitch
`-0.073857` (speed 60, source `(1994.4958,770.0396,46.7509)`, dest `(1994.8889,731.5870,39.8756)`, 0.6427 s).

Ours: `ow::app::aimDirection`, applied by `solveTrajectory` when `TrajectoryCaster::aimOrientation` is set and a
matrix is supplied. `M2Renderer::unitAimMatrix(id, facing, up)` (through `World`) builds the client rows above and
returns them transposed for GLM; `SpellBar::trajectory` supplies the active mover's facing and opens the gate only
when the mover has neither MOVEMENTFLAG_SWIMMING (0x200000) nor MOVEMENTFLAG_FLYING (0x2000000).

The up is no longer an MCNR point sample. `CMovement_SetGroundUpFromCollision` (0x0075EE60) builds six planes around
the movement's feet (x/y +- its radius +0xC8, z from the feet to feet + height +0xCC) and calls
`FUN_0075EC10` (0x0075EC10) to average the cached collision polygons that survive clipping by those planes
(`FUN_0075B710`, contact skin 1/720, slopes with normal.z <= sin(1 degree) skipped). Hook29 logged the live catapult's
six planes and 16 cached polygons: five survive, and their normalized mean is `(0.073502,-0.072847,0.994631)`, the
exact up the client uses. `World::groundUpNormal` and `ow::world::clippedGroundNormal` port that query, clipping with
the sweep's `clipSweepPolygon` (the same `FUN_0075B710`). The radius and height are the unit's CreatureModelData
collision size (`CMovement_SetCollisionSize` 0x006E9570: width x scale / 2, height x scale; ForsakenCatapult row 2726:
3.889 / 2 = 1.9445 and 4.167, the 4.167 between hook29's z planes), which `World` keeps per unit from its look; the
M2's own 0xBC box (1.94444, 4.16667) is not what the movement uses. Where the unit's size or the ground under it is not
known, the up is (0, 0, 1), the client's answer when no polygon survives. With the random spread suppressed, a live native cast from
the same catapult solves to pitch `-0.073858`, speed `60`, source `(1994.4959,770.0370,46.7505)`, destination
`(1994.8888,731.5919,39.8774)` and time `0.6425`, matching the original's `norand=1` trace (the leftover few thousandths
in the landing point are our separate ray-vs-terrain collision difference, not the aim matrix).

**The 0x69 window (T-0463, done in T-0565).** Five one-liners over `CGUnit_C+0xF68..+0xF78` make up the window:

| Function | Effect |
|---|---|
| `CGUnit_C_SetTrajectorySent` 0x006FBE30(caster, spell, time) | `+0xF68 = spell`, `+0xF6C = time` (any spell, no test) |
| `CGUnit_C_SetTrajectoryStarted` 0x006FBE50(caster, spell, time, castTime) | only when `spell == +0xF68`: `+0xF70 = time`, `+0xF74 = castTime` |
| `CGUnit_C_ClearTrajectory` 0x006FBE80(caster, spell) | only when `spell == +0xF68`: zeroes +0xF68, +0xF6C, +0xF70 and the byte +0xF78 |
| `CGUnit_C_IsTrajectoryPending` 0x006FBEB0(caster) | `+0xF6C != 0 && +0xF70 != 0` |
| `CGUnit_C_TrajectoryIsArmed` 0x006FBED0(caster) | the same and the byte `+0xF78 != 0` |

`cast+0x20` (the dword the cast packet carries as its spell) is the value stored and compared, so the field holds the
**spell id**, not a `SpellRec*`; `+0xF74` is the packet's cast time, written but read by nothing we found. The writers'
callers: 0x0080B479..0x0080B480 in `Spell_C_SendCastSpell` (0x0080AC90) calls 0x006FBE30 with
`OsGetAsyncTimeMs()` once the packet is written, in the trajectory branch only (`Spell_C_AimTrajectory` returned
non-zero); `Spell_C_HandleSpellStart` (0x00806700, at 0x008069BD) calls 0x006FBE50; `Spell_C_SignalCastEnd`
(0x007FECC0 -> 0x007FEC00) calls 0x006FBE80, and it does so only when the ending cast's count byte and spell match the
unit's current cast (`+0xA5C`/`+0xA60`) — its callers are `Spell_C_HandleSpellGo` 0x0080E1B0, `_HandleSpellFailure`
0x00809C70, `_HandleSpellFailedOther` 0x00806AD0, `_CancelCast` 0x00808200 and `_CancelPendingCast` 0x00806200. The
vehicle aim-display solve 0x006FD6B0 clears it too; the byte +0xF78 is set elsewhere (the precast pass) and is only
read by 0x006FBED0, which gates the deferred precast send in `CGUnit_C_ReleaseMissiles` 0x0072DF00 (T-0566).

`Spell_C_AimTrajectory` 0x00809F80 opens with it: `if (0x006FBEB0(caster)) { Spell_C_CancelCast(cast, spell, 0x69,
...); return 0; }`, before its cast-time, active-mover and solve parts. So 0x69 means "a trajectory cast was sent, its
SPELL_START has arrived and its cast has not ended" — for the same caster, whichever spell is asked for.

Implemented as `client::TrajectoryWindow` per caster in `client::SpellState`: `trajectorySent` (0x006FBE30) is called
by `Session::castSpell` for the trajectory form, `spellStart` fills the start (0x006FBE50), and `spellGo`,
`castFailed`, `spellFailure` and `forget` clear it through `trajectoryEnded` (0x006FBE80). `SpellBar::trajectory` asks
`trajectoryWindowOf(caster)->open()` first and posts `net::cast_result::SpellInProgress`'s line
(SPELL_FAILED_SPELL_IN_PROGRESS) without a packet, as `Spell_C_CancelCast` does for 0x69. Not reproduced: the arm byte
(nothing of the precast send is ours yet) and the clear inside the vehicle aim display; and the client's `CancelCast`
also ends the cast object it is given, which for a *refused repeat of the same spell* can zero the window it was
refused by (its count byte matches the unit's current cast) — we leave the window open and refuse again.

**The precast pass (T-0463).** In 0x00809F80 an instant cast with `caster+0x298` and `cast+0x139` clear, a non-null
SpellVisual with +0x1c set, and a precast kit (the visual's +8, looked up in the 0x00AD4A4C..0x00AD4A48 range through
the table at 0x00AD4A5C) whose `kit+8 >= 0` and does not equal `caster+0x3E9`, takes the first pass unless visual byte
+0x34 has bit 4. It fills the trajectory's targets with zeroes and speed 1, calls `FUN_00800DD0` to play the kit
(through `CGUnit_C_PlaySpellVisualKit`), stores the cast in `DAT_00D3F4E8` and returns 0 without solving or sending. A
kit with `kit+8 < 1` or the visual's bit 4 goes straight to the solve instead. Each unit update, `FUN_0072DF00`
checks `FUN_006FBED0` (the 0x69 window plus the cast's arm byte) and calls `FUN_0080DE60`: while `DAT_00D3F4E8` is set
and its caster is still the active mover, it re-enters `Spell_C_CastSpell` (0x0080CCE0) with that held cast and clears
the global. `Spell_C_CancelCast` (0x00808200) and `Spell_C_SendCastSpell` (0x0080AC90) also clear it. Our app has no
kit-completion callback and sends at once; this pass needs that before it can be copied.

**The packet.** After the targets: float pitch, float speed, then Unit_WriteMovementForSpell (0x0071F060): u8 1, u32
0xB7 (MSG_MOVE_STOP), the mover's packed guid and MovementInfo; u8 0 when 0x0071EF20 says no (the mover not active, or
its CMovement +0xBC - a spline - set, unless its +0x20 has 0x400 or the opcode is one of 0x009904E0's).

**The watermark** (0x007FE520, before the targets are written, so they carry it too): a key of bits of the source,
destination, pitch and speed xored with the counter 0x00D3F4EC, `| 0x01010101`, hashed by SStrHash (0x0076F340, flag 1,
seed 0) as four bytes; bits of the hash replace low mantissa bits (pitch 0-1, speed 0 and 3, source x 1-2, y 1 and 3, z
2-3, destination x 1-2, y 0 and 3, z 0 and 2), then one more bit of each float becomes a check bit of the rest (the
0x28D7 nibble table). The counter is our player's guid's low dword when the client creates our player object
(0x006E6B40 -> 0x007FE510), one more per call. AzerothCore reads pitch and speed and ignores the bits. The hash table
(0x00A39538) is read from Wow.exe at runtime (`core::loadStormHashTable`).

**Checked** (2026-11-17, Owcastbar at Tirisfal 1784.7 767.6 50.3, the hook's `OW_TRACE_TRAJECTORY=1`): our watermark
equals the original's on four logged calls (tests/spell_test.cpp). TrajTest facing 0.425: the original's solve from
(1784.6, 768.0, 51.2) to (1858.9, 801.6, 28.0) in 3.30 s, ours from (1784.5, 768.0, 51.2) to (1858.8, 801.6, 28.0) in
3.29 s; both 82-byte packets, the server answers SPELL_START/GO. Antipersonnel Cannon's Rocket Blast (49872, pet bar
slot 1): CMSG_PET_CAST_SPELL of 94 bytes from both, ours 1.53 s to (1838.6, 792.0, 29.8), the original's aim display
1.52 s to (1838.7, 792.1, 29.8) and its casts 1.49 s to (1837.0, 791.3, 30.3); the source on the cannon 0.4 yards
apart (the original's own source moves 0.6 yards as the model animates).

## Not done yet

Using an item (tomes, T-0194). The trajectory's remaining leftovers above (the precast pass, refusal 0x69, a
passenger's seat point, and `$AIM`'s live hook comparison; the pure turn was implemented in T-0463 and the combined
matrix exposed in T-0564), plus the vehicle's aim angle and power as the UI sets them (T-0460).
