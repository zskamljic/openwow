# Packet capture format (`.owpk`)

Written by the hook's packet logger (`hook/dll/hooks/packets.cpp`) and read by `ow::net::readCapture`
(`src/net/src/capture.cpp`) and `owtool pkt dump`. All integers are little-endian.

## File header (16 bytes)

| Offset | Type | Field |
|---|---|---|
| 0 | `u32` | magic `0x4B50574F` (`"OWPK"`) |
| 4 | `u16` | version = 1 |
| 6 | `u16` | reserved (0) |
| 8 | `u32` | client build (12340) |
| 12 | `u32` | capture start, Unix time (seconds) |

## Records (repeated until end of file)

| Offset | Type | Field |
|---|---|---|
| 0 | `u8` | direction: 0 = client→server, 1 = server→client |
| 1 | `u8[3]` | reserved (0) |
| 4 | `u32` | milliseconds since capture start |
| 8 | `u32` | opcode |
| 12 | `u32` | payload size `n` |
| 16 | `u8[n]` | payload: packet body **without** the size and opcode header, unencrypted |

Readers stop at the first incomplete record. A capture cut off by a crash keeps every complete record.

## Usage

```sh
owtool pkt dump captures/2026-10-10-101500.owpk            # one line per packet
owtool pkt dump <file> --hex                               # plus a hex dump of each payload
owtool pkt dump <file> --opcodes path/to/Opcodes.h         # names (default: AzerothCore's Opcodes.h)
```
