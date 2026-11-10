# Vendors and trainers (MerchantFrame.cpp, ClassTrainerFrame.cpp)

The client's vendor window and trainer state and what FrameXML's MerchantFrame and the load-on-demand
Blizzard_TrainerUI read from them (T-0336). The packets are in [`docs/protocol/merchant.md`](../protocol/merchant.md).
openwow: `ui::MerchantFrame` (`src/ui/src/merchant_frame.cpp`, with the repair cost), `ui::TrainerFrame`
(`trainer_frame.cpp`, `trainer_rules.cpp`), the Lua functions in `merchant_api.cpp` and `trainer_api.cpp`, the bag
functions' repair and sell branches in `inventory_api.cpp`. Build 12340 addresses; symbols in `re/symbols/*.tsv`.
Decompiles: `.re-cache/T-0336/*.c`.

## The vendor window

| Global | What |
|---|---|
| `0x00BFA3E8` | the vendor (0: none) |
| `0x00BF9128` | its goods: 150 rows of 0x20 (slot +0, item +4, display +8, stock +0xC, price +0x10, durability +0x14, buy count +0x18, extended cost +0x1C) |
| `0x00BFA3F0` | the row count (GetMerchantNumItems) |
| `0x00BFA3F8` | itemcache lookups still out |
| `0x00BF90F8` | the buyback slots holding an item (inventory slots 74..85), count `0x00BFA3F4` |
| `0x00C9D7D0`, `0x00C9EA90` | the last SMSG_LIST_INVENTORY's rows and vendor, as the packet gave them |

