# The action bar: pages, bonus bars, items

How the client decides what a main-bar button does (T-0164). The 144 slots themselves come from the server
(SMSG_ACTION_BUTTONS, docs/protocol/spell.md); everything here is the client's own.

## Which slot a button shows

FrameXML's `ActionButton_CalculateAction` (Interface\FrameXML\ActionButton.lua): button `id` (1..12) on page `page`
is slot `id + (page - 1) * 12`. On **page 1**, when `GetBonusBarOffset() > 0`, the bonus bar is shown over the main
bar and its buttons use page `NUM_ACTIONBAR_PAGES (6) + offset`; on pages 2..6 the page wins. So slots 0..71 are
pages 1..6, 72..119 the bonus bars 1..4 and 120..131 the possess bar (5).

`ChangeActionBarPage(n)` (`Script_ChangeActionBarPage` 0x005A7F60) takes 1..6 and stores it 0-based in 0x00C1E598.
`ActionBar_PageUp/Down` step through the viewable pages (all six, until the multi-bars hide some) and wrap.
Default keys (`WTF\DefaultBindings.wtf`): Shift+1..6 ACTIONPAGE1..6, Shift+Up / Shift+wheel up PREVIOUSACTIONPAGE,
Shift+Down / Shift+wheel down NEXTACTIONPAGE. (Ctrl+1..0 are BONUSACTIONBUTTON1..10: the stance bar, not slots.)

## The bonus bar offset

`GetBonusBarOffset()` returns 0x00C1E59C, set by `ActionBar_UpdateBonusBarOffset` 0x005A83C0 from the player's form
(`UNIT_FIELD_BYTES_2` byte 3): its SpellShapeshiftForm.dbc row's **BonusActionBar** (file offset 4), or **5** when
the form has any of its 8 preset spells (file offset 0x6C; `0x005A7C50`). A possess/vehicle state (0x00C1E5A0) forces
5. Measured from the DBC: Battle/Defensive/Berserker Stance 1/2/3, Cat 1, Bear and Dire Bear 3, Moonkin 4,
Stealth 1, Shadowform 1.

Ours: `ow::app::actionSlot`, `bonusBarOffset`, `next/previousActionPage` (`include/ow/app/action_bar.hpp`),
used by `SpellBar`. Verified live: Owtwo (warrior, Battle Stance) sees Attack and Heroic Strike in slots 72/73.

## The forms bar (T-0384)

FrameXML's `ShapeshiftBarFrame` (BonusActionBarFrame.lua) shows the **forms list** 0x00BE8E2C (count 0x00BE8E28):
8-byte entries, the spell id, **+4** `Spell_C_CanCast`'s answer with no target, **+5** `Spell_C_HasPower` failed.

- **Filled** by `SpellBook_AddSpell` 0x00542030 for a learned spell whose AttributesEx2 lacks 0x2 and that has an
  effect applying MOD_SHAPESHIFT (aura 36) or AttributesEx2 0x10 (paladin auras, death knight presences). Hidden
  spells (Attributes 0x80) are not left out. A new spell is appended and the list qsorted by `0x0053C680`:
  **StanceBarOrder** (Spell.dbc field 215, in-memory +0x25C) ascending, -1 last, two negatives by spell id. A rank
  that replaces one (`replaces` argument) takes its entry's place without a sort, and is not added when the old one
  was not there. Each change fires **UPDATE_SHAPESHIFT_FORMS** (0x178). `SpellBook_RemoveSpell` 0x0053FAD0 takes a
  spell out (unless it is being replaced) and fires 0x178 too.
- **Flags** refreshed by 0x0053CF10 (on the events that change usability) and 0x0053D1B0 (power changes, only the
  +5 flag of entries with +4 set); either fires **UPDATE_SHAPESHIFT_USABLE** (0x17A) when an entry's castable
  (+4 and not +5) changed.
- **UPDATE_SHAPESHIFT_FORM** (0x179): 0x006DA130 (the form byte's callback, registered by 0x006E5180, which also
  updates the bonus bar offset), 0x006E7F50 on entering the world in a form (0x00721CA0), and the player's aura
  update (0x00722090 add, 0x00727760 remove) for a listed spell without aura 36: a paladin aura has no form byte.
- **UPDATE_SHAPESHIFT_COOLDOWN** (0x17B): `SpellBook_SignalCooldown` 0x0053BAC0, between ACTIONBAR_UPDATE_COOLDOWN
  and SPELL_UPDATE_COOLDOWN, while the list has any entry.
- **On** (0x00802CB0): a spell with an activeIconID (Spell field 134), or a companion, is on while a positive
  (aura flag 0x10) aura of it is on the player. Its other branches (a companion's summoned critter, a matching
  MOUNTED aura) are in docs/re/companions.md (T-0435); the +0x9F4 override (which also zeroes the form everywhere)
  is not modelled.
- **Shapeshifted** (0x00721CA0) is a form byte whose SpellShapeshiftForm row lacks flag 1: the warrior stances
  (flags 0x7), Stealth (0x1) and Shadowform (0x9) are not, so `Unit_CheckSpellShapeshift` 0x0072BAC0 lets
  Attributes 0x10000 spells (the stances themselves) be cast in them.

