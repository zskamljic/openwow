# Quest givers: the "!" and "?" over NPCs

The marker over an NPC whose quests the player can take, is doing, or can hand in. The server sends
one status byte per NPC (or quest-giver game object); the client stores it on the object and the UI
decides which marker that byte means. openwow keeps the byte per NPC for now (`client::Session::questGiverStatus`), the drawing
(T-0191's later task) turns it into a marker.

## Packets

Both go to one dispatcher, `NetClient_HandleQuestGiver` @ `0x006D7F10` (build 12340), the handler the
opcode table registers for `0x183`, `0x185`, `0x188`, `0x18B`, `0x18D`, `0x18F`, `0x191`, `0x192` and
`0x418`. It first checks that the active player object exists and then branches on the opcode.

| Opcode | Handler | Layout |
|---|---|---|
| `0x183` SMSG_QUESTGIVER_STATUS | `0x006D7F10` -> `0x006D11C0` | guid npc, u8 status - 9 bytes |
| `0x418` SMSG_QUESTGIVER_STATUS_MULTIPLE | `0x006D7F10` -> `0x006D1230` | u32 count, count x (guid npc, u8 status) |
| `0x417` CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY | - | nothing |
| `0x182` CMSG_QUESTGIVER_STATUS_QUERY | - | guid npc (8 bytes) |

Both readers do the same thing per entry: `GetGuid64`, `GetUInt8`, `ObjectManager_FindByGuid`, then the
object's vtable slot `+0x4C`, "is a quest giver", before calling `0x00744400`:

- units and players (`0x007192C0`): `UNIT_NPC_FLAGS & 0x2` (read as `+0xD0` -> `+0x130`, field 0x52);
- game objects (`0x0070F7B0`): `GAMEOBJECT_BYTES_1` byte 1 (the type) `== 2`, a quest-giver object.

A guid the object manager does not have, or an object that is no quest giver, is silently dropped.
openwow: `object::isQuestGiver`, `Session::setQuestGiverStatus`.

### Who asks

The original asks per object with `0x182` as it is made: vtable slot `+0x50` (`0x00729F40` for units,
`0x007111A0` for game objects) checks our reaction to it (below 3, hostile: the status is cleared instead) and
`+0x4C`, then `0x006D5080` -> `0x006D5000` sends the guid. In the captures that is one `0x182` per giver right
after the first update in the world (13 at 664 s in `captures/2026-10-13-165914.owpk`, 8 at 326 s in
`2026-10-11-185601.owpk`). openwow sends it for every quest giver created; the hostile filter is T-0276
(AzerothCore answers a hostile giver with status 0 anyway).

`0x417` is **not** sent at world entry: its senders `0x006D50C0` and `0x006DC5A0` are reached from event paths
(585, 663, 797, 1102 s in `2026-10-11-185601.owpk`, while playing; T-0276). AzerothCore pushes an empty `0x418`
by itself right after login.

## The status byte

`0x00744400` (CGObject_C's setter, units and game objects alike) stores the byte at `+0x90` and compares
the marker "kind" of the new status with the old one (`0x00A34F5C + status * 4`); when it changes it fires the unit's vtable
`+0x54`. The table it reads has ten entries, `0x00A34F5C .. 0x00A34F80`:

| status | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|---|---|---|---|---|---|---|---|---|---|---|
| marker kind | 0 | 6 | 1 | 2 | 3 | 5 | 10 | 11 | 4 | 9 |

So the byte is not the marker: statuses 6 and 7 map to kinds 10 and 11. The server names in
AzerothCore's `QuestGiverStatus` (`src/server/game/Quests/QuestDef.h`, read for reference) are 0 none,
1 unavailable, 2 low-level available, 3 low-level reward/rep, 4 low-level available/rep, 5 incomplete,
6 reward/rep, 7 available/rep, 8 available, 9 reward2, 10 reward. **Status 10 has no entry in the
client's table** (the dword after it is a float constant), so a `10` from the server is out of the range
the client's marker lookup covers - worth checking when the markers get drawn. The bytes seen in the
captures are 0 (nothing for us), 1 (unavailable) and 8 (available).

## What the captures look like

AzerothCore answers the query with an empty list (4 zero bytes, count 0) when no quest giver is in
range, and otherwise with one `0x418`: the 13-entry, 121-byte one in
`captures/2026-10-13-165914.owpk` has three statuses of 1 and ten of 0. It also pushes `0x183` on its
own when a giver's status changes (creature 0xF130000337000325 got status 8 that way).

## To do

- The markers themselves: font string or texture over each NPC, taking the status through the table
  above (and the `"!"`/`"?"` textures in Interface).
- T-0276: the event-driven `0x417` and the hostile-giver filter of the per-object query.
- The quest dialogs (`0x185` gossip list, `0x188` details, ...) - the other opcodes on the dispatcher,
  still in `docs/protocol/pending.md`.

## The dialog

The quest-giver dispatcher `0x006D7F10` also takes the dialog's packets; their state is the client's QuestFrame.cpp
(docs/re/quests.md). Strings are read into fixed buffers (0x0047B480): titles 0x200, the greeting 0x800, other texts
3000. openwow: `net::parseQuestList` and friends, `client::Session::takeQuestGiver`.

| Opcode | Handler | Layout |
|---|---|---|
| `0x185` SMSG_QUESTGIVER_QUEST_LIST | `0x006D0240` | guid, greeting, u32 emote delay, u32 emote, **u8** count, count x (u32 id, u32 icon, i32 level, u32 flags, u8 repeatable, title) |
| `0x188` SMSG_QUESTGIVER_QUEST_DETAILS | `0x006D0460` | guid, guid informer, u32 quest, title, details, objectives, u8 activate accept, u32 flags, u32 suggested players, u8 (sent back with the accept), u32 n + n x (item, count, display), u32 n + rows, i32 money, u32 xp, u32 honor, f32, u32 spell, i32 spell cast, u32 title, u32 talents, u32 arena, u32 reputation mask, 5 factions, 5 values, 5 overrides, u32 n + n x (emote, delay) |
| `0x18B` SMSG_QUESTGIVER_REQUEST_ITEMS | `0x006D08F0` | guid, u32 quest, title, text, u32 emote delay, u32 emote, u32 close on cancel, u32 flags, u32 suggested, i32 money, u32 n + n x (item, count, display), 4 x u32 (all non-zero: completable) |
| `0x18D` SMSG_QUESTGIVER_OFFER_REWARD | `0x006D0AB0` | guid, u32 quest, title, text, u8 enable next, u32 flags, u32 suggested, u32 n + n x (**delay, emote**), choices, rewards, i32 money, u32 xp, u32 honor, f32, **u32 unused**, then spell .. overrides as in the details |
| `0x18F` SMSG_QUESTGIVER_QUEST_INVALID | `0x006CD7C0` | u32 reason -> game error |
| `0x191` SMSG_QUESTGIVER_QUEST_COMPLETE | `0x006D1110` | u32 quest, u32 xp, u32 money, u32 honor, u32 talents, u32 arena |
| `0x192` SMSG_QUESTGIVER_QUEST_FAILED | `0x006CDA70` | u32 quest, u32 reason |
| `0x195` SMSG_QUESTLOG_FULL | `0x006D7F10` | nothing: game error 0xA6 |
| `0x189` CMSG_QUESTGIVER_ACCEPT_QUEST | `0x006D4CA0` | guid, u32 quest, u32 the details' byte |
| `0x18C` CMSG_QUESTGIVER_REQUEST_REWARD | `0x006D4DD0` | guid, u32 quest |
| `0x18E` CMSG_QUESTGIVER_CHOOSE_REWARD | `0x006D4E60` | guid, u32 quest, u32 choice |
| `0x194` CMSG_QUESTLOG_REMOVE_QUEST | `0x006D4F80` | u8 log slot |

**Leniency.** The counts are not bounded by the client: the list's 32 rows, the details' and offer's six choices
and four rewards (stack arrays), REQUEST_ITEMS' six items are all overrun by larger counts. openwow reads every
counted row (so the rest of the packet lines up as in the client) and keeps the ones the client has room for. The
emote count takes count x 8 bytes off the client's stack; openwow reads no more than the payload holds.

## Progress

`0x006D8030` handles SMSG_QUESTUPDATE_FAILED (0x196), _FAILEDTIMER (0x197), _COMPLETE (0x198), _ADD_KILL (0x199:
u32 quest, i32 entry (negative: a game object), u32 count, u32 needed, guid) and _ADD_PVP_KILL (0x46F: u32 quest, u32
count). They only show messages and fire QUEST_WATCH_UPDATE; the counts themselves come with the player's
PLAYER_QUEST_LOG fields (AzerothCore sends them in the next update). openwow: `net::parseQuestUpdate`,
`client::Session::takeQuestUpdates`.

## The questcache

CMSG_QUEST_QUERY (0x5C): u32 quest (the layout AzerothCore reads; the client's DBCache query was not decompiled).
SMSG_QUEST_QUERY_RESPONSE (0x5D, `0x00635230` -> record reader `0x007F70E0`): the record whose offsets
`net::QuestRecord` lists; an empty title is "no such quest" (`0x0067A660` drops it). The completed text and the four
objective texts are read without a bound into 0x800 / 0x100 buffers.
