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
`0x007111A0` for game objects) checks the object's reaction to us (below 3, hostile: the status is cleared instead;
a game object reacts as its creator, else by `GAMEOBJECT_FACTION`, neutral without one: `0x0070EDD0`) and `+0x4C`,
then `0x006D5080` -> `0x006D5000` sends the guid. In the captures that is one `0x182` per giver right after the
first update in the world (13 at 664 s in `captures/2026-10-13-165914.owpk`, 8 at 326 s in
`2026-10-11-185601.owpk`). openwow: `Session::requestQuestGiverStatus`, with the app's reaction
(`Session::setUnitReactionLookup`, `Hud::reaction`).

The same function asks a flight master (`UNIT_NPC_FLAGS` `0x2000`) for its taxi node: `0x006D5130` sends
`CMSG_TAXINODE_STATUS_QUERY` (`0x1AA`, u64 guid); a unit that is no flight master has its taxi status (`+0x94`)
cleared, and a hostile one loses both. `0x006D51F0` (the walk below) sends `0x1AA` for every creature we can talk
to that is a flight master. The answer, `SMSG_TAXINODE_STATUS` (`0x1AB`, u64 guid, u8 known; `0x006D5FC0` from
`0x006E2E90`, only with our player), is kept on a unit with the flag as `+0x94 = known ? 0 : 7`; `0x00745DA0`
draws marker kind 7 when no quest status wins. openwow: `Session::taxiNodeStatus` (T-0456; the marker is not drawn,
as the quest marker is not).

`0x417` is **not** sent at world entry. Its senders are the objects' update-field callbacks, each sending once
(two fields changing in one block send two; the client merges nothing):

| callback | field (player, ours) | what it does |
|---|---|---|
| `0x006DF370` | a quest log slot's quest id (`PLAYER_QUEST_LOG_n_1`) | sends, then the quest log's work |
| `0x006D9F20` | `PLAYER_FIELD_DAILY_QUESTS_1..25` | sends, then "DAILY_QUESTS_REMAINING" (not done) |
| `0x006DA070` | `PLAYER_FIELD_COINAGE` | sends |
| `0x006DA4A0` | a skill slot's value (low short) | sends when the value with its bonus differs from the old one and the skill line's SkillLine.dbc category is 9 (secondary) or 11 (profession) |
| `0x0073F330` -> `0x0073D530` | `UNIT_FIELD_HEALTH` from <= 0 to > 0 | `0x006DC5A0` |
| `0x006E0FD0` -> `0x006DF710` | `PLAYER_FLAGS` bit `0x10` (ghost) toggling | `0x006DC5A0`, then `0x0071F8F0` on our player: two |
| `0x00707720` | an item of ours: `ITEM_FIELD_STACK_COUNT` | `0x005E1250` |

`0x006DC5A0` walks the objects with `0x006D51F0` first: a creature we cannot talk to (`CGUnit_C_CanInteractAsNpc`)
or a game object whose reaction to us is below 3 loses its status; then it sends `0x417`. `0x0071F8F0` (a unit's
reaction to us may have changed) runs `0x006DC5A0` for our player and vtable `+0x50` for any other unit; the unit
callbacks call it on `UNIT_FIELD_CHARMEDBY`/`SUMMONEDBY` (`0x00728D60`), `UNIT_FIELD_FACTIONTEMPLATE`
(`0x00723680`), `UNIT_FIELD_BYTES_2` byte 1 (`0x00724D90`), `UNIT_FIELD_FLAGS` bits `0x180` (`0x0073C330`) and
`PLAYER_DUEL_TEAM` (`0x006D1B20`); so do `SMSG_SET_FORCED_REACTIONS` (`0x005D15D0`), `SMSG_SET_FACTION_ATWAR`
(`0x005D0850`, always) and `SMSG_SET_FACTION_STANDING` (`0x005D20A0`, once a packet when an entry's rank or at-war
bit changed; docs/protocol/login-state.md), T-0457. The group packets (`SMSG_GROUP_LIST` through `0x0052D410` /
`0x0052D6E0`, `SMSG_PARTY_COMMAND_RESULT`'s leave) and `FactionToggleAtWar` (`0x005D0A10`) call it too; openwow
keeps the party table (T-0467) and the reputation frame/state (T-0466). `0x005E1250` (an item entry) sends when a quest in the log
needs the item (questcache record `+0x1C44`); besides the count it runs when an item of ours is named
(`Item_AddToNameTable` `0x0070AA40`, only once `GameUI_EnterWorld` set `0x00BD0792`) and destroyed (`0x0070AFC0`).
The quest log's failed timers send too: `0x005E5840` (`SMSG_QUESTUPDATE_FAILEDTIMER`) and `0x005E57E0` (each rebuild
while an expired timer's quest is not yet failed).

The capture `2026-10-11-185601.owpk` has every case of the deaths: 585.5 s (health 0 -> 55: one), 663.6 s (health
0 -> 27, `PLAYER_FLAGS` 0x4000 -> 0, no ghost bit: one), 797.7 s (health 0 -> 1 and the ghost bit: three, with the
`0x006DF710` tutorial flag between), 1102 s (ghost bit off: two). AzerothCore pushes an empty `0x418` by itself
right after login.

openwow: `Session::questGiverTriggers`/`runQuestGiverTriggers` (`src/client/src/quest_givers.cpp`) find the changed
fields of each block before it is applied and run the callbacks after; a field the server sends again unchanged
runs nothing (the callbacks are assumed to run on a change). The item named is taken at its create (our item cache
is not on disk, so waiting for its record would ask at login, which the original does not); the "in world" flag
is `Session::setGameUiInWorld`, set when FrameXML is made. Without FrameXML (`--interim-hud`) the reaction and
SkillLine lookups are unset: every unit counts as friendly and skills ask nothing.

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

An item push (`0x166`, docs/protocol/logs.md) also calls `0x006D7DE0(entry, count, countInInventory)` after
`GameUI_ItemPushResult`. It walks the first 25 log slots, skips failed quests and asks the questcache (callback
`0x006D7D70`) for each record. `0x006D7C30` matches `entry` against the record's six required items (+0x1C44) and
their counts (+0x1C5C); when `countInInventory - count` is below the requirement it shows game error 0x109
(`ERR_QUEST_ADD_ITEM_SII`, `%s: %d/%d`, kind 2 UI_ERROR_MESSAGE) with the item's name (a plural one from
`0x00817D10` when the count needs it, falling back to the first name), fires QUEST_WATCH_UPDATE with the 1-based
log index, and, when QuestFlags 0x10000 is set and `QuestLog_IsComplete` agrees, sends
CMSG_QUESTGIVER_COMPLETE_QUEST with the player's own guid. It stops at the first matching quest. openwow:
`ui::questItemPushUpdate` + `GameUi::fireWorldEvents`; the counts of the objective text itself still come from
`world.itemCount(entry)` in `QuestLog`, not from this packet.

## The questcache

CMSG_QUEST_QUERY (0x5C): u32 quest (the layout AzerothCore reads; the client's DBCache query was not decompiled).
SMSG_QUEST_QUERY_RESPONSE (0x5D, `0x00635230` -> record reader `0x007F70E0`): the record whose offsets
`net::QuestRecord` lists; an empty title is "no such quest" (`0x0067A660` drops it). The completed text and the four
objective texts are read without a bound into 0x800 / 0x100 buffers.