The functions: `GetNumShapeshiftForms` 0x0053C0B0 the count; `GetShapeshiftFormInfo(i)` 0x0053DE90 icon (the
active icon while on and it has one), name, isActive, isCastable (on, or +4 and not +5), nothing past the list or
without the player; `GetShapeshiftForm([flag])` 0x0053DE10 -> 0x0053D4B0 the last entry that is on (1-based), else
count + 1 while the form byte is set, else 0; a true flag (0x00815500's reading) gives 0 without a form byte;
`CastShapeshiftForm(i)` 0x0053C0F0 `Spell_C_CastSpellById`; `GetShapeshiftFormCooldown(i)` 0x0053C180
`Spell_C_SpellCooldownLeft`'s start, duration, enable, or 0, 0, 1 past the list; `CancelShapeshiftForm` 0x0053DE60
-> 0x00726CE0 walks the player's positive auras and cancels the one with aura 36 (0x24) whose misc value is the
form byte, passing slot -1 to 0x00802F80. A form on the forms bar is not turned off from tainted Lua code (the
`Script_taintCurrent` branch of 0x00802F80). Event names: the table 0x00C24EB0 filled by 0x00608880.

Ours: `ow::app::Spellbook::forms`, `spellOn` (spell_rules.hpp), `SpellBar::updateForms`, the functions in
`src/ui/src/action_api.cpp`, the events in `ActionWatch::formEvents`. `SpellBar::cancelShapeshiftForm` and
`SpellBar::turnSpellOff` (T-0397) implement the two cancel paths. Verified live on Owtwo (Battle Stance): a tainted
`CancelShapeshiftForm()` sent no CMSG_CANCEL_AURA, the secure call sent spell 2457, and the server removed the aura.

## The pet bar (T-0196)

`SMSG_PET_SPELLS` (0x179, `0x005D6B90`): u64 pet guid - **0 means no pet**, the client clears the bar and reads no
further; then u16 creature family, u32 duration, u32 state (byte 0 the react state, byte 1 the command state:
AzerothCore writes `uint8 react, uint8 command, uint16 0`), 10 x u32 action slots, u8 count + count x u32 spells,
u8 count + count x (u32 spell, u16 category, u32 cooldown, u32 category cooldown with its top bit a flag).

A slot is an id in the low 24 bits and a kind in bits 24..29 (`& 0x3F`; the top two bits are a spell's autocast
state). Kinds: **1 and 8..0x11 a spell** (an empty spell slot comes as kind 1, id 0: no spell, nothing sent),
**6 a reaction** (0 passive, 1 defensive, 2 aggressive: `PET_MODE_*`, the table at `"PASSIVE" + 0x20 * id`),
**7 a command** (0 stay, 1 follow, 2 attack, 3 dismiss: `PET_ACTION_WAIT/FOLLOW/ATTACK/DISMISS`, the table at
0x00A1A8C0). Their icons are `PET_<name>_TEXTURE` from GlobalStrings.lua.

Pressing one (`CastPetAction(id)` 0x005D67B0, `PetAttack`, `PetFollow` 0x005D5580 = action 0x07000001, ...) ends
in `0x005D4210`, which sends `CMSG_PET_ACTION` (0x175): u64 pet guid, u32 the slot as it is, u64 target (the
player's target unless the caller names one). A reaction or stay/follow is shown at once (`0x005D2FF0`,
`0x005D3020`); an attack first starts the pet's melee on the client. Keys: Ctrl+1..0 (BONUSACTIONBUTTON1..10 ->
`BonusActionButtonDown` -> `PetActionButtonDown`).

FrameXML reads the bar through `GetPetActionInfo(index)` (`0x005D4EC0`): seven values, name, subtext, icon,
`isToken`, `isActive`, `autoCastAllowed`, `autoCastEnabled`. Spell slots answer the Spell.dbc name/rank/icon and
the slot's top two bits; commands and modes answer their global-string keys (`PET_ACTION_ATTACK`,
`PET_AGGRESSIVE_TEXTURE`, ...), 1 for `isToken`, and `isActive` from the pet's react/command state (attack also when
the pet has a target). Out of range 1..10, an empty slot or no pet: seven nils. `IsPetAttackAction(index)` is the
attack command (`0x005D41B0`) and pushes a **Lua boolean** (`0x0084E4D0` = lua_pushboolean), true only for the
attack command; `GetPetActionsUsable` and `GetPetActionSlotUsable` (`0x005D3E80`/`0x005D3FD0`) require a pet
owned by us and answer the client's 1 or nil. `GetPetActionSlotUsable` picks the spell branch by **kind alone**
(`0x005D3FD0`), so an empty spell slot (kind 1, id 0) looks up spell 0, finds nothing and answers nil.
`GetPetActionCooldown(index)` (`0x005D5280`, indices 1..9) gates on the same kind-only test: an empty spell slot
still reports enabled = 1 with no cooldown, while commands and modes report 0. Live on Owhunt's boar (T-0512):
slots 4..7 (Growl/Gore/Bite and the empty spell slot) answered 0, 0, 1 for start/duration/enabled and nil for
slot 7's usability; slots 1..3 and 8..10 answered 0, 0, 0.
`GetPetHappiness` (`0x005D3B00`) returns 1/2/3 and 75/100/125 from the pet's POWER5 against the one- and
two-third steps, or nil, 0 without a hunter pet. `UnitName("pet")` reads the pet-name cache (`0x0067EA30`, the
answer to CMSG_PET_NAME_QUERY keyed by UNIT_FIELD_PETNUMBER), not the creature cache's name: Owhunt's boar is
"Boar", not "Mottled Boar" (T-0512).

Verified live (2026-10-21): Owlock (warlock) summoned an imp; the server's 112-byte SMSG_PET_SPELLS parsed (react
passive, command follow; attack/follow/stay, Firebolt, three empty spell slots, the three modes), the bar drew
above ours, and pressing slot 3 sent CMSG_PET_ACTION 0x07000000 (stay).

## Using an item (T-0194)

An item slot (action type 0x80, the item's entry) goes through UseAction's body `0x005ABBC0`:
- **Which item:** Item.dbc's InventoryType 0 (not wearable) -> the first carried one (`0x00754A20` over
  `0x007546F0`'s walk: the inventory slots in order, into each bag as its slot 19..22 comes, so the bags before the
  backpack 23..38). Wearable -> the worn one is used (a trinket); one only in the bags is put on instead
  (`0x006DFEE0`; `SpellBar::useItem` still logs this as not done). None carried: nothing happens.
- **Which spell** (`0x00707C60`): the first of the item's five ItemStats spells whose trigger is 0 (ON_USE); with
  none, an enchantment's use spell (not done). An item without one may still open (ITEM_FLAG_HAS_LOOT 0x4,
  CMSG_OPEN_ITEM), unwrap (ItemStats flags 0x200, cursor branch 0x006D67E0 or CMSG_OPEN_ITEM 0x006DCE70) or be a
  charter (0x2000) in `0x00708C20` - not done by us. T-0368 added the readable-item branch (page text or
  ITEM_FIELD_FLAGS 0x200 -> `CMSG_ITEM_TEXT_QUERY`) and the bind-on-use confirmation to `SpellBar::useItemAt`.
- **The checks** are the spell's (Spell_C_CastSpell), with the item: ITEM_FLAG_NO_REAGENT_COST (0x10000000) skips the
  reagents, and a LEARN_SPELL effect with EffectTriggerSpell 0 teaches the item's spell with trigger 6 (a tome or a
  recipe; `0x00739650`), so a known one says ERR_SPELL_ALREADY_KNOWN_S.
