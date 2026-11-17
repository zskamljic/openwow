# Item queries (T-0189)

The client asks for an item's record with **`0x056` CMSG_ITEM_QUERY_SINGLE**: the u32 entry alone (4 bytes; the
original's captures). The answer, **`0x058` SMSG_ITEM_QUERY_SINGLE_RESPONSE** (handler `0x006354D0`), goes through
the cache reader every query response shares (`0x0067BEE0`/`0x0067CBD0`): **u32 entry first; the high bit set
(`entry | 0x80000000`) means "no such entry" and nothing follows.** Then the record, `ItemStats::Read` @ `0x0098D910`:

u32 class, u32 subclass, i32 sound override subclass, 4 x cstring name, u32 displayId, u32 quality, u32 flags,
u32 flags2, u32 buy price, u32 sell price, u32 inventory type, u32 allowable class, u32 allowable race, u32 item
level, u32 required level, u32 required skill, u32 required skill rank, u32 required spell, u32 required honor rank,
u32 required city rank, u32 required reputation faction, u32 required reputation rank, i32 max count, i32 stackable,
u32 container slots, u32 stats count, loop stats count (at most 10; the client sets the rest to -1): (u32 stat type,
i32 value), u32 scaling stat distribution, u32 scaling stat value, loop 2: (f32 damage min, f32 damage max, u32
damage school), 7 x u32 (armor, holy/fire/nature/frost/shadow/arcane resistance), u32 delay (ms), u32 ammo type, f32
ranged range modifier, loop 5: (u32 spell, u32 trigger, i32 charges, i32 cooldown, u32 category, i32 category
cooldown), u32 bonding, cstring description, u32 page text, u32 language, u32 page material, u32 start quest, u32
lock, u32 material, u32 sheath, u32 random property, u32 random suffix, u32 block, u32 item set, u32 max durability,
u32 area, u32 map, u32 bag family, u32 totem category, loop 3: (u32 socket colour, u32 socket content), u32 socket
bonus, u32 gem properties, u32 required disenchant skill, f32 armor damage modifier, u32 duration, u32 item limit
category, u32 holiday. (AzerothCore sends no BuyCount, and the client reads none.)

Two details: `material` is signed (-1 for consumables, as in Item.dbc), and the client reads as many stats as the
count says into room for ten - ours refuses a count above ten.

**Ours:** `net::ItemStats`, `net::parseItemQueryResponse`, `net::buildItemQuery`; `client::Session::itemStats(entry)`
asks once and keeps the answer, as the name caches do. Other players' visible items read their display id and inventory type from it
first, Item.dbc second, as the client does (T-0078; docs/re/character.md "Which display a player's visible item
has"). `owtool pkt items <capture>` parses every response in a
capture. **Checked:** all 535 responses in `captures/` parse, and the 334 distinct items agree with Item.dbc on
class, subclass, display id, inventory type, material and sheath (tests/item_query_test.cpp has three of them).

## Moving items (T-0332)

| opcode | dir | payload | client |
|---|---|---|---|
| `0x0AC` CMSG_OPEN_ITEM | C>S | u8 bag, u8 slot | `0x006DCD70` (Item_Use, a lootable item; the answer is the loot window's) |
| `0x10A` CMSG_AUTOEQUIP_ITEM | C>S | u8 bag, u8 slot | `0x006DFC40` (UseContainerItem, AutoEquipCursorItem; after the bind-on-equip dialog, docs/re/ui.md "Bags") |
| `0x10B` CMSG_AUTOSTORE_BAG_ITEM | C>S | u8 src bag, u8 src slot, u8 dst bag | `0x006DBAE0` (PutItemInBackpack/PutItemInBag) |
| `0x10C` CMSG_SWAP_ITEM | C>S | u8 dst bag, u8 dst slot, u8 src bag, u8 src slot | `0x006DF890` |
| `0x10D` CMSG_SWAP_INV_ITEM | C>S | u8 dst slot, u8 src slot (both the player's) | `0x006DF890` |
| `0x112` SMSG_INVENTORY_CHANGE_FAILURE | S>C | u8 error (0: nothing more), u64 item1, u64 item2, u8; then 1/0x57 u32 level, 0x51 u64 u32 u64, 0x54/0x55/0x59 u32 limit category | `0x006E2E90`: the error's game error (`0x00753BB0`, `net::inventoryErrorKey`) as a UI error |
| `0x268` CMSG_SET_AMMO | C>S | u32 item entry | `0x006DFC40` (ammunition "put on": Item.dbc class 6) |

A bag in these packets is the inventory slot of the bag item (19..22, 67..73), 255 the player's own slots.
Verified live (owtest/Owtwo): a backpack stack moved (SWAP_INV_ITEM 23 -> 26), the sword stored into the backpack
(AUTOSTORE 255/15 -> 255) and put back on (SWAP_INV_ITEM 25 -> 15).

## Equipment sets

T-0434 (docs/re/equipment-sets.md). A set's 19 item guids are the equipment slots 0..18: 0 empty, 1 ignored. Strings
are read into the client's buffers by 0x0047B480 (name 0x80, icon 0x100: a longer one leaves the reader past the end
and everything after reads as zero).

| Opcode | Dir | Layout | Client |
|---|---|---|---|
| `0x4BC` SMSG_EQUIPMENT_SET_LIST | S>C | u32 count; per set (at most 10 read): packed guid, u32 index, cstring name, cstring icon, 19 packed guids | `0x005AF490` |
| `0x137` SMSG_EQUIPMENT_SET_SAVED | S>C | u32 index, packed guid (0 drops the set) | `0x005AF6C0` |
| `0x4D6` SMSG_EQUIPMENT_SET_USE_RESULT | S>C | u8 result (0 ok, 4 the bags are full) | `0x005AF710` |
| `0x4BD` CMSG_EQUIPMENT_SET_SAVE | C>S | packed set guid (0 new), u32 index, cstring name, cstring icon, 19 packed guids | `0x005ADE50` |
| `0x13E` CMSG_DELETEEQUIPMENT_SET | C>S | packed set guid | `0x005AE260` |
| `0x4D5` CMSG_EQUIPMENT_SET_USE | C>S | 19 x (packed item guid, u8 bag, u8 slot): guid 1 leaves the slot | `0x005ADA20` |

Verified live against AzerothCore 2026-11-14 (Owcastbar): two saves answered with SAVED guids 1 and 2, the sets came
back in the next login's list, and a use was answered with result 0.
