# Login-time player state

The server sends this state as the character enters the world. Layouts below are from the build 12340 packet handlers; where available they are cross-checked against `captures/2026-10-10-123511.owpk` (the cinematic is in `captures/2026-10-10-095620.owpk`). `Session` keeps the values for later app/UI consumers. There is no login-state UI yet.

| Opcode | Handler | Payload |
|---|---|---|
| `0x127` `SMSG_SET_PROFICIENCY` | `0x006CDEB0` | u8 item class (2 weapon, 4 armour), u32 subclass bit mask |
| `0x122` `SMSG_INITIALIZE_FACTIONS` | `0x005D2E30` | u32 count (128), then count × (u8 flags, i32 standing); array index is `Faction.dbc` `reputationListID` |
| `0x2A5` `SMSG_SET_FORCED_REACTIONS` | `0x005D15D0` | u32 count, then count × (u32 `Faction.dbc` id, u32 reaction level); replaces the table |
| `0x155` `SMSG_BINDPOINTUPDATE` | `0x006E2E90` case `0x155` → `0x006CEEC0` | f32 x/y/z, u32 map, u32 area |
| `0x0FD` `SMSG_TUTORIAL_FLAGS` | `0x00530920` | 32 bytes (eight little-endian u32 masks) |
| `0x33D` `SMSG_MOTD` | `0x00551660` | u32 line count, then that many NUL-terminated lines; the client uses a 100-byte line buffer |
| `0x3C9` `SMSG_FEATURE_SYSTEM_STATUS` | `0x006E2E90` case `0x3C9` | u8 complaint-system state, u8 voice-chat state |
| `0x0FA` `SMSG_TRIGGER_CINEMATIC` | `0x006E2E90` case `0x0FA` | u32 `CinematicSequences.dbc` id |

`Session::proficiencies()` maps item class to subclass mask. `factionStandings()` is the fixed 128-entry table; flags and signed standing are kept for each reputation-list index. `forcedReactions()` retains the server's current list. `bindPoint()` is the hearthstone destination, `tutorialFlags()` contains 256 bits, `motd()` keeps the current lines, and `featureSystemStatus()` keeps the two feature states. MOTD lines are also queued as `ChatType::System` lines for the interim HUD. `takeCinematic()` returns and clears the last requested cinematic id, allowing the app to play it when that feature is available.

All eight layouts have parser tests. The packet tests use captured payload bytes as well as `core::ByteWriter` cases; Session handlers are exercised through `tests/session_fixture.hpp`. `SMSG_INITIALIZE_FACTIONS` accepts only the client's 128-entry table size. Forced-reaction and MOTD counts are bounded by the remaining payload before allocation.