- **The packet:** `CMSG_USE_ITEM` (0xAB) = u8 bag (`0x006D29F0` of the item's container: 0xFF for the player, else the
  bag's equipment slot 19..22), u8 slot (`0x00589C00`: the inventory slot, 23..38 in the backpack and 0..18 worn, or
  the index in the bag), u8 cast count, u32 spell, u64 item guid, u32 glyph index (0), u8 cast flags, then the
  targets as CMSG_CAST_SPELL has them. AzerothCore reads the same.
- **The button** (ActionButton.lua): the item's icon (Item.dbc display -> ItemDisplayInfo.dbc InventoryIcon[0]),
  greyed with none carried, and GetActionCount's count for a consumable or a stack.

Ours: `ow::app::findItem`, `carriedCount`, `useSpell`, `learnedSpell`, `SpellBar::useItem`, `net::buildUseItem`,
`Session::useItem`. Putting an action on a slot: `CMSG_SET_ACTION_BUTTON` (0x128, from AzerothCore's table): u8 slot,
u32 action; the server keeps it and says nothing (`Session::setActionButton`, `--set-action SLOT TYPE ID`).

**Checked on the server** (2026-10-27, Owdwarf, a level-10 dwarf hunter): its starting bar has Refreshing Spring Water
and Tough Jerky on buttons 11/12; pressing 12 sent CMSG_USE_ITEM (bag 0xFF, slot 24) for 433 Food and the server
started it. `--set-action 11 128 6948` put the Hearthstone on button 12 (the next login's SMSG_ACTION_BUTTONS had
it); pressing it sent spell 8690 from backpack slot 25, SPELL_START 10 s, SPELL_GO and the teleport home. Its
cooldown: the client starts it itself on SPELL_GO (T-0265, spell-rules.md "Cooldowns"); a second press is refused
with "Item is not ready yet." and nothing is sent.

## The Lua API (T-0328)

FrameXML's action bars, spellbook and casting bar run on the client's own functions, which we answer through
`ui::GameWorld`'s "spells and action bars" section (`src/ui/src/action_api.cpp`; the app's `HudWorld` answers from the
HUD's `SpellBar` and the session). The client's tables: actions at **0x00ACF9E0**, spells at **0x00ACCCE0**.

- Action slots live at 0x00C1E358[slot] (144). The type is in the top nibble (0x005A8160): 0 spell, 4 macro, and an
  item comes through 0x005A7890. `GetActionInfo` (0x005A8F10) returns "spell", the book index + 1, "spell" and the
  id; "item" and the id; or "macro" and the macro's index + 1 (0x00564AB0: the macro's place in the list 0x00BEAE20,
  -1 when it is not there, so 0). A companion spell gives "companion", its index + 1 and "CRITTER"/"MOUNT"; an
  equipment set "equipmentset" and its name (T-0434, docs/re/equipment-sets.md); the companion lists:
  docs/re/companions.md (T-0435). A **type 0x10** word is the pet/vehicle bar: `PetInfo_UpdateActionBar`
  (0x005D4AD0) -> `FUN_005AB800` (0x005AB800) writes `0x10000000 | index` into slots 120..131; `GetActionInfo`'s
  0x10 branch reads the spell id from the SMSG_PET_SPELLS action list at 0x00C23508 through `FUN_005A80E0`
  (0x005A80E0) and answers "spell", 0, "pet", 0 on Stampy's empty bar (T-0511, live).
- **The macro list** (0x00BEAE20, 72 ids, built by 0x00566240): the account's macros at 0..35 and the character's
  at 36..71, each set sorted by name ignoring case (qsort with 0x00564A80 -> 0x0076E780). A macro record
  (0x006F6020 by id): +0x20 name, +0x60 icon name, +0x564 its spell and +0x568 its item as its lines name them
  (0x005650C0), +0x56C a pet's. Ours: `HudWorld::macro` over the session's macros (account data 4 and 5).
