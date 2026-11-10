# Vendors and trainers

The packets of a vendor window and a trainer (T-0336). What the client keeps and the Lua functions are in
[`docs/re/merchant.md`](../re/merchant.md). openwow: `net/merchant.hpp` (layouts), `client/src/merchant.cpp`
(the session's handlers and requests), `ui::MerchantFrame`, `ui::TrainerFrame`. Build 12340 addresses.

## Asking

The NPC chooser (`0x006DDBB0`, docs/protocol/loot.md "Interacting") asks, after gossip and quests, the flight master
(UNIT_NPC_FLAGS `0x2000`), then the vendor (`0x80`, `0x006DAF60`), then the trainer (`0x10`, `0x006D1F20`):

| Packet | Opcode | Layout | Sent by |
|---|---|---|---|
| CMSG_LIST_INVENTORY | `0x19E` | u64 vendor | `0x006DAF60`; with an item on the cursor it sells that item instead (not from openwow's right-click: the cursor is the UI's) |
| CMSG_TRAINER_LIST | `0x1B0` | u64 trainer | `0x006D1F20`, OpenTrainer (the player's own guid); first remembers the trainer (`0x00C9EAD8`) and closes the open one |

A gossip option of the vendor or trainer kind (CMSG_GOSSIP_SELECT_OPTION) makes the server answer with the same
lists for the gossip's NPC.

## The vendor (dispatcher `0x006DEFA0`; the player must exist)

| Packet | Opcode | Layout | Handler |
|---|---|---|---|
| SMSG_LIST_INVENTORY | `0x19F` | u64 vendor, u8 count; count rows of 8 x u32: slot (1-based), item, display, stock (`0xFFFFFFFF`: no limit), price, durability, buy count, extended cost; with count 0 a u8 error | `0x006D9960` |
| SMSG_BUY_ITEM | `0x1A4` | u64 vendor, u32 slot, u32 new stock, u32 count | `0x006CDD10` |
| SMSG_BUY_FAILED | `0x1A5` | u64 vendor, u32 (the client reads a slot here), u8 error | `0x006CDBA0` |
| SMSG_SELL_ITEM | `0x1A1` | u64 vendor, u64 item, u8 error (0: none) | `0x006D1540` |
| `0x4B2`, `0x4B5` | | the refund of an item bought with honor/arena points/tokens | `0x006D1650`, `0x006D9B40` - **not done** |

SMSG_LIST_INVENTORY: a count of 151 or more is a fatal error (`0x008889B0`): the list holds 150 rows. With no rows the
error byte is a console line - 0 "Vendor has no inventory" (the window still opens, empty), 1 "I don't think he likes
you very much", 2 "You are too far away", 3 "Vendor is dead", 4 "You can't shop while dead." - and the rest open
nothing. The vendor's guid is remembered (`0x00C9EA90`) for SMSG_BUY_ITEM and SMSG_BUY_FAILED, which are only taken
for it.

SMSG_BUY_FAILED's errors as game errors: 1 and 7 ERR_VENDOR_SOLD_OUT (1 also sets the stock of the rows whose
**slot** equals the packet's u32 to 0), 2 ERR_NOT_ENOUGH_MONEY, 4 ERR_VENDOR_HATES_YOU, 5 ERR_VENDOR_TOO_FAR, 6
nothing, 8 ERR_ITEM_MAX_COUNT, 11 ERR_CANT_EQUIP_RANK, 12 ERR_CANT_EQUIP_REPUTATION, the rest ERR_ITEM_NOT_FOUND.
SMSG_SELL_ITEM's, shown while the vendor exists: 1 ERR_ITEM_NOT_FOUND, 2 ERR_VENDOR_NOT_INTERESTED, 3
ERR_VENDOR_HATES_YOU, 4 ERR_NOT_OWNER, 6 ERR_DESTROY_NONEMPTY_BAG, 7 ERR_VENDOR_DOESNT_BUY, 8 ERR_MUST_REPAIR_DURABILITY,
9 ERR_INTERNAL_BAG_ERROR (keys from the error table `0x00AC8AF0`, all UI_ERROR_MESSAGE); then the item's lock is lifted.

| Request | Opcode | Layout | Sent by |
|---|---|---|---|
| CMSG_BUY_ITEM | `0x1A2` | u64 vendor, u32 item, u32 slot, u32 count (purchases, 1..255), u8 1 | BuyMerchantItem, `0x006D2DE0` |
| CMSG_SELL_ITEM | `0x1A0` | u64 vendor, u64 item, u32 count (0: the stack) | UseContainerItem, PickupMerchantItem, `0x006D2D40` |
| CMSG_BUYBACK_ITEM | `0x290` | u64 vendor, u32 inventory slot 74..85 | BuybackItem `0x005855C0` |
| CMSG_REPAIR_ITEM | `0x2A8` | u64 vendor, u64 item (0: all), u8 from the guild bank | the repair cursor's click, RepairAllItems `0x00585C90` |

CMSG_BUY_ITEM_IN_SLOT (`0x1A3`, a vendor's item put down in a bag slot) is not sent yet.

## The trainer (dispatcher `0x006D8410`; the player must exist)

| Packet | Opcode | Layout | Handler |
|---|---|---|---|
| SMSG_TRAINER_LIST | `0x1B1` | u64 trainer, u32 type (2: a profession trainer), u32 count; count services: u32 spell, u8 state (0 available, 1 unavailable, 2 used), u32 cost, u32, u32 (GetTrainerServiceCost's second and third values), u8 level, u32 skill, u32 skill value, 3 x u32 spells needed; then the greeting (0x800) | `0x006D12C0` |
| SMSG_TRAINER_BUY_FAILED | `0x1B4` | u64 trainer, u32 spell, u32 reason | console lines only: 0 "Trainer service %d unavailable", 1 "Not enough money for trainer service %d", 2 "Not enough skill points for trainer service %d" |
| SMSG_TRAINER_BUY_SUCCEEDED | `0x1B3` | | **the client registers no handler**: the learned spell (SMSG_LEARNED_SPELL) refreshes the list |
| CMSG_TRAINER_BUY_SPELL | `0x1B2` | u64 trainer, u32 spell | BuyTrainerService, `0x00594DA0`, only for an available service |

SMSG_TRAINER_LIST is taken only from the trainer asked for or the gossip's NPC. The client reads the services into
arrays on its stack sized by the count (no bound); openwow reads no more than the payload can hold. A row's sixth
array (the "step" a service follows, GetTrainerServiceStepReq) is zeroed, not read.

## What a trainer teaches

| Packet | Opcode | Layout | Handler |
|---|---|---|---|
| SMSG_LEARNED_SPELL | `0x12B` | u32 spell, u16 | `0x006E7D60` -> `0x006E7B00` (known, spellbook with LEARNED_SPELL_IN_TAB, the trainer refresh) |
| SMSG_SUPERCEDED_SPELL | `0x12C` | u32 old rank, u32 new | `0x006E7E00`: the old one removed (`0x006E71D0`), the new added without announcing |
| SMSG_REMOVED_SPELL | `0x203` | u32 spell | `0x006E7840` -> `0x006E71D0` |

openwow keeps the known spells (client::SpellState), which the spellbook is built from; the rest of those functions
(the "unlearned" game error 0x160, companions and mounts, the talent and glyph lists) is not done yet.
