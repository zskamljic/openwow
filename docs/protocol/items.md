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
asks once and keeps the answer, as the name caches do. `owtool pkt items <capture>` parses every response in a
capture. **Checked:** all 535 responses in `captures/` parse, and the 334 distinct items agree with Item.dbc on
class, subclass, display id, inventory type, material and sheath (tests/item_query_test.cpp has three of them).