- **A macro's spell and item** (T-0433; ours: `ow::ui::macro`, `macro_resolve.cpp`, and `macroTarget` in
  action_api.cpp).
  - **The lines kept** (0x00565C40, on each body change; record +0x588 {command, begin, end} x +0x584): the body
    (+0x160) is read line by line (split at '\n', trimmed of spaces), each split at its first space into a word and
    the rest (trimmed). The word is `#show...` (strncmp, so the case counts; `#showtooltip` sets +0x570) or one of
    the table 0x00ACE300, built on first use from the globals SLASH_<name>1..9 (up to the first nil or empty one,
    the same byte length and 0x0076EA40, which ignores case): SLASH_CAST 2, SLASH_CASTRANDOM 3,
    SLASH_CASTSEQUENCE 4, SLASH_USE 2, SLASH_USERANDOM 3, SLASH_EQUIP 5, SLASH_EQUIP_TO_SLOT 6 (#show is 1).
    Other lines, and lines with nothing after the word, are passed over. A rest of exactly `none` (0x005EEB30, the
    case counts) ends the reading. The macro becomes dynamic (+0x574) for a cast sequence, a rest starting with
    '[', or one starting with a digit (for /equipslot: after its own slot number and spaces). The line is kept;
    the reading ends after a #show line or once a kept line leaves the macro static. A dynamic macro is linked into
    the list 0x00ACE2A4 when +0x560 > 0. Then 0x005650C0.
  - **The option** (0x005F0DF0, also SecureCmdOptionParse's): options split at ';'; each is any number of
    `[conditions]` groups and its value (what follows the last ']'). The first group that passes (0x005EF5C0; the
    rest are not tested) or an option with no group picks that value, trimmed. An empty group passes. No ']' leaves
    the value empty. A group's text (at most 1023 bytes) is looked up by `SStrHashUTF8I` in the cache
    0x00C243A8/0x00C243B0 (0x00617C50); on a miss the entry's name is copied and 0x005F0BB0 compiles it. Ours keeps
    the group as a view into the body and compiles it on each test; the cache is not modelled.
  - **The conditions** (T-0437, static decompiles, no live comparison): 0x005F0BB0 makes two passes over the
    group split at ',' (spaces trimmed at both ends of each part): one counts the conditions, the next fills
    0x18-byte records at +0x28 and allocates their argument arrays. `target=<unit>` (7-byte prefix) and `@<unit>`
    are not conditions: each sets the group's unit at +0x18/+0x1C (trimmed, last one wins). 0x005F0040 handles one
    condition: a leading two-byte `no` (only when the part is at least 3 bytes long) sets +0x14, the name ends at
    the first ':', and the arguments after it are split at '/' and trimmed into 8-byte ranges. The name table
    0x00AD14D8 has 33 names, compared case-sensitively with `SStrNCmp`: `combat, exists, help, harm, party, raid,
    dead, flyable, indoors, outdoors, swimming, flying, mounted, stealth, group, stance, form, pet, modifier, mod,
    button, btn, actionbar, bar, bonusbar, equipped, worn, channeling, spec, vehicleui, unithasvehicleui, cursor`.
    The empty name is entry 0, whose function 0x008C8DE0 always answers true (so `[ ]` passes); an unknown name
    raises GameError 0x23E. Names sharing an entry in the function table 0x00AD1560: mod/modifier 0x005EF040,
    btn/button 0x005EF0D0, bar/actionbar 0x005EF200, worn/equipped 0x005EFD70, form/stance 0x005EEFB0.
  - **Testing a group** (0x005EF5C0): the group's unit (at most 31 bytes plus a NUL) is resolved with
    `Script_ResolveUnitToken(unit, guid, emptyIsTarget=1)`; each record calls
    `table[function](unitGuid, record+4)`, then +0x14 (`no`) inverts its answer. With an argument, 0x005EEB00
    parses its leading digits and the function's value is compared with that number; without one, a nonzero value
    passes. All records must pass (the loop stops at the first failure); zero records pass. The unit range is
    returned for the action's +0x578/+0x57C.
  - **Ours** (`macro::compileConditions`/`macro::conditionTest`, `macro_facts.cpp`, T-0509): all names, aliases,
    units, arguments, negation and the AND are implemented with doctests. `macroFacts()` answers the table's
    conditions from the state the client's functions read: combat from the player's/pet's UNIT_FIELD_FLAGS
    0x80000 (0x005EF710); exists/help/harm/dead from the resolved unit's object and `canAssist`/`canAttack`
    (0x005EED70/0x005EF7B0/0x005EF830/0x005EF8B0); party/raid/group from SMSG_GROUP_LIST's party and raid flag
    (0x005EEDE0/0x005EEE20/0x005EEED0); indoors/outdoors from the minimap's indoor flag (0x005EF980/0x005EF9E0);
    swimming/flying/mounted/stealth from the mover's flags, UNIT_FIELD_FLAGS and UNIT_FIELD_BYTES_1 byte 2's creep
    bit (0x005EFA40/0x005EFAA0/0x005EFB00/0x005EFB70); stance/form from the active form (0x005EEFB0); pet from
    the charm/summon's display name (0x005EFBD0); modifier/button from the host's keyboard and last click
    (0x005EF040/0x005EF0D0); actionbar from the 1-based action page (0x005EF200); bonusbar from the bonus offset
    (0x005EF270); equipped/worn from the worn items' class/subclass names (0x005EFD70 -> 0x00517740; the
    equipment-location names at g_equipLocationNames 0x00AC7FD8); channeling from the player's channel
    (0x005EFEB0); spec from the active talent spec + 1 (0x005EF2E0, DAT_00C20FF4); vehicleui/unithasvehicleui
    from VehicleSeat.dbc flag 0x20000000 (0x005EF430/0x005EF470); cursor from the cursor's type (0x005EF490).
    Numeric arguments compare as 0x005EEB00's leading digits. Facts whose source is not modelled (e.g. zone
    flyable) stay false where the client's state is absent; no condition is guessed true. `Script_SecureCmdOptionParse`
    (0x00564AE0) is registered and returns `(value, unit)` — `nil` for an absent unit, no results when nothing
    picks — with 0x005EF5C0's outUnit copied only by an all-pass test. The 35 answers in
    `.re-cache/T-0505/orig.txt` are a doctest fixture. Still not modelled: passing the option's unit into
    Macro_Resolve's +0x578/+0x57C.
  - **The target** (0x005650C0; +0x568 item, +0x564 spell, +0x56C the spell is the pet's, +0x578/+0x57C the
    option's unit; returns whether they changed): the first kept line whose option picks something non-empty (a
    line without '[' always does) decides. /castrandom takes the first of its comma list; /castsequence asks the
    Lua QueryCastSequence(rest) (0x00564900: three results, the second's text, else the third's; on an error the
    rest stays); /equipslot drops its slot number. A value starting with a digit is an inventory slot: `n` is the
    player's slot n - 1 (0..22: equipment and the bag slots), `0 s` the backpack's (s - 1 + 23, at most 38; s = 0
    gives 22), `b s` bag b (1..4)'s slot s - 1 within its size. Else the name (at most 1023 bytes) is an item
    (0x00709DE0) or, except for /equip and /equipslot, a spell in the books (0x00540200). Found: item and spell
    (spell 0 with an item). Nothing found (a name or an empty slot): item 0, spell **0xFFFFFFFF**. No line: 0, 0.
  - **The item by name** (0x00709DE0): the number after an `item:` anywhere in the text, else the name table
    0x00CA1168 (hash 0x0076F640 and compare 0x0076EA40, both folding case), filled by 0x0070AA40 from each item
    object the client makes (its name with the random suffix, 0x00706D70; record +0x18 the entry). Ours: the item
    objects there are now, by their cached names (no suffix); GetItemInfo and GetItemCooldown by name use it too.
  - **The spell by name** (0x00540200): a leading '!' dropped; the text as a name (0x0053F5E0), then the part
    before its first '(' with the rank up to the next ')'.
  - **The icon** (Macro_GetIcon 0x00566AC0): a dynamic macro (with +0x560 0) is worked out again first. The
    record's own icon unless it is `INV_Misc_QuestionMark` (strcmp); then the item's (the item cache record +0x10
    display, ItemDisplay_InventoryIcon, under the icon directory 0x00634910(3)); else the spell's SpellIconID,
    or its ActiveIconID while the player (the pet for a pet spell) has an aura slot of that spell with flag 0x10
    (0x00565510); a spell without a SpellIcon row, or no target, gives the question mark.
  - **The slot's spell** (Action_GetSpell 0x005A8C30 -> 0x005A89F0 for a macro that exists): the spell when it
    names no item (the pet flag too), else the item's use spell; **the slot's item** (0x005A8070 -> 0x005A7A90):
    +0x568. Ours works the target out on each call rather than keeping it in the record.
