# Gossip and NPC text

What an NPC says when we talk to it: its menu of options and quests, and the NPC text the menu names. The
client's side of a menu (waiting for the text, picking one, the events GossipFrame sees) is in
[`docs/re/gossip.md`](../re/gossip.md). Code: `ow/net/gossip.hpp`, `client::Session` (`src/client/src/gossip.cpp`),
`ui::GossipFrame`. Build 12340 addresses.

## Packets

| Opcode | Direction | Client code | Layout |
|---|---|---|---|
| `0x17B` CMSG_GOSSIP_HELLO | C>S | `0x006D1E20` | u64 npc |
| `0x17C` CMSG_GOSSIP_SELECT_OPTION | C>S | `0x0058AF10` | u64 npc, u32 menu id, u32 option id, [cstring code: coded options only] |
| `0x17D` SMSG_GOSSIP_MESSAGE | S>C | `0x0058B1B0` | below |
| `0x17E` SMSG_GOSSIP_COMPLETE | S>C | `0x0058A840` | nothing: the gossip closes |
| `0x17F` CMSG_NPC_TEXT_QUERY | C>S | `0x00668C30` | u32 text id, u64 the guid of the first one waiting for it |
| `0x180` SMSG_NPC_TEXT_UPDATE | S>C | `0x00635210` -> `0x0067D270`, record `0x0098E2C0` | below |
| `0x186` CMSG_QUESTGIVER_QUERY_QUEST | C>S | `0x006D4C10` | u64 npc, u32 quest, u8 1 |
| `0x18A` CMSG_QUESTGIVER_COMPLETE_QUEST | C>S | `0x006D4D40` | u64 npc, u32 quest |
| `0x224` SMSG_GOSSIP_POI | S>C | `0x0058A870` | u32 flags, f32 x, f32 y, u32 icon, u32 data, cstring name (0x40 buffer) |

### SMSG_GOSSIP_MESSAGE

```
u64 npc
u32 menu id            sent back with the option chosen
u32 text id            the NPC text (npccache) shown above the options
u32 option count       clamped to 32 by the client
  per option: u32 id, u8 icon, u8 coded, u32 box money, cstring text (0x800), cstring box text (0x800)
u32 quest count        NOT bounded by the client: it writes past its 32 rows
  per quest: u32 id, u32 icon, i32 level, u32 flags, u8 repeatable, cstring title (0x200)
```

AzerothCore writes the same (`PlayerMenu::SendGossipMenu`, GossipDef.cpp). What the client tolerates, and so do we
(`net::parseGossipMessage`):

- more than 32 options: the reader stops after 32 and reads the next four bytes (the 33rd option's id) as the quest
  count;
- more than 32 quests: the client overwrites what follows its table; we keep 32;
- a string as long as its buffer leaves the client's reader past the packet (`0x0047B480`, as for the MOTD): the
  fields after it read as zero and empty, and the menu is still taken. A packet without its guid, menu and text id
  is refused.

The option icon indexes the name table `0x00ACEF20` (GetGossipOptions): 0 gossip, 1 vendor, 2 taxi, 3 trainer,
4 healer, 5 binder, 6 banker, 7 petition, 8 tabard, 9 battlemaster, 10 auctioneer, 11-13 gossip, 14-15 none,
16-20 gossip, 21 none. A quest's icon 3 or 4 makes it an active quest, any other an available one.

### SMSG_NPC_TEXT_UPDATE

```
u32 text id            high bit set: the server has no such text; nothing follows
8 x {
  f32 probability
  cstring male text    (3000)
  cstring female text  (3000)
  u32 language
  3 x { u32 delay, u32 emote }
}
```

The client's npccache (`DBCache<NPCText>`, `0x0067D0D0`) asks once per id and calls whoever waits when the answer
comes; "no such text" drops the entry and tells the waiters, so the next lookup asks again
(`Session::npcText`). AzerothCore never sends the high bit: for a missing text it sends probability 0 and
"Greetings $N" twice.

### SMSG_GOSSIP_POI

A point the client puts on the world map (`0x007F4870`). There is no world map yet: openwow logs it.

## Captured

`.re-cache/T-0334` (not committed) has the live runs: Innkeeper Farley (Goldshire) sends menu 1290 with three
options (binder, gossip, vendor) and no quests; "What can I do at an inn?" answers with a second
SMSG_GOSSIP_MESSAGE for the same NPC and no options.
