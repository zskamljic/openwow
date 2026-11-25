# The character frame: stats, the model, the Pets tab (T-0348)

PaperDollFrame (FrameXML) shows the player's model in `CharacterModelFrame` (a PlayerModel) and two panels of
stats chosen by the dropdowns (base stats, melee, ranged, spell, defenses); CharacterFrame's tabs are Character,
Pets (PetPaperDollFrame), Reputation, Skills, Currency.

## Field offsets

The client reads a unit's fields through CGUnit_C+0xD0 (the UNIT fields: absolute index = 6 + offset / 4) and the
active player's through CGPlayer_C+0x1008 (the PLAYER fields: absolute = 0x94 + offset / 4). The PLAYER fields are
read only for the active player (0x004D3790's GUID; 0x00578210 and friends answer 0 for anyone else).

## Stats

Ours: `src/ui/src/stat_api.cpp`. Every value below matched the original on Owtwo (warrior 55), Owcastbar (mage 10,
crit ratings 3) and Owlock (warlock 1 with an imp), the whole PaperDollFrame API dumped from both clients
(`tools/orig-lua.sh -f` and a test script's `ui()`, T-0348's log). The original does its sums in x87 extended
precision: 1000 ms is 1.0000000474975 s (`1000 * 0.001f`), the regeneration's `+ 0.001f` likewise; ours in double.

| Function | Address | Reads |
|---|---|---|
| UnitStat(unit, 1..5) | 0x00610300 | STAT0+i, itself clamped at 0 (0x005774B0), POSSTAT0+i, NEGSTAT0+i; "Invalid stat index in UnitStat" |
| UnitArmor | 0x00610EC0 | 0x004F54D0 on the armour index (0x00AD2F90: the Resistances.dbc row with flag 1, 0x00634AE0): base = total - pos - neg, total clamped (twice), RESISTANCEBUFFMODSPOSITIVE, NEGATIVE |
| UnitResistance(unit, 0..6) | 0x006101A0 | the active player: 0x004F54D0; another unit: its total clamped, twice, and 0, 0 |
| UnitAttackSpeed | 0x00610A00 | BASEATTACKTIME * 0.001; the off hand's for a player with an item of class 2 in inventory slot 16, unless the active player cannot dual wield (0x00C9EAC8: Player_AddSpell keeps a learned spell whose Effect[0] is 40) |
| UnitAttackPower / Ranged | 0x00610B60 / 0x00610CA0 | round((MULTIPLIER + 1) * x) of the power and both int16 MODS |
| UnitDamage | 0x00610860 | MINDAMAGE..MAXOFFHANDDAMAGE, then MOD_DAMAGE_DONE_POS/NEG/PCT[0] (a non-player: 0, 0, 1) |
| UnitRangedDamage | 0x00610550 | RANGEDATTACKTIME * 0.001, MIN/MAXRANGEDDAMAGE, the bonuses of the school of the first damage with max > 0 of visible item 17 (0x006DE330, the item cache +0xC0/+0xD0) |
| UnitDefense | 0x00610DE0 | for the active player or what it summoned: vtable +0x140: the player's 0x006DE6D0 (the Defense skill's spell, 0x00C9D33C, found by 0x006E0340: the last passive Spell.dbc row whose Effect[0] is 26; its skill line; the slot's value + permanent bonus; temporary bonus + round(bonus(1) - 0.5)), a unit's 0x00734F70 (level * 5, 0) |
| UnitCharacterPoints | 0x00610FB0 | PLAYER_CHARACTER_POINTS1, 2 |
| UnitHasRelicSlot | 0x00611330 | ChrClasses Flags & 8 |
| GetCombatRating(1..25) | 0x0060DDB0 | COMBAT_RATING_1 + i - 1 |
| GetCombatRatingBonus | 0x0060DE70 | 0x006DE410: rating / gtCombatRatings[rows * i + level - 1] * gtOCTClassCombatRatingScalar[rows * (class - 1) + i + 1] (its value after the id), 0 when either is 0 |
| GetMaxCombatRatingBonus | 0x006082C0 | 33.000001311302 (0x00A1F778) for ratings 15..17, else -1 |
| GetBlock/Dodge/Parry/Crit/RangedCritChance | 0x0060DF90 .. 0x0060E230 | PLAYER_*_PERCENTAGE |
| GetSpellCritChance(1..7) / GetSpellBonusDamage | 0x0060E290 / 0x0060E310 | SPELL_CRIT_PERCENTAGE1 + s - 1 / MOD_DAMAGE_DONE_POS + NEG of s - 1 |
| GetSpellBonusHealing, GetPetSpellBonusDamage, GetSpellPenetration | 0x0060E3B0, 0x0060E410, 0x0060E470 | MOD_HEALING_DONE_POS, PET_SPELL_POWER, -MOD_TARGET_RESISTANCE |
| GetShieldBlock, GetExpertise, GetExpertisePercent | 0x0060DFF0, 0x00612BF0, 0x00612CB0 | unsigned; expertise * 0.25 |
| GetArmorPenetration | 0x0060E4E0 | min(bonus(24), 100) |
| GetAttackPowerForStat | 0x0060E560 -> 0x006D7070 | ChrClasses DamageBonusStat == 1: 1 per strength/agility point above 10, else 2 per strength point; + the value in a form with SpellShapeshiftForm flag 0x20 |
| GetCritChanceFromAgility / SpellCritFromIntellect | 0x0060E130 / 0x0060E1B0 | (gtChanceTo*Crit[class, level] * stat + gtChanceTo*CritBase[class]) * 100 |
| GetUnitHealth/ManaRegenRateFromSpirit | 0x00612980 / 0x00612A00 | min(spirit, 50) * gtOCTRegenHP + rest * gtRegenHPPerSpt; sqrt(int) * gtRegenMPPerSpt * spirit + 0.001 |
| GetManaRegen / GetPowerRegen | 0x00612A90 / 0x00612B40 | 0x004F5390: the statics 0x004F5300 (rage -12.5/0, focus 5/5, energy 10/10, runic -12.5/0) + POWER_REGEN_(INTERRUPTED_)FLAT_MODIFIER, + 0.001 |
| HasPetUI | 0x005D3960 | the pet info's pet (0x00C23500; ours: UNIT_FIELD_SUMMON): not a player, a pet number -> 1, and 1 again for a hunter's (0x0071B630) |

The game tables (0x007F6990 by index, the list at 0x00AF4FC0): BarberShopCostBase, CombatRatings, ChanceToMeleeCrit,
ChanceToMeleeCritBase, ChanceToSpellCrit, ChanceToSpellCritBase, NPCManaCostScaler, OCTRegenHP, OCTRegenMP,
RegenHPPerSpt, RegenMPPerSpt, OCTClassCombatRatingScalar; `value(table, a, b)` = values[rows * b + a] with rows from
GameTables.dbc's NumRows by name (0x007F6A10).

## Weapon skills (T-0452)

`PaperDollFrame_SetAttackBothHands` and `PaperDollFrame_SetRangedAttack` are tooltips, not part of the default panels.
The client's Lua entries are `Script_UnitAttackBothHands` (0x00610450; Lua table 0x00AD21D8) and
`Script_UnitRangedAttack` (0x006107D0). Both resolve the unit with 0x0060C1F0 and raise
`Usage: Unit<...>("unit")` for a non-string argument.

| Function | Address | Reads |
|---|---|---|
| UnitAttackBothHands | 0x00610450 -> vtable +0x144 | for the active player, or a unit whose UNIT_FIELD_SUMMONEDBY is the active player: calls the slot twice (hands 0 and 1), raises each modifier to -base so base + modifier is not negative, and pushes **base, modifier** twice; 0 four times otherwise |
| Player_GetAttackBothHands | 0x006E0C30 | vtable +0x12C (0x006E04D0) gives the item in the hand: byte 0 is its class, byte 1 its subclass, or 0x006337C0's unarmed index when empty. 0x00C9EB50[subclass] is the skill's spell; SkillLineAbility_Find (0x00812410) with the unit's race and class (+0x44/+0x45 of its fields) gives the skill line in the row at +4; 0x006DC230 gives its slot value and temporary bonus (the latter only for the active player). The modifier adds the whole points of ratings 0 and 20 (hand 0) / 21 (hand 1) |
| UnitAttackBothHands, non-player | 0x00734FA0 (generic unit vtable +0x144, beside 0x00734F70's defense) | level * 5 and 0, once per hand |
| UnitRangedAttack | 0x006107D0 -> 0x0071B740 -> 0x006E0D30 | only when bit 4 (TYPE_PLAYER) of OBJECT_FIELD_TYPE is set, else 0, 0; pushes **base, modifier**, without the clamp |
| Player_GetRangedAttack | 0x006E0D30 | the same skill lookup for hand 2 (0x006E04D0's slot 2), plus the whole points of ratings 0 and 22 |

0x006E0340 (`Player_InitSkillSpells`) fills 0x00C9EB50 by walking Spell.dbc **backwards**: a passive spell
(Attributes 0x40) with EquippedItemClass 2 and exactly one bit in EquippedItemSubClassMask is stored for that
subclass, the first row (seen last when walking backwards) winning; the index is bounded by ItemSubClass.dbc's
highest weapon subclass + 1 (0x00C9EB4C, 0x006D3010). 0x006DC230 calls CGPlayer_C_FindSkillSlot/GetSkillSlotValue and reads the signed low
short of the slot's bonus field for the active player. Both vtable methods turn each rating bonus into whole
points with `(int)round((float)Player_GetRatingBonus(rating) - 0.5f)` (0.5f is 0x00AD9F58), so the ratings are
rounded separately, not after summing.

Ours: `StatTables::weaponSpells` builds the same table, `ow::ui::weaponSkill` resolves the spell, skill slot and
ratings, and `ow::ui::weaponSkillValues` in `src/ui/include/ow/ui/stat_api.hpp` adds them with the both-hands-only
clamp (T-0506: the clamp raises the **modifier**, and each hand is pushed base then modifier). `UnitRangedAttack`
moved from the `zeros2` placeholder in `game_api.cpp` to `stat_api.cpp`. The empty-hand index comes from
0x00634CC0's weapon-class ItemSubClass.dbc row with flag 4 in its byte-16 field; 0x006337C0 returns that row's
**subclass id** (13 in the stock DBC, spell 203 / Unarmed), not the field value 5 and not subclass 0. Live check
(T-0506, Owcastbar): the original and ours both answer `UnitAttackBothHands("player") = 28 0 1 0` and
`UnitRangedAttack("player") = 1 0`. Remaining gaps: the disarm check in 0x006E04D0 is not modelled, and
`GameWorld::spellSkillLine` uses the active player's race and class while the client's 0x00812410 takes them from
the unit asked about (only visible for another player's ranged skill).

## The Pets tab

PetPaperDollFrame_UpdateIsAvailable hides it without a pet UI (HasPetUI) and without companions; it runs on
PET_BAR_UPDATE among others. At world entry 0x00528010 fires PLAYER_LOGIN (0xFD) and PLAYER_ENTERING_WORLD (0xFF),
then clears the pet info (0x005D6E60 -> 0x005D6900), which always ends in 0x005D4AD0's PET_BAR_UPDATE (0x159). The
companion lists are filled before (SMSG_INITIAL_SPELLS, 0x006E7F50), so a character with companions keeps the tab.

## The model

`PlayerModel:SetUnit` (0x005978E0) keeps the unit's GUID (+0x368, 0x005977E0) and, when the unit is there, copies its
model (0x005975E0, vtable +0xFC); RefreshUnit (0x00597B00) copies it again. The frame's camera (CGCharacterModelBase,
vtable 0x00A144B0; DressUpModel's 0x00A146C0; +0xF8 0x005977C0 -> 0x005974A0): the model's camera of type 1
("character info") through the header's camera lookup (+0x118/+0x11C, 0x0095F540(1) -> 0x00827960); without one a new
camera (0x004BF770; parameter ids 7 position, 8 target, 1 ?, 2 far, 3 near, 0 ?, 4 fov) at (5.5556, 0, 2.4167)
looking at the centre of the M2 header box (0x004F5E80), fov 0.5 (diagonal), near 1/36, far 5000. The frame's light
(0x00597370, the CGxLight at +0x2B0): ambient 0.7, diffuse (0.8, 0.8, 0.64), direction (0, 1, 0). GetFacing
(0x00961040) answers the facing SetRotation and SetFacing set (+0x328).

Ours: `app::UiModelScenes` (ui_model.cpp) draws each PlayerModel frame's unit through a world::World of its own,
recorded into the 2D layer at the frame's place (`Draw2d::record`); matches the original's size and framing for
Owtwo. The weapons are in hand where the original sheathes them (T-0076, as in the world), and the lighting is a
little brighter.

### DressUpModel's own methods (T-0453)

The DressUpModel Lua table at 0x00ACF54C (next to PlayerModel's 0x00ACF514) registers only three methods:

| Method | Address | What it does |
|---|---|---|
| Undress | 0x00597E90 | 0x00597BA0: removes the twelve CCharacterComponent slot items from the copy and clears its two hand-weapon records (+0x384, +0x38C, slots 0xF/0x10); the ranged slot is untouched. |
| Dress | 0x00597ED0 | `CGCharacterModelBase_SetUnitGuid` on the kept GUID (+0x368/+0x36C): rebuilds the copy from the unit's fields (0x005989E0 reads race, customisation and PLAYER_VISIBLE_ITEM_n 0..18). |
| TryOn | 0x00598830 | 0x00597FC0 -> 0x005980D0: a numeric item entry, an `item:` link's entry (with gem fields) or a name/enchant lookup (0x00754C30); puts that item's display id on the copy only. Anything else raises `GameError_Show(0x15)` = ERR_NOT_EQUIPPABLE (the table 0x00AC8AF0, kind 2). |

0x005980D0's switch on `ItemStats+0x28` (inventory type) picks the CCharacterComponent slot: 1 head, 3 shoulder,
4 shirt, 5/20 chest, 6 waist, 7 legs, 8 feet, 9 wrist, 10 hands, 19 tabard (component 9), 16 cape (component 10);
13/17/21/25, 15 and 26 attach to the main-hand record (0xF), 14/22/23 to the off-hand record (0x10), with an
alternation between the two for one-hand weapons when dual wielding; 2/11/12/18/24/28 have no drawn slot. The
component slot 11 the quiver uses is cleared by Undress but is not reached by this switch. TryOn never writes the
player's fields. The copy's slots at +0x384/+0x388 (main hand) and +0x38C/+0x390 (off hand) hold the item's display
id, inventory type and model flags.

Ours: `ui::Frame::ModelScene::dressItems` keeps per-equipment-slot item entries for the frame (no value: keep the
unit's item, 0: remove, other: wear), with a serial that makes `UiModelScenes` copy the unit again.
`app::applyDressItems` applies them to the copied `Look` through `LookResolver::equipmentForItems`, the same cache/
Item.dbc lookup that reads a unit's visible items. Ours models the eleven component slots the switch reaches (the
client's twelfth, the quiver, is bag display ids here); TryOn maps each inventory type to its protocol slot, with
ranged weapons on the main-hand record as in 0x005980D0. The three Lua methods are registered only for DressUpModel
(PlayerModel's SetUnit/SetRotation/RefreshUnit/SetCreature stay available). No live comparison was made for this
ticket: an original `Wow.exe` was already running and was not driven. Doctests cover the override and the Lua
methods. `enchant:` links and the client's alternation between the two hand-weapon records are not modelled.