- `IsUsableAction` (0x005A7E60) reads two per-slot caches, usable 0x00C1DED8 and no-mana 0x00C1DC98, and answers
  `1, nil`, `nil, 1` (only the power is short) or `nil, nil`. `GetActionCount` reads 0x00C1E118 and gives 0 outside
  0..143. `GetActionCooldown` (0x005A91C0) and `GetSpellCooldown` (0x00540E80) return start / 1000,
  duration / 1000 and enable.
- `IsCurrentAction` (0x005AA240): the spell being cast, or the attack spell while the swing is on (player +0xA20).
  `IsAttackAction` (0x005A96D0): Effect[0] is ATTACK (78).
- `PlaceAction` (0x005AB120) swaps the cursor's action with the slot's and leaves slots 120..131 alone. A passive
  spell is refused with GameError 0xAC (ERR_PASSIVE_ABILITY, kind 2: UI_ERROR_MESSAGE). `PickupAction` (0x005ABE70)
  takes the slot onto an empty cursor, and with anything on the cursor (an item too) runs 0x005AB120.
  - **An item on the cursor** (0x005AB120's item branch): the slot gets 0x80000000 | entry and its old action goes
    onto the cursor (the item goes back). Refused (nothing changes) without the player or an Item.dbc row, or when
    the item has no use spell (0x00706B90: the cache's first spell with an id and trigger 0; the client also tries
    the item object's, which adds an enchantment's) and is not worn (InventoryType 0 or 18, a bag). The same item
    already in the slot just clears the cursor. Ours: `placeItem` (T-0432).
- The item slots (T-0351). 0x005A8070 gives a slot's item entry: an item action (top nibble 8, entry & 0x7FFFFFFF)
  or a macro that resolves to an item. Item cache record offsets as these read them: +0x28 InventoryType, +0x5C
  stackable.
  - `IsStackableAction` (0x005A8470): stackable > 1.
  - `IsConsumableAction` (0x005A9360): InventoryType 24 (ammo) or 25 (thrown), or use-spell charges below 0. Failing
    those, the slot's spell (0x005A8C30: a spell action's id, an item's use spell) uses reagents (any Reagent with a
    ReagentCount above 0).
  - `IsEquippedAction` (0x005A88B0): needs the player, an Item.dbc row with InventoryType != 0 and a worn copy
    (Inventory_FindByEntry 0x81). For an item whose charges are neither 0 nor -1 it looks for a worn copy with
    charges left (0xA1) first. If none, a charged copy anywhere (0x20) makes the answer nil. "Anywhere": flags
    without group bits walk the groups 0x247 (0x007546F0, groups tested by 0x00753A50): 1 worn 0..18, 2 the bag
    slots 19..22 (and into the bags), 4 the backpack 23..38, 0x40 the keyring 86..117, 0x200 the tokens
    118..149; not 8, the bank 39..73.
  - `GetActionText` (0x005A7D90): a macro's name (0x00566AA0 record +0x20) or an equipment set's (top nibble 2,
    0x005AE5C0 +0x114). Ours: the macro's; equipment sets are not kept (nil).
  - All of these push 1 (a number), not true.
- `GetCursorInfo` (0x00515200): case 3 is "spell", book index + 1, "spell"; case 8 is "macro", index + 1.
- The spellbook functions take `(index, "bookType")` (0x00540670): the index is 1-based (an FSUB of 1.0), at most
  0x400, and "pet" selects the pet's book. A name such as "Fireball(Rank 2)" is looked up instead.
  `GetSpellInfo` / `GetSpellCooldown` / `GetSpellLink` with one numeric argument take a spell id. A bad index
  (outside 1..0x400) or a missing argument raises "<name>(): Invalid spell slot" (0x00A0B138), the name from Lua's
  debug info (0x00817EE0: "UNKNOWN" without one, as under `pcall(GetSpellName, 0)`; a method call's would be
  "object:name", 0x00817DE0). Measured in the original for all eleven functions that use 0x00540670.
  `CastSpellByName` (0x00540310) does not use it: it checks for a string itself ("Usage: CastSpellByName(name[,
  target])", no quotes) and looks the name up on its own.
- **`GetSpellLink`** (0x005408E0, T-0436): returns the link and the trade link. nil, nil for no spell or a spell
  with Attributes 0x80 and 0x100 both (836, 1843); nothing at all for a name not in the book (0x00540670 fails).
  The link (0x0061E4B0): `"%s|Hspell:%d|h[%s]|h%s"` with the colour 0x00AD2AAC -> "|cff71d5ff" (nothing writes it)
  and "|r" after it. The trade link (0x005DB060) only for a spell whose Effect[0] is TRADE_SKILL (47), whose skill
  line (SkillLineAbility_Find for the player's race and class, 0x005DA5F0) has SkillLine.CanLink (row +0x1C, the
  file's byte 220) and a recipe list: `"|cffffd000|Htrade:%d:%d:%d:%I64X:"` spell, the player's slot value and
  maximum with the permanent bonus (0x0051A250, 0x00594710; slot from 0x006DC1C0, -1 when missing, which the
  client then reads anyway), the player's guid in upper hex; then one base64 character
  ("A..Za..z0..9+/") per six recipes, the first recipe in the lowest bit, a bit set when the player knows the spell
  and the row's race and class masks allow them (0x00810320: 0 allows all; the exclusion masks are not read); then
  `"|h[%s]|h|r"` with the name. Everything goes into a 0x100 buffer; the client gives up when the bits do not fit.
  The recipe list (0x00812030, built once, kept at 0x00D3F690 with count 0x00D3F68C, found by 0x008104A0): in
  SkillLineAbility's table order, each row of a CanLink line other than the one being counted starts an entry
  (row, 1); a row of the counted line adds 1; any other row ends the count. A line's first entry is the one found,
  so it is the run starting at its first row: Tailoring 439 rows from 3908 (all of its rows are in one run).
  Measured on Owcastbar after `.learn 2550 2538 2540 3273 3275`, ours and the original the same:
  `|cffffd000|Htrade:2550:1:75:432:HAAAAABAEAAAAAAAAAAAAAAAAAAAAAA|h[Cooking]|h|r`,
  `|cffffd000|Htrade:3273:1:75:432:FAAAAA|h[First Aid]|h|r`.
- `UnitCastingInfo` (0x00611DF0) gives the start and end in ms and the castID (the cast-count byte, CGUnit_C+0xA5C).
  isTradeSkill and notInterruptible are booleans (false, not nil); notInterruptible (0x0071AB20) is not modelled.
- `UnitChannelInfo` (0x00612090) gives the same eight values without the castID, from the unit's channel
  (CGUnit_C+0xA80 spell, +0xA84 start, +0xA88 end), and only while the clock is before the end. Its text is the
  global `CHANNELING` when the argument is the string "player" (compared without case; "target" gives the name even
  when it is the player) and the spell lacks AttributesEx 0x20000000; otherwise it is the spell's name.
- **`GetSpellInfo`** (0x00540A30, T-0432; checked against the original: a level 10 orc hunter's whole book gives the
  same nine values): the icon is Auto Attack's (Effect 78, 0x005A84D0) or a ranged auto-repeat's (Attributes 0x2
  and AttributesEx2 0x20, 0x005A85E0: nil when it gives none), else the SpellIcon. The cost is
  Spell_C_GetPowerCost and the cost each second (0x007FF100: ManaPerSecond + (level - BaseLevel) * PerLevel, not
  clamped, times SPELLMOD_COST's percentage when positive), both divided by 0x007FDE00 (table 0x00AF5220: 1, 10,
  1, 1, 1000, 1, 10; 1 for a negative type); the cost each second wins when it is 1 or more, and isFunnel is then
  true. The cast time is 0 for a passive (Attributes 0x40), else Spell_C_GetCastTime(spell, pet, 0, allowNegative
  1): Auto Shot's SpellCastTimes row 18 has base and minimum -1000000, so it gives (-1000000 + 500) * the ranged
  attack time / the bow's delay: -908241 for the hunter (Worn Shortbow). Without the player (or the pet for the pet
  book) only these seven. Then the range: 0, 0 for a melee range (SpellRange flag 1, 0x007FF380), else
  Spell_C_GetRangeFor without a target (no combat reach: Auto Shot 5..35), the friendly half when the spell's own
  kind (0x007FE1B0) is 1; a ranged range (flag 2) has its minimum 5 + the DBC's (0x007FF400).
