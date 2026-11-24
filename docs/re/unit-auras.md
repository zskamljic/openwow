# Unit auras for the UI (UnitAura, UnitBuff, UnitDebuff, UNIT_AURA)

How the client lists a unit's auras for Lua (T-0345). The packets are in
[`docs/protocol/spell.md`](../protocol/spell.md) (SMSG_AURA_UPDATE). openwow: the order and the filters in
`src/app/auras.cpp` (`app::sortAuras`, `app::findAura`), the lists themselves with the unit's slots in
`client::SpellState` (`client::AuraOrder`), the answer in `app::HudWorld::aura`, the Lua functions in
`src/ui/src/unit_api.cpp`, the caster's token in `ui::unitTokenOf`. Build 12340 addresses; symbols in
`re/symbols/*.tsv`.

## The slots

`CGUnit_C+0xC50` is the array of aura slots (count at `+0xDD0`, or `+0xC54` with the array on the heap at `+0xC58`
when `+0xDD0` is -1), 0x18 bytes each, written by `AuraSlot_Read` (`0x00716510`):

| Offset | What |
|---|---|
| `+0x00` | caster guid; the unit's own when the slot's flag 8 says no caster follows |
| `+0x08` | spell id, 0 for an empty slot |
| `+0x0C` | flags: `0x01/0x02/0x04` effect 0/1/2 applied, `0x08` cast by the unit itself, `0x10` the player can cancel it, `0x20` has a duration, `0x80` harmful |
| `+0x0D` | caster level |
| `+0x0E` | stack count |
| `+0x10` | full duration, ms (0 without flag `0x20`) |
| `+0x14` | the clock (`OsGetAsyncTimeMs`) it ends at: the receipt's plus what was left; 1 if that sum is 0 |

## The Lua functions

`UnitAura` (`0x00614D40`), `UnitBuff` (`0x00614CA0`) and `UnitDebuff` (`0x00614CF0`) read their arguments with
`0x006110A0`: argument 1 a string (the unit token), argument 2 a number or a string, else the usage error
`Usage: UnitAura("unit", [index] or ["name", "rank"][, "filter"])` (with the function's own name). `0x00608390` then
fills the query: a number is the index (1 is the first), with the filter in argument 3; a string is the name, with
argument 3 the rank (none when it is not a string) and argument 4 the filter.

The filter is a byte that starts as 1. The filter text is split at spaces and `|`; each word, compared without
case:

| Word | Does |
|---|---|
| `HELPFUL` | sets bit 1, clears bit 2 |
| `HARMFUL` | sets bit 2, clears bit 1 |
| `PLAYER` | sets 4 |
| `RAID` | sets 8 |
| `CANCELABLE` | sets 0x10 |
| `NOT_CANCELABLE` | sets 0x20 |

So `"HELPFUL|HARMFUL"` is harmful only: the two replace each other and the last one wins. Unknown words are skipped.
UnitBuff then forces bit 1 (and clears 2), UnitDebuff bit 2 (and clears 1).

`CancelUnitBuff` (`0x00804220`, T-0397) reads exactly the same arguments as `UnitAura`. For the player it finds the
same aura, then turns it off through 0x00802F80 only when the spell has an aura effect and either the slot's flags
have 0x10 (`CANCELABLE`) or the filter asks for `PLAYER` (bit 4). A query for another unit only leaves a vehicle,
which is not modelled here. FrameXML's `BuffButton_OnClick` (`BuffFrame.lua:271`) calls it with the button's `unit`,
`GetID()` and `filter`, so right-clicking a buff sends CMSG_CANCEL_AURA for that spell. Ours carries the slot and
the 0x10 flag on `ui::AuraView` for this; `GameWorld::turnSpellOff` receives the caller's taint. Verified live:
`BuffButton1:Click("RightButton")` on Prayer of Fortitude (21562) sent `CMSG_CANCEL_AURA` `3a 54 00 00` and the
aura was gone in the next `UnitBuff` answer.

The answer (`0x006147C0`) for a unit that is in the world: nothing at all when the unit has an aura of type 295
and is not friendly to the player (no 3.3.5a spell has that type), else the slot `0x0072C9B0` finds, as eleven
values:

| # | Value | From |
|---|---|---|
| 1, 2 | name, rank | Spell.dbc (`+0x220`, `+0x224` of the record); the rank is `""` without one |
| 3 | icon | SpellIcon.dbc's path for SpellIconID (`+0x214`); nil without the row |
| 4 | count | the slot's stack byte |
| 5 | debuffType | SpellDispelType.dbc's row for the spell's Dispel: its internal name (record `+0x10`) when `+0x0C` (immunity possible) is set, else nil. That gives `Magic`, `Curse`, `Disease`, `Poison`, and the empty string for Enrage (9), which has the flag and no name |
| 6 | duration | the slot's duration in seconds; 0 when it is not above 0 |
| 7 | expirationTime | the slot's end clock in seconds (GetTime's clock); 0 when the duration is |
| 8 | unitCaster | the caster's token (`0x0060B420`, below) or nil |
| 9 | isStealable | 1 or nil (`0x0053D680`, below) |
| 10 | shouldConsolidate | 1 when AttributesEx7 has `0x10000000`, else nil |
| 11 | spellId | |

