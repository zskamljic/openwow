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

## Using an item (not done yet, T-0194)

An item slot (action type 0x80) uses the item through `Spell_C_SendCastSpell` 0x0080AC90's item branch:
`CMSG_USE_ITEM` (0xAB) = u8 bag (0x006D29F0 of the item's container guid; 0xFF = the backpack), u8 slot in it
(0x00589C00), u8 cast count, u32 spell id, u64 item guid, u32 glyph index, u8 cast flags, then the cast targets as
CMSG_CAST_SPELL writes them. AzerothCore reads the same. The spell id is the item's on-use spell, which only the
item query gives (SMSG_ITEM_QUERY_SINGLE_RESPONSE, T-0189).
