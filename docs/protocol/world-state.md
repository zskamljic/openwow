# World state, weather and time (3.3.5a / 12340)

The client reads these packets in `NetClient::ProcessMessage` (`0x00526530`), except for
`SMSG_LOGIN_SETTIMESPEED` (`0x007E28E0`), `SMSG_QUERY_TIME_RESPONSE` (`0x005E08A0`), and
`SMSG_PLAYED_TIME` (`0x00401390`). Their payload layouts were read from those handlers and cross-checked
against the AzerothCore packet writer where noted. The reimplementation is in
`src/net/{include/ow/net/world_state.hpp,src/world_state.cpp}` and `client::Session`.

All fields are little-endian.

| Opcode | Payload | Session state |
|---|---|---|
| `SMSG_INIT_WORLD_STATES` (`0x2C2`) | `u32 map, u32 zone, u32 area, u16 count`, then `count × (u32 stateId, u32 value)` | Replaces the world-state map and keeps the map/zone/area ids (`init`). The count is bounded by the remaining payload. |
| `SMSG_UPDATE_WORLD_STATE` (`0x2C3`) | `u32 stateId, u32 value` | Inserts or replaces one entry. |
| `SMSG_WORLD_STATE_UI_TIMER_UPDATE` (`0x4F7`) | `u32 serverTime` (Unix seconds) | `worldStateUiTimerTime()`. The original asks with an empty `CMSG_WORLD_STATE_UI_TIMER_UPDATE`. |
| `SMSG_WEATHER` (`0x2F4`) | `u32 state, f32 intensity, u8 abrupt` | `weather()`. |
| `SMSG_LOGIN_SETTIMESPEED` (`0x042`) | `u32 packedDate, f32 speed, u32 holidayOffset` | `gameTime()`. The speed is minutes per real second (normally `0.01666667`). |
| `SMSG_QUERY_TIME_RESPONSE` (`0x1CF`) | `u32 serverTime, u32 secondsUntilDailyReset` | `queryTimeResponse()`. |
| `SMSG_PLAYED_TIME` (`0x1CD`) | `u32 totalSeconds, u32 levelSeconds, u8 showInChat` | `playedTime()`. |
| `SMSG_INSTANCE_DIFFICULTY` (`0x33B`) | `u32 difficulty, u32 dynamic` | `instanceDifficulty()`. |
| `MSG_SET_DUNGEON_DIFFICULTY` (`0x329`) | `u32 difficulty, u32 unknown, u32 inGroup` | `dungeonDifficulty()`. |
| `SMSG_SET_PHASE_SHIFT` (`0x47C`) | `u32 phaseMask` | `phaseMask()`. |
| `SMSG_PLAY_OBJECT_SOUND` (`0x278`) | `u32 soundEntriesId, u64 sourceGuid` | Sound only (a unit through `0x007469C0`, other objects at their position); logged until there is audio (T-0301). |

The packed date uses minute bits 0–5, hour 6–10, weekday 11–13, day 14–19, month 20–23, and year 24–28.
The decoder returns calendar values: month and day are one-based, weekday is 0 for Sunday, and year is
2000 plus the encoded five-bit offset. This matches AzerothCore's `ByteBuffer::AppendPackedTime` writer in
`src/server/shared/Packets/ByteBuffer.cpp` (month is `tm_mon`; day is `tm_mday - 1`; year is `tm_year - 100`).
The pure decoder is `net::decodeGameTime`. The clock globals `DAT_00D37F98`/`DAT_00D37F9C` are that packet's
minute and hour; `GetGameTime` (`0x00608230`) pushes them in hour, minute order. The client advances the packed date
by the packet's speed (0.01666667 minutes per real second from the server, i.e. a 1:1 clock) from the moment the
packet arrives (`net::advanceGameTime`, orig `FUN_0076d900` @ 0x0076d900).