- **The weapon icons**, in `GetSpellInfo`, `GetSpellTexture` (0x0053DC20) and `GetActionTexture` (0x005A97F0):
  Auto Attack's (0x005A84D0) is the form's attack icon (SpellShapeshiftForm +84: Cat 1534, Bear 496; skipped while
  player +0x9F4 is set), else Interface\Buttons\Spell-Reset when disarmed (UNIT_FLAG_DISARMED and a weapon in the
  hand, 0x00718FC0) or with nothing in the main hand, else the main hand item's icon. Auto Shot's/Shoot's
  (0x005A85E0): the ranged slot's item's, unless UNIT_FLAG2_DISARM_RANGED (0x400) or it is thrown (Item.dbc
  subclass 16); `GetSpellTexture` and `GetActionTexture` fall back on the SpellIcon, `GetSpellInfo` does not. An
  item's icon (0x0070AA00 -> 0x0070A910): Item.dbc's DisplayInfoId's ItemDisplayInfo inventory icon (the second
  when the visual level is low and it has one), INV_Misc_QuestionMark without one, in Interface\Icons. A macro's
  (0x00566AC0): its icon, the question mark standing for its spell's or item's icon (see "A macro's spell and
  item" below). Measured: the hunter's Auto Attack INV_Axe_11 (Worn Axe), Auto
  Shot INV_Weapon_Bow_05.
- **`IsActionInRange(slot, unit)`** (0x005A9D50 -> 0x005A94C0): the unit token's guid (0 without one, or for a token
  that names nobody), then Spell_C_CheckTargetAndRange for the slot's spell (Action_GetSpell: an item's use spell
  too); guid 0 asks about the target. Ours: `GameWorld::spellInRange` -> `SpellBar::inRange`. Measured: a hunter
  next to a wolf: Auto Shot 0, Raptor Strike 1, Auto Shot at "player" nil.
- `GetAttribute(prefix, name, suffix)` (0x0049F2D0) is the secure buttons' modifier lookup. It tries, in order,
  prefix..name..suffix, `*`..name..suffix, prefix..name..`*`, `*`..name..`*` and then name.
  `SecureActionButton_OnClick` reaches `UseAction` only through it.

## The spellbook

`SpellBook_AddSpell` (0x00542030) leaves a spell out of the book in these cases:
- Attributes 0x80 (hidden) or 0x20 (trade skill);
- AttributesEx4 0x8000;
- companions and mounts (0x008009B0: Effect[0] SUMMON into SummonProperties slot 5, or aura MOUNTED).

Its tab is the SkillLineAbility skill when SkillRaceClassInfo (0x00810ED0: race and class masks, 0 matches all) has
a row without flag 0x80. Otherwise it goes to tab 0, General (GENERAL_SPELLS, `Interface\Icons\Ability_Kick`).

The sort (0x0053CA70) puts General first, then the skill lines by name. Spells are ordered by tab, then name, then
the number in the rank text, then the rank text. A second list holds only each name's highest rank (0x00BE5D88,
count 0x00BE8D9C) and serves the book when ShowAllSpellRanks is off. `GetKnownSlotFromHighestRankSlot` (0x0053B650)
maps between the two lists. `GetSpellTabInfo` (0x0053BE70) sums the earlier tabs' counts to get both offsets.
`app::Spellbook::book` builds both lists. The data test pins a level-1 human mage's book.

## Events

`ui::ActionWatch` (action_watch.cpp) fires these once a frame from what the world answers:
- ACTIONBAR_SLOT_CHANGED (slot + 1, or 0 when several slots changed), ACTIONBAR_PAGE_CHANGED (0xAF) and
  UPDATE_BONUS_ACTIONBAR;
- ACTIONBAR_UPDATE_COOLDOWN / SPELL_UPDATE_COOLDOWN, _USABLE and _STATE;
- SPELLS_CHANGED (0xF2) and LEARNED_SPELL_IN_TAB (0x1C0, tab + 1, for spells new to an existing book).

The UNIT_SPELLCAST_* events follow **0x007FECC0**, the cast-end function behind the GO, failure and cancel handlers:
- START (0x144) is fired only for a cast that has a cast time.
- At the end it fires SUCCEEDED (0x14A) for result 0xBB, FAILED_QUIET (0x147) for 0x18, 0x1B and 0x69,
  INTERRUPTED (0x148) for 0x28 and 0x29, and FAILED (0x146) for any other result.
