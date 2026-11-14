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
  (aura flag 0x10) aura of it is on the player. Its other branches (a companion's summoned pet, a matching MOUNTED
  aura) and the +0x9F4 override (which also zeroes the form everywhere) are not modelled.
- **Shapeshifted** (0x00721CA0) is a form byte whose SpellShapeshiftForm row lacks flag 1: the warrior stances
  (flags 0x7), Stealth (0x1) and Shadowform (0x9) are not, so `Unit_CheckSpellShapeshift` 0x0072BAC0 lets
  Attributes 0x10000 spells (the stances themselves) be cast in them.

The functions: `GetNumShapeshiftForms` 0x0053C0B0 the count; `GetShapeshiftFormInfo(i)` 0x0053DE90 icon (the
active icon while on and it has one), name, isActive, isCastable (on, or +4 and not +5), nothing past the list or
without the player; `GetShapeshiftForm([flag])` 0x0053DE10 -> 0x0053D4B0 the last entry that is on (1-based), else
count + 1 while the form byte is set, else 0; a true flag (0x00815500's reading) gives 0 without a form byte;
`CastShapeshiftForm(i)` 0x0053C0F0 `Spell_C_CastSpellById`; `GetShapeshiftFormCooldown(i)` 0x0053C180
`Spell_C_SpellCooldownLeft`'s start, duration, enable, or 0, 0, 1 past the list. `CancelShapeshiftForm` 0x0053DE60
-> 0x00726CE0 cancels the positive aura-36 aura matching the form (0x00802F80); not done (no aura cancelling yet).
Event names: the table 0x00C24EB0 filled by 0x00608880.

Ours: `ow::app::Spellbook::forms`, `spellOn` (spell_rules.hpp), `SpellBar::updateForms`, the functions in
`src/ui/src/action_api.cpp`, the events in `ActionWatch::formEvents`.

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

Verified live (2026-10-21): Owlock (warlock) summoned an imp; the server's 112-byte SMSG_PET_SPELLS parsed (react
passive, command follow; attack/follow/stay, Firebolt, three empty spell slots, the three modes), the bar drew
above ours, and pressing slot 3 sent CMSG_PET_ACTION 0x07000000 (stay).

## Using an item (T-0194)

An item slot (action type 0x80, the item's entry) goes through UseAction's body `0x005ABBC0`:
- **Which item:** Item.dbc's InventoryType 0 (not wearable) -> the first carried one (`0x00754A20` over
  `0x007546F0`'s walk: the inventory slots in order, into each bag as its slot 19..22 comes, so the bags before the
  backpack 23..38). Wearable -> the worn one is used (a trinket); one only in the bags is put on instead
  (`0x006DFEE0`, not done by us). None carried: nothing happens.
- **Which spell** (`0x00707C60`): the first of the item's five ItemStats spells whose trigger is 0 (ON_USE); with
  none, an enchantment's use spell (not done). An item without one may still open (ITEM_FLAG_HAS_LOOT 0x4,
  CMSG_OPEN_ITEM), unwrap (0x200) or be a charter (0x2000) in `0x00708C20` - not done.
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
  id; "item" and the id; or "macro" and the macro's index + 1. We return the macro's id because the UI has no macro
  list yet.
- `IsUsableAction` (0x005A7E60) reads two per-slot caches, usable 0x00C1DED8 and no-mana 0x00C1DC98, and answers
  `1, nil`, `nil, 1` (only the power is short) or `nil, nil`. `GetActionCount` reads 0x00C1E118 and gives 0 outside
  0..143. `GetActionCooldown` (0x005A91C0) and `GetSpellCooldown` (0x00540E80) return start / 1000,
  duration / 1000 and enable.
- `IsCurrentAction` (0x005AA240): the spell being cast, or the attack spell while the swing is on (player +0xA20).
  `IsAttackAction` (0x005A96D0): Effect[0] is ATTACK (78).
- `PlaceAction` (0x005AB120) swaps the cursor's action with the slot's and leaves slots 120..131 alone. A passive
  spell is refused with GameError 0xAC (ERR_PASSIVE_ABILITY, kind 2: UI_ERROR_MESSAGE). `PickupAction` (0x005ABE70) takes the slot onto an
  empty cursor.
- The item slots (T-0351). 0x005A8070 gives a slot's item entry: an item action (top nibble 8, entry & 0x7FFFFFFF)
  or a macro that resolves to an item. Item cache record offsets as these read them: +0x28 InventoryType, +0x5C
  stackable.
  - `IsStackableAction` (0x005A8470): stackable > 1.
  - `IsConsumableAction` (0x005A9360): InventoryType 24 (ammo) or 25 (thrown), or use-spell charges below 0. Failing
    those, the slot's spell (0x005A8C30: a spell action's id, an item's use spell) uses reagents (any Reagent with a
    ReagentCount above 0).
  - `IsEquippedAction` (0x005A88B0): needs the player, an Item.dbc row with InventoryType != 0 and a worn copy
    (Inventory_FindByEntry 0x81). For an item whose charges are neither 0 nor -1 it looks for a worn copy with
    charges left (0xA1) first. If none, a charged copy anywhere (0x20) makes the answer nil.
  - `GetActionText` (0x005A7D90): a macro's name (0x00566AA0 record +0x20) or an equipment set's (top nibble 2,
    0x005AE5C0 +0x114). We keep neither yet, so the answer is nil.
  - All of these push 1 (a number), not true.
- `GetCursorInfo` (0x00515200): case 3 is "spell", book index + 1, "spell"; case 8 is "macro", index + 1.
- The spellbook functions take `(index, "bookType")` (0x00540670): the index is 1-based (an FSUB of 1.0), at most
  0x400, and "pet" selects the pet's book. A name such as "Fireball(Rank 2)" is looked up instead.
  `GetSpellInfo` / `GetSpellCooldown` with one numeric argument take a spell id.
- `UnitCastingInfo` (0x00611DF0) gives the start and end in ms and the castID (the cast-count byte, CGUnit_C+0xA5C).
  isTradeSkill and notInterruptible are booleans (false, not nil); notInterruptible (0x0071AB20) is not modelled.
- `UnitChannelInfo` (0x00612090) gives the same eight values without the castID, from the unit's channel
  (CGUnit_C+0xA80 spell, +0xA84 start, +0xA88 end), and only while the clock is before the end. Its text is the
  global `CHANNELING` when the argument is the string "player" (compared without case; "target" gives the name even
  when it is the player) and the spell lacks AttributesEx 0x20000000; otherwise it is the spell's name.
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
Owcastbar's Fireball without a target fires `UI_ERROR_MESSAGE "You have no target."`). Not looked at: the entry's
fields after the kind (+8 a string pointer, +0xC a small number; a sound?).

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
edge after the frame's regions (frame_draw.cpp). Checked in our client (T-0431): the star and an edge at half way
over a grey backing; not yet compared with the original frame by frame.
