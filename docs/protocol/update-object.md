# SMSG_UPDATE_OBJECT (3.3.5a / 12340)

Implementation: `src/net/src/update_object.cpp` (parser) and `src/object/src/object_manager.cpp` (state).
Check a capture with `owtool pkt updates <file.owpk>`. Every update packet in the original client's capture and
in a 60 s owbot session parses with zero leftover bytes. References: AzerothCore `Object::BuildMovementUpdate`,
`Unit::BuildMovementPacket`, `MoveSpline PacketBuilder::WriteCreate` (read, not copied). Field layout: from
Wow.exe itself (docs/protocol/update-fields.md).

`SMSG_COMPRESSED_UPDATE_OBJECT` (0x1F6) = `u32 inflatedSize` + zlib stream of an `SMSG_UPDATE_OBJECT` (0x0A9) payload.

## Payload

`u32 blockCount`, then blocks. Each block starts with `u8 updateType`:

| Type | Name | Contents |
|---|---|---|
| 0 | VALUES | `packedGuid, values` |
| 1 | MOVEMENT | `packedGuid, movement` |
| 2 | CREATE_OBJECT | `packedGuid, u8 objectTypeId, movement, values` |
| 3 | CREATE_OBJECT2 | same as 2 (used for objects newly spawned/created, as opposed to coming into range) |
| 4 | OUT_OF_RANGE_OBJECTS | `u32 count, packedGuid[count]` |
| 5 | NEAR_OBJECTS | `u32 count, packedGuid[count]` |

Object type ids: 0 object, 1 item, 2 container, 3 unit, 4 player, 5 gameobject, 6 dynamicobject, 7 corpse.

**Packed GUID:** a `u8 mask`, then one byte for every set bit, from the low byte to the high byte.

**Values:** `u8 maskBlocks`, `u32 mask[maskBlocks]`, then one `u32` for every set mask bit, in increasing field index.
For GUID fields, the low word comes first.

## Movement block

`u16 updateFlags`, then:

| Flag | Value | Data |
|---|---|---|
| LIVING | `0x0020` | MovementInfo (below), 9 × `f32` speeds (walk, run, runBack, swim, swimBack, flight, flightBack, turn rate, pitch rate), and the spline (below) if `movementFlags & 0x08000000` |
| else POSITION | `0x0100` | `packedGuid transport, f32 x, y, z, f32 tx, ty, tz (transport offset or the position again), f32 o, f32 corpseO` |
| else STATIONARY_POSITION | `0x0040` | `f32 x, y, z, o` |
| UNKNOWN | `0x0008` | `u32` |
| LOWGUID | `0x0010` | `u32` |
| HAS_TARGET | `0x0004` | `packedGuid` |
| TRANSPORT | `0x0002` | `u32 pathProgress` |
| VEHICLE | `0x0080` | `u32 vehicleId, f32 facing` |
| ROTATION | `0x0200` | `u64 packed rotation` (below) |

`SELF` (`0x0001`) marks the active player.

**MovementInfo:** `u32 flags, u16 flags2, u32 time, f32 x, y, z, o`;
if `flags & 0x200` (on transport): `packedGuid, f32 x, y, z, o, u32 time, u8 seat`, plus `u32 time2` if `flags2 & 0x400`;
if `flags & (0x200000 swimming | 0x2000000 flying)` or `flags2 & 0x20`: `f32 pitch`;
`u32 fallTime`; if `flags & 0x1000` (falling): `f32 zSpeed, sin, cos, xySpeed`;
if `flags & 0x4000000`: `f32 splineElevation`.

**Spline:** `u32 splineFlags`; then `f32 angle` if `0x20000`, else `u64 targetGuid` if `0x10000`, else
`f32 x, y, z` if `0x8000`; then `u32 timePassed, u32 duration, u32 id, f32 durationMod, f32 durationModNext,
f32 verticalAccel, u32 effectStartTime, u32 count, count × (f32 x, y, z), u8 mode, f32 x, y, z (final destination)`.

## Confirmed against the client's own reader

T-0025 traced the client's update-object path in Wow.exe (12340) and confirmed the MovementInfo
layout above against the code that reads it. These are the client functions, now in the symbol DB:

| function | role |
|---|---|
| `NetClient_HandleUpdateObject` @ `0x004D73A0` | the `0x0A9` handler |
| `NetClient_HandleCompressedUpdateObject` @ `0x004D74D0` | the `0x1F6` handler |
| `ClntObjMgr_ReadUpdateBlocks` @ `0x004D7050` | reads `u32 blockCount`, then switches on `u8 updateType` |
| `ClntObjMgr_ReadValueBlocks` @ `0x004D7100` | per-object-type dispatch on the packed-GUID high byte |
| `CDataStore_ReadPackedGuid` @ `0x0076DC20` | the packed-GUID reader used everywhere below |
| `ClntObjMgr_ReadMovementInfoBlock` @ `0x004F5050` | reads a MOVEMENT block's MovementInfo |
| `ClntObjMgr_ReadMovementInfo` @ `0x004F4CA0` | **the MovementInfo reader - the one that confirms the order** |
| `ClntObjMgr_ReadSpline` @ `0x004F4A50` | the spline, when `movementFlags & 0x08000000` |