- Then it fires STOP (0x145), but only if this was the unit's cast in progress.
- The arguments are unit, name, rank and castID. The event ids come from FrameScript_InitGameEventNames 0x00608880
  (table 0x00C24EB0).

Channels and delays (T-0350) come from three handlers that fire through 0x0060BF60 (unit, name, rank, castID):
- MSG_CHANNEL_START (**0x00801C90**) fires CHANNEL_START (0x14B) and MSG_CHANNEL_UPDATE (**0x00801DB0**) fires
  CHANNEL_UPDATE (0x14C), or CHANNEL_STOP (0x14D) when no time is left. All three carry castID 0.
- SMSG_SPELL_DELAYED (**0x00801B80**) fires DELAYED (0x149) with the cast's castID.
- A channelled spell's GO fires SUCCEEDED first. The channel's state is in docs/protocol/spell.md "Channels and
  delays".

Checked live against the original (2026-11-11, Owcastbar, `.learn 12051`, `CastSpellByName("Evocation")`): both
clients fired SUCCEEDED (castID 1), CHANNEL_START (castID 0) and, 8.0 s later, CHANNEL_STOP; CastingBarFrame showed
"Channeling"; `UnitChannelInfo("player")` gave Evocation, "", Channeling, the icon, an 8000 ms span, false, false.
One difference is left: we fire a frame's cast events after all its packets, so in a SUCCEEDED handler our
UnitChannelInfo already answers, while the original's still gives nothing there.

## Keys

The action keys go the client's way. A key no frame took runs its Bindings.xml command with the global `keystate`
("down", and "up" for runOnUp commands), for the keys WTF\DefaultBindings.wtf binds (`ui::Bindings`,
`Interface::runBinding`). The action commands do (ACTIONBUTTON*, MULTIACTIONBAR*, BONUSACTIONBUTTON*,
SHAPESHIFTBUTTON*, ACTIONPAGE*, NEXT/PREVIOUSACTIONPAGE), and since T-0341 also the movement keys and Escape
(docs/re/bindings.md). `GetBindingKey` (0x0055E9B0) returns every key bound to a command, found by 0x0055E750 (which ignores
case). The load ends in 0x00562B80 copying the set into the current one (3), which fires UPDATE_BINDINGS (event
0x177). ActionButton_UpdateHotkeys answers it with FrameXML's own `GetBindingText` (UIParent.lua). That calls
`GetLocale`, which is in the game table too (0x00AC8680).

## Refusals on screen

The client's cast refusals (Spell_C_CancelCast 0x00808200 -> GameError_Show 0x005216F0 with the code from
0x00807F10: 0x30 ERR_SPELL_FAILED_S and the SPELL_FAILED_ text, the cooldown errors 0x31..0x35, 0x12F.. ERR_OUT_OF_*)
and the HUD's other game errors (ERR_OUT_OF_RANGE, ERR_TOO_FAR_TO_INTERACT, ERR_AUTOFOLLOW_TOO_FAR, ...) are all of
the error table 0x00AC8AF0's kind 2 (checked for every key we use): UI_ERROR_MESSAGE, which FrameXML's
UIErrorsFrame shows. Ours: with FrameXML, `SpellBar::error` hands its text to the game UI (`ui::uiErrorLine`, a
ChatError line whose text is already filled in) instead of the interim HUD's error line (T-0431; seen live:
Owcastbar's Fireball without a target fires `UI_ERROR_MESSAGE "You have no target."`).

The rest of an entry (GameError_Show, T-0432): +0xC below 0x44 is an error speech line (0x00986D00: the character's
voice, `Sound_EnableErrorSpeech`), 0x44 none, and then +8 names a UI sound to play unless empty (0x004C74A0); +0x10
is the chat type for kind 0. Kind 3 goes to 0x00765360. Error 0xB also triggers tutorial 0x39 (0x00530840).
Only four of the 0x2DA rows name a sound (T-0547, docs/re/sound.md "Game errors"): those UI kits now play at
the chat pump; the other rows either say `NONE` or ask for error speech, which we do not reproduce.

## Auto-repeat (Auto Shot, Shoot; T-0432)

The spell being shot is the global 0x00D397D0 (read by 0x007FE130); a second one, 0x00D397CC (0x007FE180), is the
auto-ranged-combat switch below. Either counts for `IsAutoRepeatAction` (0x005A9C10 -> 0x005A9470: the slot's spell,
not a pet's, is one of the two). Events: START_AUTOREPEAT_SPELL (0x1AD) and STOP_AUTOREPEAT_SPELL (0x1AE) when the
first changes while the second is 0, and the other way round (0x00800A00, 0x007FE140, 0x00807560).

- **Start** (0x00800A00, at the end of Spell_C_CastSpell 0x0080CCE0): a successful cast of ours of a spell with
  AttributesEx2 0x20. Any other cast stops a wand's (the auto-repeat spell needs class 2, subclass mask 0x80000).
- **Stop** (0x00807560(send)): nothing without one; else CMSG_CANCEL_AUTO_REPEAT_SPELL (0x26D, empty) when `send`,
  the ranged attack state and animation (player +0xA38 0x200/0x4000, 0x0072AFE0) and the casts of it in flight
  (0x00806440) end, and it clears. Called (send 1 unless said) from: the target cleared (GameUI_SetTarget with
  nothing, ClearTarget, a click on nothing, TargetLastTarget and the other clearers), the target changed with
  `stopAutoAttackOnTargetChange`, `SpellStopCasting` with no cast to stop (it then returns 1), casting the spell
  being shot again (Spell_C_CastSpellById: a toggle), a melee swing (ClientServices_SendAttackSwing), our cast
  failing with NEED_AMMO, NEED_AMMO_POUCH or NEED_EXOTIC_AMMO (SMSG_SPELL_FAILURE, 0x00809C70), Spell_C_CancelCast
  (the spell being shot refused, unless DONT_REPORT; or NOT_READY / SPELL_IN_PROGRESS while shooting a spell with
  AttributesEx3 0x400000, which also sends CMSG_CANCEL_CAST for it), our target's stand state changing (0x0071EE70),
  SMSG_CANCEL_AUTO_REPEAT (0x29C, packed guid, ours: send 0, 0x0072D130) and leaving the world.
- **Auto ranged combat** (0x00D397CC, the `autoRangedCombat` cvar, default 1, and g_rangedAutoAttackSpell 0x00BE5D84,
  the last known spell with AttributesEx4 0x1000000): CGPlayer_C_StartAttack (0x006E4950) sends no swing while
  0x006D71E0 gives a ranged spell; at a unit it may attack it arms the idle-event (every frame) tick 0x006E2BE0
  (player +0x1858 | 2, | 4 when out of melee range). The tick, with the player and the target: no cvar or spell ->
  0x00D397CC = 0; in melee range (0x0071B820: both combat reaches + 4/3, at least 5, 3D) swing unless swinging,
  +0x1858 &= ~4; shooting already -> nothing; a target it may not attack -> CGPlayer_C_OnCancelCombat; +0x1858 & 8
  -> 0x006CF2A0; within the spell's minimum while swinging -> nothing; else stop the swing (0x006D5F70), set
  0x00D397CC (START) and, with the target ahead (facing vector . delta > 0), neither moving nor turning (movement
  flags & 0x33) and within the maximum, cast the spell (Spell_C_CastSpellAsPlayer). CGPlayer_C_OnCancelCombat
  (0x006E1660: SMSG_CANCEL_COMBAT, SMSG_ATTACKSWING_DEADTARGET 0x148 and _CANT_ATTACK 0x149 in 0x00756800,
  GameUI_ClearTarget 0x005241B0, ...) clears it, stops the shooting when that is the ranged auto attack and disarms
  the tick. Seen in the original: a hunter's wolf closing in fired START then STOP within 0.3 s; ours (T-0432,
  Owhunt at a Young Wolf 11.8 yards away, Auto Attack pressed): START, Auto Shot cast, the wolf closes and is
  meleed, STOP once it dies.