A unit that is not in the world (or has flag `0x10000` at `+0xBC`) is answered from the group's member stats
(`0x00513C30`, `0x00513CB0`): the 64 spell ids at the record's `+0x20` (or `+0x68` in the member-record table)
and flag bytes at `+0x120`/`+0x168`, filled by SMSG_PARTY_MEMBER_STATS mask `0x200`. The client walks them in
slot order, stops at the first zero id, and applies HELPFUL/HARMFUL (flag `0x80`), RAID (the same dispel and
raid-buff tests as a unit's), CANCELABLE/NOT_CANCELABLE (flag `0x10`) and the name/index query; it has no PLAYER
test or caster. The answer has count 1, duration 0, no caster and no dispel type; spell name, rank, icon and
consolidate still come from Spell.dbc. openwow: `app::findPartyAura`, `HudWorld::partyAura` and `unitAuraWith`'s
fallback (T-0367).

## Which auras are listed, and in what order

The unit keeps two lists of (slot, spell) pairs: `+0xDD4` for every shown aura and `+0xE58` for the `RAID` filter.
Each aura update (`0x0072F5D0`) clears flag `0x40000` of `+0xA30`; the next query sorts the lists again
(`0x0072C510`) and sets it. The sort keeps what is there, so **the order depends on the order the auras were first
seen in**:

1. From both lists, drop every entry whose slot no longer holds that spell, or holds it with no effect applied
   (flags & 7 == 0).
2. Walk the slots **from the highest down**. A slot with a spell, an applied effect, a Spell.dbc record, and that is
   shown (below) is put into the first list unless it is there already; and into the second list if it is helpful
   and `0x0053D8A0` holds, or harmful and its Dispel is one the player can dispel (`0x0053BDF0`).
3. Putting in (`0x00727C00`) is at the end, then moved up:
   - an aura that is **mine** (`0x0053BD70`) goes after the last entry that is mine;
   - one that is **ours** (`0x0053D750`) goes after the last entry that is mine or ours;
   - any other stays at the end.

So the player's own auras come first, then those of spells the player knows, then the rest, each group in the order
of arrival - and after a full update (logging in, a unit coming into view) the rest are in *descending* slot order.
Checked against the original (below).

- **Shown** (`0x0053D580`): not with Attributes `0x80` or AttributesEx `0x10000000`; a passive (Attributes `0x40`)
  only with an area-aura effect (`0x0076BED0`: Effect 27, 35, 65, 119, 128, 129 or 143); not with AttributesEx5
  `0x08000000` when the unit cast it on itself (slot flag 8), nor with `0x10000000` when another did; with
  AttributesEx6 `0x00100000` only when the caster is the player or the pet (`0x005D3390(0)`); with
  RequiredAuraVision *n* only when bit *n*-1 of PLAYER_FIELD_BYTES2's top byte is set (`0x004F72E0`).
- **Mine** (`0x0053BD70`): the caster is the player, or a unit in the world whose UNIT_FIELD_CHARM (else SUMMON)
  or UNIT_FIELD_CHARMEDBY (else CREATEDBY) is the player. This is also the `PLAYER` filter.
- **Ours** (`0x0053D750`): the spell is in the player's book (`g_knownSpells`) or the pet's (`0x00BE7D98`) and has
  an APPLY_AURA (6) or area-aura effect; or the caster is a creature (it has a creature record, `+0x964`) with an
  owner (CHARMEDBY, else CREATEDBY) whose entry is one the player's spells summon. openwow takes any non-player
  unit for "has a creature record".
- **For the raid list, helpful** (`0x0053D8A0`): the spell is in the player's or the pet's book, has no
  AttributesEx3 `0x4000`, EffectImplicitTargetA[0] is not 1 (self) and no effect is an area aura.

The player's lists these use are filled as the spellbook is built (`SpellBook_AddSpell` `0x00542030`, emptied by
`0x0053EC40`), `app::playerAuraLists`:

| Global | What |
|---|---|
| `0x00BE8E3C` (count `0x00BE8E38`) | dispel types the player can remove: EffectMiscValue of every DISPEL (38) effect whose EffectImplicitTargetA is not 6 |
| `0x00BE8E4C` (count `0x00BE8E48`) | creature entries the player's spells summon: EffectMiscValue[0] where Effect[0] is SUMMON (28) or SUMMON_PET (56) |
| `0x00BE5D68` | the steal mask: for a spell whose Effect[0] is STEAL_BENEFICIAL_BUFF (126) with target 6, SpellDispelType's mask (record `+0x08`) of EffectMiscValue[0], or `1 << type` when that is 0 |

## Finding the aura (`0x0072C9B0`)