**Opening** (`0x00584500`): the item lookups out are dropped, the merchant tutorial (`0x00530840(0x13)`, not done),
the vendor becomes the "npc" unit (GameUI_SetNpcUnit `0x0051FCE0`: the old one is released first, so a gossip on it, or
this window for an earlier list, closes - GOSSIP_CLOSED / MERCHANT_CLOSED once), the rows copied, MERCHANT_SHOW (event
0x12E). **The stock** of a row (`0x005840E0`, SMSG_BUY_ITEM and a sold-out SMSG_BUY_FAILED): found by slot, then
MERCHANT_UPDATE (0x12F) for the open vendor whether or not a row had it. **Closing** (CloseMerchant `0x005846D0` ->
`0x00584600`): the unit released (GameUI_ReleaseNpcUnit `0x00518D50`, only when it is the vendor), the count cleared,
MERCHANT_CLOSED (0x130), a merchant item on the cursor dropped, the repair cursor reset. GameUI_CloseNpcWindows
(`0x00512E60`) closes it when the "npc" unit goes (per-frame reach check `0x0051FDE0`, another NPC's window).

**Item lookups** (`0x00584680`): GetMerchantItemInfo asks the itemcache for the row's item; a miss counts one more out
(with a callback `0x005844C0`), and the callback taking the count to 0 fires MERCHANT_UPDATE.

**The buyback list** (`0x00584BB0`): the buyback slots with an item and a price (PLAYER_FIELD_BUYBACK_PRICE_1 + i),
sorted by PLAYER_FIELD_BUYBACK_TIMESTAMP_1 + i, oldest first. Built when the player enters the world (`0x00585F80`) and
again on each change of the 24 price and time fields (a field callback, `0x00585F60`), which fires MERCHANT_UPDATE.

### The functions (table `0x00ACED00`)

| Function | Address | Answer |
|---|---|---|
| GetMerchantNumItems | `0x005841D0` | the count |
| GetMerchantItemInfo(i) | `0x00584E10` | name (nil until cached), `Interface\Icons\` + the row's display icon, price, buy count, stock (-1: no limit), isUsable, extendedCost; a missing row: nil, nil, 0, 1, 0, 1, nil |
| GetMerchantItemCostInfo(i) | `0x005846E0` | ItemExtendedCost's honor, arena points and how many items |
| GetMerchantItemCostItem(i, n) | `0x00584820` | the n-th cost item's icon, count, link (nil, count while not cached; nil, 0 for none) |
| GetMerchantItemLink(i) | `0x00584200` | the link, nothing without the record |
| GetMerchantItemMaxStack(i) | `0x005842D0` | the item's stack size for a row bought one at a time, else 1 |
| GetBuybackItemInfo(s) / Link(s) | `0x00585070` / `0x005852C0` | name, icon, buyback price, stack count, 0, isUsable |
| GetNumBuybackItems | `0x005843F0` | 0 without a vendor |
| BuyMerchantItem(i[, n]) | `0x005854C0` | clears the cursor, CMSG_BUY_ITEM with n (1..255) |
| BuybackItem(s) | `0x005855C0` | CMSG_BUYBACK_ITEM with the inventory slot |
| PickupMerchantItem(i) | `0x005853A0` | with an item on the cursor: sells it; else the row to the cursor (cursor type 5) - **not done** |
| CloseMerchant | `0x005846D0` | above |
| CanMerchantRepair | `0x005849F0` | the vendor's UNIT_NPC_FLAGS `0x1000` |
| GetRepairAllCost | `0x00585990` | the cost of the equipment (0..18), the backpack (23..38) and the bags' items, and whether any lost durability |
| RepairAllItems([guild]) | `0x00585C90` | paying ourselves, less money than the cost is game error 0x28; CMSG_REPAIR_ITEM with item 0 |
| ShowRepairCursor / HideRepairCursor / InRepairMode | `0x00584A60` / `0x00584390` / `0x005843B0` | cursor mode 0x11 (`0x00616260`/`0x00616270`) |
| ShowMerchantSellCursor / ShowBuybackSellCursor | `0x005856D0` / `0x00585890` | the cursor's picture only (not drawn yet) |
| CanGuildBankRepair | `0x005CC200` | the guild rank's right `0x40000` (rank table `0x00C21E60`): no guild ranks yet, nil |

isUsable: an extended cost with an arena rating needs the team's rating (`0x005A37B0`; no arena teams yet: unmet), and
the item's own rules (`0x006DC3F0`; not done, as in the quest dialog: every item is usable).

**Selling and repairing from the bags**: UseContainerItem (`0x005D8650`) with the repair cursor at a vendor that
repairs sends CMSG_REPAIR_ITEM for the item (game error 0x28 when its cost is more than our money; the ITEM_REPAIR
sound); else, with a vendor open (and no bank, trade or mail), CMSG_SELL_ITEM for the whole stack and the item locked
until SMSG_SELL_ITEM (openwow does not lock it). PickupContainerItem (`0x005D7FF0`) and PickupInventoryItem repair the
same way with the repair cursor.

### The repair cost (`0x00584B20`, `0x00708540`)

For an item that is not ITEM_FIELD_FLAGS `0x8`, has a maximum durability and lost some, of class weapon (2) or armor
(4): DurabilityCosts' row for its item level, column `+4 + 4 * subclass` (weapons, subclass 0..21) or `+0x58 + 4 *
subclass` (armor, 0..8; subclass 8 reads past the row), times DurabilityQuality's multiplier - the client takes row
`quality * 2 + 1` by index (`0x004D8580`), the row whose id is `(quality + 1) * 2` - times the durability lost, rounded
half away from zero (`0x005773B0`), at least 1. Then times `1 - discount` and rounded to nearest (FISTP): the vendor's
reaction to us (`0x007279A0`, when its faction has reputation: Faction.dbc's index >= 0) friendly 5%, honored 10%,
revered 15%, exalted 20%.

AzerothCore truncates each item's cost instead (docs/re/server-quirks.md): observed, three items worn and one in the
backpack at 32/35, 23/25, 23/25 and 27/30, GetRepairAllCost said 8 copper and the server took 5.

## Trainers

| Global | What |
|---|---|
| `0x00C0E490`, `0x00C0E498` | the trainer and its type (2: a profession trainer) |
| `0x00C0E4BC`, count `0x00C0E4A0` | the rows, 0x38 each: spell +0 (-1: a header), group key +4, cost +8, +0xC, +0x10, level +0x14, skill +0x18, skill value +0x1C, step +0x20 (never filled), three spells needed +0x24, state +0x30, visible +0x34 |
| `0x00C0E4A8` | the visible rows (GetNumTrainerServices) |
| `0x00C0E4CC`, count `0x00C0E4A4` | the groups, 0x28 each: key +0, services by state +4, shown +0x1C, collapsed +0x20, profession +0x24 |
| `0x00C0E4AC` / `0x00C0E4B0` | the skill-line filter / the expanded groups, a bit per group |
| `0x00C0E49C` | the selected spell |
| `0x00C0DC90` | the greeting (QuestTextParser, 0x800) |
| `0x00BD09E4` | the cvar serviceTypeFilter: bit 0 available, 1 unavailable, 2 used (default 3) |

**Opening** (SMSG_TRAINER_LIST `0x006D12C0` -> `0x005940E0`, `0x00596450`): a new trainer becomes the "npc" unit
(unless it is the player: OpenTrainer); the filters reset (every group shown and expanded); each service gets its
group key - a class trainer's is the skill line of what it teaches (`0x00594AE0`: the trigger spell of its first
LEARN_SPELL not aimed at the pet, else itself, through SkillLineAbility for our race and class), 0 dropping the
service; a profession trainer's is 3 for a passive (Attributes `0x40`), 1 for a skill step (effect 44), else 2 (header
names TRADESKILL_SERVICE_STEP / _LEARN / _PASSIVE). The groups count their services by state and are sorted -
profession trainers by key (`0x00593CE0`), class trainers with the groups whose every service has the profession
values last, then by SkillLine name (`0x005941B0`) - and a header row per group is appended. Then the filter and sort
(below), the greeting, TRAINER_SHOW (0x126). FrameXML's UIParent loads Blizzard_TrainerUI on it (LoadAddOn).

**Filtering and order** (`0x00594BA0`): a group is shown when a service of a state the type filter has exists and the
skill-line filter has the group; a row is visible when it is a header or its state passes, its group is shown, and
(for a service) the group is not collapsed. The rows are sorted (`0x005947D0`; profession trainers `0x005949A0`):
visible first; by group (index; profession trainers by key); the header first; then the level (class trainers), the
skill value needed, the spell's name and rank (0x0076EC80). The selection is the first visible available service,
else the second row's spell. Every filter change does this and fires TRAINER_UPDATE (0x127).

**The state refresh** (`0x00596B00`, after a spell is learned or removed, the money, the skills, the pet's spells):
for each service with its spell record - used (2) when every effect counted is known: a skill step (effect 44) by the
skill's step reaching the effect's value, a LEARN_SPELL not for the pet by its trigger spell known or a higher rank
(Player_KnowsSpell / Player_KnowsHigherRank), anything else by the service's own spell (then the loop stops); else
unavailable (1) for a skill under the value it needs, a needed spell not known, or a level over ours (a level of 1 or
0 needs nothing); else available. A spell in the server's unlearned list (SMSG_SEND_UNLEARN_SPELLS `0x41E`, kept at
`0x00BE8E94` and checked by `0x0053BE30`) counts as used - openwow does not keep that list (AzerothCore sends it
empty). The groups' counts again, every group's profession flag set, the filter, TRAINER_UPDATE. openwow runs it when
the spellbook, the money, the level or the skill fields change.

**Closing** (CloseTrainer `0x00594370` -> `0x005940E0` with 0, or `0x00512E60`): TRAINER_CLOSED (0x129), the unit
released, the counts cleared. Asking another trainer (`0x006D1F20`) closes the open one first.

### The functions (table `0x00ACF3E8`)

GetNumTrainerServices `0x00593D10`; GetTrainerServiceInfo `0x00595090` (name, rank, "header"/"available"/
"unavailable"/"used", nil for a collapsed header else 1); SelectTrainerService `0x005943A0`; GetTrainerSelectionIndex
`0x00594430`; IsTradeskillTrainer `0x00593D50`; GetTrainerGreetingText `0x00593D90`; GetTrainerServiceIcon `0x00595150`
(a profession recipe's item's icon for effects 24, 157, 59, else the spell's); GetTrainerServiceSkillLine `0x005952F0`;
GetTrainerServiceCost `0x00594480`; GetTrainerServiceLevelReq `0x00594530`; GetTrainerServiceSkillReq `0x00595470`;
GetTrainerServiceNumAbilityReq `0x005945B0`; GetTrainerServiceAbilityReq `0x005955E0` ("name (rank)", known);
GetTrainerServiceStepReq `0x005957D0` (always nil, nil); GetTrainerServiceDescription `0x005959D0`;
IsTrainerServiceSkillStep `0x00595B60`; GetTrainerServiceStepIncrease `0x00595C40` (INCREASE_POTENTIAL); BuyTrainerService
`0x00595E60` (an index under 1 buys every visible available one, `0x00594E50`); Set/GetTrainerServiceTypeFilter
`0x00595EC0` / `0x00593E10` ("all" sets 7); Set/GetTrainerSkillLineFilter `0x00596010` / `0x00593EB0`;
GetTrainerSkillLines `0x00594650`; Collapse/ExpandTrainerSkillLine `0x00596150` / `0x005961F0` (an index under 1: all);
GetTrainerServiceItemLink `0x00596290`; OpenTrainer `0x00595040`, CloseTrainer `0x00594370`.

A header row's state byte is not set by `0x00596450` (its memory may hold an earlier row's), so BuyTrainerService(0)
may send a header in the client; openwow sends only services.

## Checked

Live against AzerothCore with Owcastbar in Northshire (2026-11-09, `docs/TESTING.md` "Vendors and trainers"): Godric
Rothgar's list (8 rows), buying (35 copper off), selling it back (the buyback row at 7 copper), buying it back,
repairing one item with the repair cursor and the rest with RepairAllItems; Khelden Bremen's gossip -> trainer (one
GOSSIP_CLOSED, TRAINER_SHOW, Blizzard_TrainerUI's frame shown, Arcane / Fire / Frost groups), learning Arcane
Intellect: 9 copper off, LEARNED_SPELL_IN_TAB(2), the spellbook 11 -> 12 spells, the service "used" (hidden by the
default filter); the server's money and spells agree. Not compared with the original client yet.

## Not done yet

The original client comparison; the item refund packets (`0x4B2`, `0x4B5`); a vendor's item on the cursor and
CMSG_BUY_ITEM_IN_SLOT; the selling lock; the sell cursors' pictures; the merchant tutorial; the arena rating test and the
item's own usability rules; guild bank repairs (CanGuildBankRepair); the unlearned list (`0x41E`); the learn
announcement and the rest of `0x006E7B00` / `0x006E71D0`; the ITEM_REPAIR sound.