Ours (T-0432): `Session::autoRepeat`, `startAutoRepeat`, `stopAutoRepeat`, `autoRangedPending`, SMSG_CANCEL_AUTO_REPEAT,
the combat cancels (SMSG_CANCEL_COMBAT, 0x148, 0x149: `combatCancels`); the casts and refusals in `SpellBar` (`send`,
`refusedAutoRepeat`, `cancel`, the Interrupted event, `rangedAutoAttack`); the target and the switch in `Hud`
(`setTarget`, `rangedAttackSpell`, `armAutoCombat`, `tickAutoCombat`, `cancelAutoCombat`); the events in
`ui::ActionWatch` (polled). Not done: the target's stand state stop (0x0071EE70), the in-flight casts and animation
the stop ends, StartAttack's third argument (+0x1858 | 8) and the cast result 0xBB it records (0x007FE190).

## Cooldown frames

CGCooldown's methods (table 0x00AD13A4): SetCooldown, SetReverse/GetReverse (+0x2AC) and SetDrawEdge/GetDrawEdge
(+0x3D8). Fields: start ms +0x29C, duration ms +0x2A0, elapsed ms +0x2A4, phase +0x2A8 (0 sweep, 1 the star's
second), star4.blp +0x2B0, edge.blp +0x3D4 (both loaded by the first SetCooldown: nothing is drawn before).

- **SetCooldown** 0x005ECE80 rounds both arguments to whole ms; 0x005ECD70 stores them, elapsed 0, phase 0, loads
  the textures, sets the colours (0x005EC790), resets the geometry (0x005EBF20) and **shows the frame** (0x0048F660).
- **The step**, OnLayerUpdate 0x005EC8F0 (its vtable slot at 0x00A1D178, after CSimpleFrame_OnLayerUpdate, so only while
  shown): elapsed = now − start (unsigned, so a start in the future counts as over). Once elapsed ≥ duration: in the
  sweep, without SetReverse the star's second starts (start = now, duration 1000, phase 1); with SetReverse elapsed
  stays duration − 1 (the shading stays nearly whole until something else hides it); in the star's second the
  phase goes back to 0 and the frame **hides itself** (0x0048F620, OnHide runs). Then the geometry (0x005EC1E0).
- **Colours** 0x005EC790 (also on an alpha change, 0x005EC8C0): in the sweep the shading is black at 0xA0 × the
  frame's alpha and the edge white at the frame's alpha, the star 0; in the star's second the other way round, the
  star tinted 0x50A0FF.
- **Drawing**, OnFrameRender 0x005EBD20, after the frame's own regions of the layer: ARTWORK: the sweep (a fan of up
  to 10 points from the centre, built per octant by 0x005EB130/3A0/670/9A0, textured with star4.blp whose alpha is 1
  everywhere, blend 2 BLEND), then the star (4 corners, blend 3 ADD); OVERLAY: the edge, only with SetDrawEdge
  (blend 0 DISABLE; ours draws DISABLE blended, like every texture).
- **The star** (0x005EC1E0's phase-1 branch): six steps of 1000/6 ms (0x00A1D1F8, its inverse 0x00A1D1FC); in each,
  lerp between neighbours of three 7-entry tables: alpha 0x00AD1434 (0, .5, 1, .75, .5, .25, 0) times the frame's,
  truncated to a byte; turn in radians 0, then 0x00A1D214 down to 0x00A1D200 copied once into 0x00C24258 (−0.130 …
  −π/4); texture coordinate scale 0x00AD1418 (1, .699, .541, .629, .752, .625, .870). The texture coordinates are the
  corners (±0.5) turned and scaled about 0.5, so the star turns clockwise on screen and grows.
- **The edge**: its texture coordinates are the corners turned by elapsed / duration × −2π (0x00A1D218) and scaled
  by the frame's +0x7C (the value GetEffectiveScale 0x0049F790 returns), so edge.blp's line (top middle, bright at
  the rim, fading to the centre) follows the sweep's boundary.

Ours: `ui::stepCooldown` (FrameScript::update steps the shown Cooldown frames after every frame's OnUpdate, not per
frame), `ui::cooldownSweep`/`sweepFan`, `ui::cooldownStar`, `ui::cooldownEdge`; DrawList adds the sweep, star and
edge after the frame's regions, on the screen through the frame's effective scale as its regions are (T-0427).
Compared with the original (T-0432, 1920x1200, UI scale 0.9): two 200x200 Cooldowns over a grey backing, one a
quarter through, one half through with SetDrawEdge, match in place, size, shading and the edge (the original draws
edge.blp blended despite its blend mode 0, as ours does); the star looped in both (re-armed from an OnUpdate) shows
the same tint, turn and growth.
