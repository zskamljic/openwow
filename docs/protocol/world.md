# World protocol (3.3.5a / 12340): connection layer

Implementation: `src/net/src/world_session.cpp`, `src/net/src/char_enum.cpp`. Try it with `owbot`
(`owbot --user openwow --pass openwow --enter Owbot --seconds 10 --capture x.owpk`).
References: the original client's own traffic (hook captures), AzerothCore `WorldSocket.cpp` / `AuthCrypt.cpp`
(read, not copied), and the RC4 key seeds found in Wow.exe.

## Framing

| Direction | Header | Notes |
|---|---|---|
| client → server | `u16 size (big-endian)`, `u32 opcode (LE)` | `size` = 4 + payload length |
| server → client | `u16 size (BE)`, `u16 opcode (LE)` | `size` = 2 + payload length |
| server → client, large | `u8 0x80 \| size>>16`, `u16 size (BE)`, `u16 opcode` | used when size > 0x7FFF |

From `CMSG_AUTH_SESSION` onwards (the first encrypted packet is the server's reply to it), **only the
headers are encrypted**: the 6-byte client header and the 4/5-byte server header. To read a server header,
decrypt the first byte, check the `0x80` flag, then read and decrypt the remaining 3 or 4 bytes.

## Header encryption

RC4 with the first 1024 keystream bytes dropped, one stream per direction:

```
clientToServerKey = HMAC-SHA1(C2 B3 72 3C C6 AE D9 B5 34 3C 53 EE 2F 43 67 CE, K)   // Wow.exe 0x009E8AAC
serverToClientKey = HMAC-SHA1(CC 98 AE 04 E8 97 EA CA 12 DD C0 93 42 91 53 57, K)   // Wow.exe 0x009E8A9C
```

`K` is the 40-byte SRP6 session key from the logon server (docs/protocol/auth.md).

## Handshake

1. `SMSG_AUTH_CHALLENGE` (unencrypted): `u32 1, u8 serverSeed[4], u8 seeds[32]`.
2. `CMSG_AUTH_SESSION` (unencrypted), 279 bytes from the original client with no user addons:

| Type | Field | Original client |
|---|---|---|
| u32 | build | 12340 |
| u32 | login server id | 0 |
| cstring | account | upper-case |
| u32 | login server type | 0 |
| u8[4] | client seed | random |
| u32 | region id | 0 |
| u32 | battlegroup id | 0 |
| u32 | realm id | from the realm list |
| u64 | DoS response | 0 |
| u8[20] | digest | `SHA1(account \| u32 0 \| clientSeed \| serverSeed \| K)` |
| u32 + zlib | addon info | decompressed size, then zlib data (below) |

   Addon info (decompressed): `u32 count`, per addon `cstring name, u8 enabled, u32 keyCrc (0x4C1C776D for
   Blizzard-signed), u32 urlCrc (0)`, then a trailing `u32 0x4B44953B` (a timestamp, 2010-01-06). The original
   client lists the 23 `Blizzard_*` load-on-demand addons.
3. The server may send `SMSG_WARDEN_DATA` before `SMSG_AUTH_RESPONSE` (the original client answers it;
   `owbot` ignores it).
4. `SMSG_AUTH_RESPONSE`: `u8 code` (`0x0C` = OK; `0x1B` = queued, followed by `u32 position`), then billing info and expansion.

## Character list

`CMSG_CHAR_ENUM` (empty) → `SMSG_CHAR_ENUM`: `u8 count`, per character:
`u64 guid, cstring name, u8 race, class, gender, skin, face, hairStyle, hairColor, facialHair, level,
u32 zone, u32 map, f32 x, y, z, u32 guildId, u32 flags, u32 customizeFlags, u8 firstLogin,
u32 petDisplayId, u32 petLevel, u32 petFamily`, then 23 × `{u32 displayId, u8 inventoryType, u32 enchantAura}`.

## Entering the world

`CMSG_PLAYER_LOGIN { u64 guid }`. Observed reply sequence: `SMSG_SET_PROFICIENCY`…, `MSG_SET_DUNGEON_DIFFICULTY`,
`SMSG_LOGIN_VERIFY_WORLD`, `SMSG_ACCOUNT_DATA_TIMES`, `SMSG_FEATURE_SYSTEM_STATUS`, `SMSG_MOTD`, …,
`SMSG_UPDATE_OBJECT` / `SMSG_COMPRESSED_UPDATE_OBJECT`, `SMSG_TIME_SYNC_REQ`. Answer `SMSG_TIME_SYNC_REQ { u32 counter }` with
`CMSG_TIME_SYNC_RESP { u32 counter, u32 clientTicksMs }`.

**Where the player's position comes from.** `SMSG_LOGIN_VERIFY_WORLD { u32 map, float x, y, z, orientation }`
(handler `0x00403DE0`) is acted on only when `map` differs from the object manager's current map
(`ClntObjMgr_GetMapId` `0x004D37E0`); then the client stores map and position as the pending world
(`0x00B2F048`, `0x00B2FA1C..24`, also written by the `SMSG_NEW_WORLD` handler `0x00403D10`) and loads it
(`0x00403B70`). Otherwise it ignores the packet: the map was already loaded at Enter World, and the player
itself is placed by its own create block in `SMSG_UPDATE_OBJECT`. openwow does the same (`ow::client::Session`
turns our create block into a placement). See the re-login quirk in docs/re/server-quirks.md.

## Names and the target

- `CMSG_NAME_QUERY {u64 guid}` → `SMSG_NAME_QUERY_RESPONSE {packedGuid, u8 status (0 = found), cstring name,
  cstring realm (empty unless cross-realm), u8 race, u8 gender, u8 class, u8 declined [+ 5 cstrings]}`
  (handler `0x006357D0`; nothing follows a non-zero status).
- `CMSG_CREATURE_QUERY {u32 entry, u64 guid}` → `SMSG_CREATURE_QUERY_RESPONSE {u32 entry (bit 31 = unknown,
  nothing follows), 4 × cstring name (only the first used), cstring subName, cstring cursorIcon, u32 typeFlags,
  u32 type, u32 family, u32 rank, u32 killCredit[2], u32 displayId[4], f32 healthMod, f32 powerMod,
  u8 racialLeader, u32 questItems[6], u32 movementId}` (handler `0x00635190` → reader `0x0098D4C0`).
  AzerothCore leaves out the six quest items (docs/re/server-quirks.md); openwow reads up to `rank`.
- `CMSG_GAMEOBJECT_QUERY {u32 entry, u64 guid}` → `SMSG_GAMEOBJECT_QUERY_RESPONSE {u32 entry (bit 31 = unknown,
  nothing follows), u32 type, u32 displayId, cstring name[4], cstring icon, cstring castBarCaption, cstring unused,
  u32 data[24], f32 size, u32 questItems[6]}` (handler `0x006351B0` → reader `GameObjectStats::Read`
  at `0x0098D750`).
- `CMSG_GUILD_QUERY {u32 guildId}` → `SMSG_GUILD_QUERY_RESPONSE {u32 guildId (bit 31 = unknown, nothing follows),
  cstring name (<= 0x60), cstring ranks[10] (<= 0x40 each), u32 emblemStyle, emblemColour, borderStyle,
  borderColour, backgroundColour, rankCount (<= 10)}` (handler `0x006359E0` → reader `0x0075B3E0`).
- `CMSG_PET_NAME_QUERY {u32 petNumber, u64 guid}` → `SMSG_PET_NAME_QUERY_RESPONSE {u32 petNumber (bit 31 = unknown,
  nothing follows), cstring name (<= 0x50), u32 nameTimestamp, u8 declined, [5 × cstring declinedName (<= 0x60)]}`
  (handler `0x006352C0`). AzerothCore's missing-pet response uses an empty name and zero timestamp instead of the
  client's high-bit marker; the parser treats that empty name as absent. The server handler reads a 12-byte query.
- `CMSG_GUILD_QUERY` and `CMSG_PET_NAME_QUERY` are each sent once per id/number; `CMSG_GAMEOBJECT_QUERY` includes
  the guid but the response cache is keyed by entry. Gameobject traffic was observed in captures; guild and pet
  query traffic was not present in the checked captures.
- `CMSG_SET_SELECTION {u64 guid}` (0x13D): our target, 0 when cleared. The server reflects it in our own
  `UNIT_FIELD_TARGET`. See docs/re/targeting.md.

## Open questions

- The exact client-side meaning of the u64 "DoS response" and of the realm/region/battlegroup ids (RE the
  client's AUTH_SESSION builder; see docs/re/network.md).
- Warden (T-0023).
- Ping (`CMSG_PING { u32 seq, u32 latency }`) cadence of the original client.
