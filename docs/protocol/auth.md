# Logon protocol ("grunt"), as used by 3.3.5a (12340)

Implementation: `src/net/src/auth_client.cpp`, `src/net/src/srp6.cpp`. Try it with
`owtool auth --user openwow --pass openwow`. TCP port 3724, all integers little-endian.
References consulted: AzerothCore `apps/authserver/Server/AuthSession.cpp` (read, not copied). The client side
has not been checked against Wow.exe yet (see open questions).

## Commands

| Cmd | Name |
|---|---|
| `0x00` | AUTH_LOGON_CHALLENGE |
| `0x01` | AUTH_LOGON_PROOF |
| `0x02` | AUTH_RECONNECT_CHALLENGE |
| `0x03` | AUTH_RECONNECT_PROOF |
| `0x10` | REALM_LIST |

## AUTH_LOGON_CHALLENGE (client → server)

| Type | Field | Value |
|---|---|---|
| u8 | cmd | 0x00 |
| u8 | protocol | 8 (what 3.3.5a sends; AzerothCore ignores it) |
| u16 | size | bytes after this field |
| char[4] | game | `"WoW\0"` |
| u8 ×3 | version | 3, 3, 5 |
| u16 | build | 12340 |
| char[4] | platform | reversed, zero-padded: `"68x\0"` |
| char[4] | os | `"niW\0"` (the server picks Warden modules by OS, so we claim Windows) |
| char[4] | locale | `"SUne"` |
| u32 | timezone bias | minutes |
| u32 | client IP | |
| u8 + char[n] | account name | upper-case |

Reply: `u8 cmd, u8 0, u8 result`. On success it continues with `B[32], u8 g_len(1), g[1], u8 N_len(32), N[32],
salt[32], versionChallenge[16], u8 securityFlags`. Then optional blocks: 0x01 PIN (u32 + 16 bytes),
0x02 matrix (4×u8 + u64), 0x04 token (u8). We don't support any security flags yet.

## AUTH_LOGON_PROOF (client → server)

`u8 cmd(1), A[32], M1[20], crcHash[20], u8 numberOfKeys(0), u8 securityFlags(0)`.

Reply: `u8 cmd, u8 result`. On success: `M2[20], u32 accountFlags, u32 surveyId, u16 loginFlags`.
On failure: `u16 loginFlags`.

## SRP6 (WoW variant)

Byte arrays are little-endian big numbers. `H` = SHA-1. `k = 3`, `g = 7`, N = `894B645E…9BB7` (big-endian).

```
x  = H(salt | H(UPPER(user) ":" UPPER(pass)))
A  = g^a mod N                       a: 19 random bytes
u  = H(A | B)
S  = (B - k·g^x)^(a + u·x) mod N
K  = interleave(S)                   40 bytes, see below
M1 = H((H(N) xor H(g)) | H(UPPER(user)) | salt | A | B | K)
M2 = H(A | M1 | K)                   the server proves it knows the verifier
```

`interleave(S)`: take S as 32 LE bytes and skip leading zero bytes, rounding the skip count up to an even number.
Split the rest into even- and odd-indexed bytes, SHA-1 each half, then interleave the two digests (`K[2i] = h0[i]`,
`K[2i+1] = h1[i]`). **K is the session key for the world connection.**

## REALM_LIST

Request: `u8 0x10, u32 0`. Reply: `u8 0x10, u16 size`, then `u32 0, u16 count`, and per realm:
`u8 type, u8 locked, u8 flags, cstring name, cstring "host:port", float population, u8 characters,
u8 timezone, u8 id`. If `flags & 0x04` (specify build): `u8 major, u8 minor, u8 patch, u16 build`.
The list ends with the trailer `u8 0x10, u8 0x00`.

Flags: `0x01` version mismatch, `0x02` offline, `0x04` specify build, `0x20` recommended, `0x40` new, `0x80` full.
Note: right after AzerothCore starts, the realm briefly reports flag `0x01`.

## Open questions (RE)

- `crcHash` in the proof: the real client computes `H(A | H(checksumSeed | files…))`. We send zeros.
  AzerothCore accepts that unless `StrictVersionCheck` is on. Find the client's computation in Wow.exe.
- The exact protocol byte, timezone and IP the real client sends: capture them with the hook (auth traffic
  isn't captured yet, because it doesn't go through NetClient).
- Reconnect challenge/proof (`0x02`/`0x03`) isn't implemented.
