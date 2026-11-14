# Equipment sets (the equipment manager)

T-0434. The client's `EquipmentManager.cpp`: the sets the server keeps for a character, the Lua functions that
PaperDollFrame's GearManagerDialog and EquipmentManager.lua call, and the action slots of type 0x20. Ours:
`ow::net` (equipment_set.hpp: packets), `ow::client::Session` (equipment_sets.cpp: the table), `ow::ui`
(equipment_api.cpp: the Lua functions; action_api.cpp, game_api.cpp, inventory_api.cpp: slots and cursor),
`ow::app::HudWorld` (usability, EQUIPMENT_SWAP_FINISHED). Packet layouts: docs/protocol/items.md "Equipment sets".

## The table

`0x005AFBB0` registers the handlers (0x4BC, 0x137, 0x4D6) and a handle table "EQUIPMENTSET" of 0x238-byte records;
`0x005AE1B0` unregisters them and clears everything. The sets are a TSList (head `0x00ACFC04`, first `0x00ACFC08`) in
the order they were added: the list packet's order, then our saves appended.

| Offset | What |
|---|---|
| +0x00 | the handle |
| +0x08 | the set's guid (u64), 0 until the server's SMSG_EQUIPMENT_SET_SAVED |
| +0x10 | the index 0..9: what the server and an action slot (`0x20000000 \| index`) key it by |
| +0x14 | the icon, char[0x100], a name in Interface\Icons |
| +0x114 | the name, char[0x80] |
| +0x198 | 19 item guids (u64) for the equipment slots: 0 leave empty, 1 ignore, else the item |
| +0x230 | u8 "sent as new, not saved yet" |