`zone` and `area` are AreaTable.dbc ids: the original's `FUN_0078F020` (`0x0078f020`) resolves the area under
the player (from terrain, or a WMOAreaTable row indoors) and passes its name and its parent zone's name to
`FUN_005204C0`, which fills the globals `0x00BD0788/84/80/7C` the four zone Lua getters read. The packet's ids
are what we have before the first sample; from then on (T-0542) `SoundFeed::update` returns the same tenth-frame
area it uses for zone sounds (`CGWorldFrame_TickAreaSounds @ 0x006D7BB0`), and `HudWorld::zoneTexts` passes that
id to `ui::resolveZoneTexts`: the area's own name is sub/minimap, its parent's name is zone/real. Area 9
"Northshire Valley" under zone 12 "Elwynn Forest" is the login example; walking into area 87 "Goldshire" changes
the sub/minimap text without another packet. Indoors, the WMO group under the player (`WmoRenderer::zoneKey`,
the same link `indoorMinimap` uses) selects a WMOAreaTable row by nameSet and **MOGP group id** (not the group's
slot: `FUN_0077FA00 @ 0x0077FA00` asks `0x007AEA80` for the id at link `+0x50`); the row's own name overrides the
sub/minimap text and its AreaTable id names the zone (Gnomeregan's Train Depot: nameSet 0, group id 1078,
"Train Depot", zone "Gnomeregan"). The client's archives have no WMO.dbc, so the row's third key (the root WMO
id) is unavailable; a row with the matching AreaTable id wins the rare ties.

T-0558 compared both clients at the same place. A native client teleported the GM character with
`.go xyz -4938 669 272 0`, where its `-v` log settles at `player at (-4938.0, 669.0, 249.4)`; after a graceful
logout a fresh hooked original logged into the saved position and its captured create block reports
`0x0000000000000437 create player at (-4938.0, 669.0, 249.4)`. The two clients' Lua zone getters agree exactly:

| Client | zone | real | sub | minimap |
|---|---|---|---|---|
| hooked original (`OWRES DEPOT_ORIG`) | `Gnomeregan` | `Gnomeregan` | `Train Depot` | `Train Depot` |
| native (`session: we send Say`) | `Gnomeregan` | `Gnomeregan` | `Train Depot` | `Train Depot` |

The sessions were strictly sequential: two clients on the same account would log each other out. The WMO group
still supplies the Train Depot names; the terrain under it is area 1 ("Dun Morogh"), which is why the terrain
check below is about the area id, not the displayed text.

The last unverified link in T-0542 — that the runtime chunk `+0xB0` and the parsed MCNK `+0x34` name the same
area id — was checked live at those coordinates. `Terrain_AreaAt` (`0x007A0490`) uses
`C = 0x009E2ACC = 17066.666`, `k = 0x00A3FD70 = 0.03` (16 cells per 533.333-yard tile), and the `0.5` rounding
bias at `0x00ADFD74`: `u1 = ROUND(-(y-C)*k-0.5)`, `u2 = ROUND(-(x-C)*k-0.5)`, tile
`((u2>>4)&0x3F)*64 + ((u1>>4)&0x3F)`, cell `(u2&15)*16 + (u1&15)`. For `(-4938,669)` this gives `u1=491`,
`u2=660`, tile 41/30 (slot 2654 at `0x00CE7248`) and cell 75. `OWPEEK` followed the live grid at `0x00CE48D0`:
tile `0x15D06118` (flags `+0x70 = 0`), cell pointer `tile+0xBC+75*4 = 0x15D06300 -> 0x0DBBB8E8`, and
`cell+0xB0 = 0x0DBBB998 -> 1`. `World\Maps\Azeroth\Azeroth_30_41.adt` MCIN[75] (MCNK indexX=11, indexY=4)
has area id `+0x34 = 1`. The runtime and parsed fields agree.

Parsers reject truncation and trailing bytes. `SMSG_INIT_WORLD_STATES` additionally validates the count before
reserving or iterating. `client::Session` keeps the latest values and exposes read-only accessors; object sounds
are drained as a queue.