`ClntObjMgr_ReadUpdateBlocks` @ `0x004D7050` switches on the block type and, for an unrecognised
one, raises `Unknown client update packet type (%d)!` - so the six block types above are exactly
the ones the client knows.

### MovementInfo, from `ClntObjMgr_ReadMovementInfo`

```c
u32  flags  = read_u32();
u16  flags2 = read_u16();
memset(info, 0, 0x14);

size_t off = 0;
if (flags & 0x00000200) {            /* on transport */
    read_packed_guid_and_position(); /* FUN_0076DC20 */
    off = 0x15;                      /* 21 bytes */
    if (flags2 & 0x00000400) off = 0x19;   /* 25 bytes, + time2 */
}
if ((flags & 0x02200000) || (flags2 & 0x0020)) off += 4;    /* pitch */
size_t end = off + 4;                /* fallTime, always */
if (flags & 0x00001000) end = off + 0x14;   /* falling: + 4 floats = 20 bytes */
if (flags & 0x04000000) end += 4;    /* splineElevation */
```

Every one of these matches the table above:

| flag | documented | here |
|---|---|---|
| transport | `flags & 0x200` | same, 21 bytes, 25 with `flags2 & 0x400` |
| pitch | `0x200000 \| 0x2000000`, or `flags2 & 0x20` | `0x02200000` - the same two bits |
| falling | `flags & 0x1000` | same, `+0x14` = 20 bytes = the four floats |
| splineElevation | `flags & 0x4000000` | same, `+4` |
| fallTime | always | `off + 4`, unconditional |

The 21-byte transport block is `packedGuid + f32 x,y,z,o (16) + u32 time (4) + u8 seat (1)`,
which is what the table describes; the extra 4 bytes are `time2`.

`ClntObjMgr_ReadMovementInfoBlock` @ `0x004F5050` zeroes a 0x24-byte (36-byte) local before
reading - **nine `f32`s**, which is exactly the nine speeds the table lists (walk, run, runBack,
swim, swimBack, flight, flightBack, turn rate, pitch rate).

## The MSG_MOVE_* family (T-0024)

`MSG_MOVE_*` are the same opcodes in both directions; the client registers one handler for ~60 of
them. Its payload is **a packed GUID followed by exactly the same MovementInfo** as a MOVEMENT
update block - not a variant - which is why `readMovementInfo` is shared between the two parsers
rather than reimplemented.

```
NetClient_HandleMove @ 0x00741B60        read_packed_guid(&guid)
  └─ find object by guid  (Unit_C.cpp:0x515)
      ├─ unknown -> seek the reader to the end and return; the packet is discarded
      └─ known   -> Unit_ApplyMove @ 0x00740D30
                     └─ reads the MovementInfo, then switches on the opcode:
                        0x0B5 start forward, 0x0B6 start backward, 0x0B7 stop, ...
```

`Unit_ApplyMove` @ `0x00740D30` reads through `FUN_004F4D40` into a 96-byte local and then
dispatches on the opcode - 0x0B5 and 0x0B6 reach the same function with a direction argument,
0x0B7 and 0x0BA and 0x0BE reach the corresponding "stop" functions. So the *parsing* is shared
with the update block (`ClntObjMgr_ReadMovementInfo` @ `0x004F4CA0` has exactly one caller,
`ClntObjMgr_ReadMovementInfoBlock`), while the *application* is per-opcode.

We are stricter than the client in two places on purpose. The client checks neither the reader's
health nor that it consumed the packet, because it seeks to the end instead; a layout mismatch
there would be invisible. `parseMove` rejects both a truncated payload and one with trailing
bytes, so a wrong layout is an error rather than a position that is quietly wrong.

`SMSG_DESTROY_OBJECT` (0x0AA) is a single packed GUID. `SMSG_MONSTER_MOVE` (0x0DD) is **not** a
MovementInfo (an earlier version of this file said it was): it is a spline with its own layout,
see [movement.md](movement.md).

## Packed rotation (UPDATEFLAG_ROTATION, gameobjects)

A unit quaternion in 64 bits with `w` implied: **x** in bits 42..63 (22-bit signed, / 2^21), **y** in bits
21..41 and **z** in bits 0..20 (21-bit signed, / 2^20), `w = sqrt(1 - x² - y² - z²)`. The client's packer is
`FUN_004F43B0` (it flips the quaternion's sign first so that `w >= 0`); no unpacker was found by its constants,
so `net::unpackRotation` is that packer's inverse. Checked on a capture: for every ordinary gameobject the
unpacked yaw equals the orientation float of the same create block (`owtool pkt gameobjects`).
`GAMEOBJECT_PARENTROTATION` is identity for ordinary gameobjects and repeats the rotation for elevators;
transports (high GUID 0x1FC) send identity and only the orientation.

## Open questions

- The meaning of the UNKNOWN (0x8) and LOWGUID (0x10) values AzerothCore sends (it uses guessed
  constants). The client applies them in `ClntObjMgr_ReadUpdateBlocks`'s callers, which are not
  traced yet.
- `ClntObjMgr_ReadValueBlocks` switches on the packed-GUID's high byte into per-type readers
  (`ClntObjMgr_ReadUnitValues` @ `0x004D63B0` and siblings). Those test update-field mask bits at
  `object + 0xBC`; the mask-bit names have not been established.