Globals: `0x00C1E955` a list has come; `0x00C1E956` a use is pending and `0x00C1E958` its set's index;
`0x00C1E954` the last CanUse (a change runs `0x005AA470`, the 144 slots' usable refresh, ACTIONBAR_UPDATE_USABLE);
`0x00C1E908` 19 dwords, the slots a save ignores (EquipmentManager*IgnoreSlotForSave; cleared by `0x005AD700`).

Lookups: by position `0x005AE580`, by index `0x005AE5C0`, by name `0x005AE600` (SStrNCmp: case-sensitive; a null name
is none), name taken `0x005AE490`, fewer than ten `0x005AF460`, the first free index `0x005AE530` (0..9, else -1),
index kept `0x005AE4F0`.

## The packets

- **List** `0x005AF490`: u32 count. Once a list has come, a count equal to ours skips the packet (read pointer to the
  end): nothing changes. Otherwise the list is cleared and min(count, 10) sets read. No event.
- **Saved** `0x005AF6C0` -> `0x005AE760`: the set with that index takes the guid and +0x230 = 0; guid 0 drops the set.
- **Use result** `0x005AF710`: pending = 0; EQUIPMENT_SWAP_FINISHED (event 0x27F) with result == 0 and the name of
  the set with index `0x00C1E958` (nil for none; 0 when nothing was pending); result 4 also UI_ERROR_MESSAGE
  EQUIPMENT_MANAGER_BAGS_FULL; `0x005AA470`; `0x00C1E958` = 0.

## Saving, renaming, deleting

- `0x005ADE50` (the save): nothing while +0x230 is set (no packet, no event) or without the player. Copies the name
  and icon, takes the 19 guids from the equipment (ignored -> 1, empty -> 0), and when the set has a guid runs
  `0x005AAA00(index)` (ACTIONBAR_SLOT_CHANGED for each slot holding it); then CMSG_EQUIPMENT_SET_SAVE and
  EQUIPMENT_SETS_CHANGED (0x277).
- New `0x005AF7E0`: under ten, name free, a free index: a record with that index appended, `0x005ADE50`, *then*
  +0x230 = 1. Again `0x005AF8E0`: the named set through `0x005ADE50`.
- Rename `0x005AF400`: a free new name is copied in, `0x005ADE50` (so the gear is taken again), then
  EQUIPMENT_SETS_CHANGED a second time.
- Delete `0x005AE260`: `0x005AAE20(index)` clears every slot holding the set (`0x005AAA90`, only while player +0x1954
  is 0); unlinks; CMSG_DELETEEQUIPMENT_SET with the guid (0 for one never saved); EQUIPMENT_SETS_CHANGED.

## Using a set (`0x005ADA20`)

Needs the player. CanUse (`0x005AD6B0`: no use pending and the `equipmentManager` CVar on) false: the error
EQUIPMENT_MANAGER_IS_DISABLED only when the CVar is off (a pending use is refused silently). An item on the cursor
(cursor type 1, `0x00513660`): SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW. Else CMSG_EQUIPMENT_SET_USE with each slot's
(guid, bag, slot), starting at (1, 0, 0):

- in combat (UNIT_FIELD_FLAGS 0x80000) only slots 15..17 are worked out; the others stay ignored, and a set guid
  other than 1 that differs from the worn item shows EQUIPMENT_MANAGER_COMBAT_SWAP (the set's name) once;
- ignored stays (1, 0, 0); empty is (0, 0, 0);
- an item: `0x006D6820` finds it among the player's 150 slots: a buyback slot (74..85), or the bank's (39..66)
  without a banker, is not taken (slot byte 0); found: (guid, 255, slot). Not in the player's slots (0xFF): each bag
  19..22 is searched (found: (guid, bag, slot)), then with a banker the bank's bags 67..73;
- not found (no object, or none of the above): sent as ignored, with EQUIPMENT_MANAGER_MISSING_ITEM (the set's name)
  once.

Then pending = 1, `0x00C1E958` = index, EQUIPMENT_SWAP_PENDING (0x27E), `0x005AA470`.

## The Lua functions (table 0x00ACFB78)

| Function | Address | Answers |
|---|---|---|
| CanUseEquipmentSets | 0x005AD880 | 1 or 0, a number |
| GetNumEquipmentSets | 0x005AF0D0 | the count |
| GetEquipmentSetInfo(position) | 0x005AF120 | name, "Interface\Icons\" + icon, index; outside 1..10 an error |
| GetEquipmentSetInfoByName(name) | 0x005AF1D0 | the bare icon, index |
| GetEquipmentSetItemIDs(name[, t]) | 0x005AEF90 | t[1..19]: entry, 0 empty, 1 ignored, -1 no object |
| GetEquipmentSetLocations(name[, t]) | 0x005AE860 | t[1..19]: 0, 1, -1 not found, else a location (below) |
| PickupEquipmentSet(position) / ByName | 0x005AF2C0 / 0x005AF250 | the set on the cursor (`0x00520DC0`) |
| EquipmentSetContainsLockedItems(name) | 0x005AF320 | true if `0x005AD940` |
| UseEquipmentSet(name) | 0x005AF380 | true when sent, else nil |
| SaveEquipmentSet(name, iconIndex) | 0x005AF9C0 | nothing before a list has come; "Too many sets!..." past ten |
| RenameEquipmentSet(old, new) | 0x005AF910 | |
| DeleteEquipmentSet(name) | 0x005AE800 | |
| EquipmentManager{Ignore,Unignore,IsSlotIgnored}SlotForSave, ClearIgnoredSlotsForSave | 0x005AD770, 0x005AD830, 0x005AD7C0, 0x005AD820 | slot 1..19 else an error |

Locations: worn `0x100000 | slot + 1`; the backpack `0x300000 | slot + 1`; bag 1..4 `0x300000 | bag << 8 | slot + 1`;
with a banker the bank `0x400000 | inventory slot + 1` and its bags `0x600000 | n << 8 | slot + 1`. Each item found
goes to the first set slot still looking for that guid, searched worn, backpack, bags, bank, bank bags.

Names (`0x007E1830` with 0x20 characters, a 0x80 buffer, flag 1): '|'s are dropped first (`0x007E17F0`); invalid for
bad UTF-8 (`0x007E0EC0`), a line break or a backslash/pipe followed by 'n' (`0x007E1640`), or 32 characters or more:
"Invalid string for setName". The icon index: negative, the item worn in slot -index (`ItemDisplay_InventoryIcon`,
after the pending-swap copy `0x006DE330` and an item flag +0xBC 0x10000); positive, the macro icon list's
(`0x00564D70`); none: INV_Misc_QuestionMark.

## Action slots of type 0x20

`0x005A78F0` tests the top nibble; the index is `value & 0xDFFFFFFF` (`0x005A7950`). GetActionInfo: "equipmentset",
name (nothing for a set gone). GetActionText `0x005A7D90`: the name. GetActionTexture `0x005A97F0` -> `0x005AE6B0`:
"Interface\Icons\" + icon, "" for a set gone or without an icon. UseAction `0x005ABBC0` -> `0x005AE660`:
WEAR_EQUIPMENT_SET (0x276) with the name (EquipmentManager.lua then calls UseEquipmentSet). IsUsableAction
(`0x005A9E20`): CanUse, the set kept, no locked item (`0x005AD940`, `0x005AE040`), then full control.
PickupAction/PlaceAction (`0x005ABE70`, `0x005AB120`): a set still kept goes on the cursor; a set onto the slot
that holds it just clears the cursor. GetCursorInfo `0x00515200` case 0xD: "equipmentset", name.

## Ours: what is not done

- The item lock (T-0368): EquipmentSetContainsLockedItems never answers, IsUsableAction does not test it.
- Full control is assumed for a set slot's usability.
- No bank: the bank and its bags are never searched (no banker is kept).
- The macro icon list is not built, so a positive icon index is always the question mark; the icon's pending-swap
  copy and the +0xBC flag are not read.
- The taint check (Script_CheckProtected) and the cursor sound on pickup.
- `0x005AAA90`'s player +0x1954 test when a delete clears slots.

## Verified

2026-11-14 against AzerothCore and the original (Owcastbar): our client saved "OwTest" (-1: no helm, so the question
mark) and "OwTwo" (-5: the chest's icon), the server gave guids 1 and 2, and UseEquipmentSet("OwTwo") gave
EQUIPMENT_SWAP_PENDING, then EQUIPMENT_SWAP_FINISHED(true, "OwTwo"). On the next login the original and ours gave the
same GetNumEquipmentSets, GetEquipmentSetInfo, GetEquipmentSetInfoByName, GetEquipmentSetItemIDs and
GetEquipmentSetLocations for both sets, and the same answers for GetEquipmentSetInfo(11) (an error),
GetEquipmentSetInfo(3), a lower-case name, PickupEquipmentSet(2) + GetCursorInfo, IsSlotIgnoredForSave(3),
UseEquipmentSet with the CVar off (nil) and a 32-character name (an error).
