# World state, weather and time (3.3.5a / 12340)

The client reads these packets in `NetClient::ProcessMessage` (`0x00526530`), except for
`SMSG_LOGIN_SETTIMESPEED` (`0x007E28E0`), `SMSG_QUERY_TIME_RESPONSE` (`0x005E08A0`), and
`SMSG_PLAYED_TIME` (`0x00401390`). Their payload layouts were read from those handlers and cross-checked
against the AzerothCore packet writer where noted. The reimplementation is in
`src/net/{include/ow/net/world_state.hpp,src/world_state.cpp}` and `client::Session`.

All fields are little-endian.

| Opcode | Payload | Session state |
|---|---|---|
| `SMSG_INIT_WORLD_STATES` (`0x2C2`) | `u32 map, u32 zone, u32 area, u16 count`, then `count × (u32 stateId, u32 value)` | Replaces the world-state map. The count is bounded by the remaining payload. |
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
The pure decoder is `net::decodeGameTime`.

Parsers reject truncation and trailing bytes. `SMSG_INIT_WORLD_STATES` additionally validates the count before
reserving or iterating. `client::Session` keeps the latest values and exposes read-only accessors; object sounds
are drained as a queue.
