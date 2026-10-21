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

## Using an item (not done yet, T-0194)

An item slot (action type 0x80) uses the item through `Spell_C_SendCastSpell` 0x0080AC90's item branch:
`CMSG_USE_ITEM` (0xAB) = u8 bag (0x006D29F0 of the item's container guid; 0xFF = the backpack), u8 slot in it
(0x00589C00), u8 cast count, u32 spell id, u64 item guid, u32 glyph index, u8 cast flags, then the cast targets as
CMSG_CAST_SPELL writes them. AzerothCore reads the same. The spell id is the item's on-use spell, which only the
item query gives (SMSG_ITEM_QUERY_SINGLE_RESPONSE, T-0189).