With neither an index nor a name: none. Else walk the list (`+0xE58` with filter bit 8, else `+0xDD4`); an entry
is passed over when its slot is empty, when "helpful" (slot flag `0x80` clear) differs from filter bit 1, when the
filter has `PLAYER` and the aura is not mine, or when the slot's flag `0x10` is set and the filter has
`NOT_CANCELABLE` - or clear and it has `CANCELABLE`. Of the rest, the index counts from 0; a name must equal the
spell's name (`0x0076EA40`, which ignores case: it upper-cases each UTF-8 character, a-z at `0x0076EA09`,
Latin-1 and Cyrillic too; corrected by T-0433), and the rank too when one was given.

## isStealable (`0x0053D680`)

1 when the steal mask is not 0, the player can attack the unit, the aura is helpful and not a passive, none of
its applied effects is an area aura, AttributesEx has neither `0x04` nor `0x40`, AttributesEx4 has no `0x40`, and
the mask has bit `1 << Dispel`.

## The caster's token (`0x0060B420`)

The first of: `player`, `vehicle`, `pet`, `partyN`/`partypetN`, `raidN`/`raidpetN`, `arenaN`/`arenapetN`,
`target`, `focus`, `npc`, `mouseover`. If the guid is none of them and the unit is in the world, the same list is
tried with the unit's controller (CHARMEDBY, else CREATEDBY) and the unit it controls (CHARM, else SUMMON) - so an
aura from the player's totem answers `player`. Else nil. openwow has no vehicle, group or arena tokens yet.

## UNIT_AURA

Event `0x8E`. Every aura update for a unit (`0x0072F5D0`) ends by queueing it with `0x006143F0`, whatever the
packet changed; the queue (`0x00C25A04`, count `0x00C25A00`, entries of guid and event id) takes a (guid, event)
pair only once. `0x00614760`, called from `CGGameUI_UpdateTimers` each frame, sends the queue out in order through
`Script_SignalUnitEvent` (once per token the unit has) and empties it. So: once per unit and frame, however many
packets came. openwow: `client::SpellState::takeAuraUpdates` -> `ui::UnitEventWatch::poll`.

## GetWeaponEnchantInfo (`0x005EACA0`) (T-0362)

BuffFrame calls it every frame. Six values, three for each of two equipped items: the client passes slots `0xF`
(main hand) and `0x10` (off hand) to `CGUnit_C_GetItemForSlot` (`0x00754390`, disassembly at `+0x5EACD1` and
`+0x5EAD8F`). Without the player or the item every value is nil (checked with the hook, 2026-11-20). With a
temporary enchant (ITEM_FIELD_ENCHANTMENT slot 1's id, item fields `+0x4C`) it answers 1, the ms left (the
item's end clock `CGItem_C+0x3A8` minus now, `0x00707120`; nil when the slot's duration field `+0x50` is 0)
and the charges (`+0x54` as a short, `0x005E82C0`).

The end clock (`+0x3A4` + slot * 4) comes from SMSG_ITEM_ENCHANT_TIME_UPDATE (0x1EB, handler `0x006E6330`: u64
item, u32 slot, u32 seconds, u64 player): `0x007070E0` sets now + seconds * 1000, 0 for none; for an item not there yet
the update waits in a list (`0x006E61B0`) until it comes.

openwow: `inventory_api.cpp` `GetWeaponEnchantInfo` reads those two slots; a temporary enchant gives 1, the ms left
from `Session::enchantTimeLeft` (T-0524; nil while the duration field is 0) and the low short of ENCHANTMENT_2_3.
Checked against the original: Flametongue on Owcastbar's staff, 1795 s left in ours and 1796 s in the original.

## Checked against the original (2026-11-10)

Owcastbar (a level 2 mage, GM account) in Northshire, the same dump in both clients (`UnitAura(unit, i, filter)`
for i = 1.. with HELPFUL then HARMFUL, all eleven values; the expiration only as "above 0"). Auras put on with the
server's `.aura <spell>` (the selected unit, else oneself, is target and caster):

- On the player, `.unaura all`, then 21562, 1126, 467, 6136 one by one: Prayer of Fortitude, Mark of the Wild,
  Thorns, and the debuff Chilled (`Magic`, duration 5) - the same in both, every value, also after logging in again.
- On Deputy Willem, 21562, 168 (Frost Armor, which the mage knows), 467, 6136 one by one: **Frost Armor**, Prayer
  of Fortitude, Thorns - "ours" before the rest - with caster `target` and Frost Armor's debuffType nil. After
  logging in again (a full update): Frost Armor, **Thorns, Prayer of Fortitude** - the rest from the highest slot
  down. Both clients, both cases, the same lists.
- FrameXML's buttons in both: `TargetFrameBuff1..3` with those three icons in that order, `BuffButton1..3` with the
  player's. In openwow UNIT_AURA came for `.unaura all` and for the new aura, and the buff button
  followed (seen before the once-a-frame queue was read from the binary; the events were not counted in the
  original).
