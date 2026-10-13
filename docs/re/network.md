# Network (original client)

## World connection: NetClient

`NetClient` owns the world-server connection. `ClientServices::s_currentConnection` (`0x00C79CF4`) points to it.

| Offset | Field (our name) | Evidence |
|---|---|---|
| `+0x000` | vftable | `vtbl+0x4C` is called with the opcode before dispatch (a per-message hook or trace?) |
| `+0x53C` | handler table `fn[0x51F]` | `NetClient::ProcessMessage` |
| `+0x534` | connection state; `5` = authenticated (world packets flow) | Send and HandleData both require 5 |
| `+0x538` | `u8` flag selecting an alternate send path (`0x006329D0(2,0,0)` …) | NetClient::Send, not yet understood |
| `+0x19B8` | handler context table `void*[0x51F]` | passed as the handler's first argument |
| `+0x2E38` | `WowConnection*` | NetClient::Send flushes through it |
| `+0x2E9C` | bytes sent (per connection) | NetClient::Send |
| `+0x2ED0` | lock/critical-section-like object | NetClient::HandleData |

### Send path
`ClientServices::SendPacket(CDataStore*)` @ `0x006B0B50` → `NetClient::Send` @ `0x00632B50`. The data store
holds `u32 opcode` + body in `[read, size)`. Header encryption happens further down (`0x004675F0`, likely
`WowConnection::SendMessage`; not yet confirmed).

### Receive path
`WowConnection` → `NetClient::HandleData(a, data, size)` @ `0x00632460` (decrypted, size header stripped) → wraps the bytes in
a stack `CDataStore` (`alloc = -1`) → `NetClient::ProcessMessage(a, msg, 0)` @ `0x00631FE0`, which reads a `u16`
opcode and calls `handlers[opcode](context[opcode], opcode, a, msg)`. If no handler exists, it calls `msg->vftable[6]`.

### `SMSG_AUTH_CHALLENGE` is dispatched through `ProcessMessage` after all (corrected 2026-10-13, T-0009)

**This note has been wrong three times. The original text claimed "it arrives before the state becomes
5"; a later revision blamed `HandleData`'s `state == 5` gate; a third read claimed a separate
dispatcher. All three are wrong. The real mechanism is handler *remapping*.**

There is **one** dispatch table: `NetClient::ProcessMessage` @ `0x00631FE0` reading
`handlers[opcode]` at `this + 0x53C` with contexts at `this + 0x19B8`.

During the auth phase the client **temporarily points those table entries at the realm handler**:

```c
// FUN_004650E0 - the RealmConnection constructor (vtable 0x009E8258, NetClient at +3000 dwords)
NetClient::SetMessageHandler(0x1EC, RealmConnection::MessageHandler, conn);   // 0x00631FA0
```

and `FUN_00465320` puts it back afterwards with

```c
// FUN_00631FC0 = NetClient::ClearMessageHandler
*(uint32_t *)(self + 0x53C + opcode * 4) = 0;
*(uint32_t *)(self + 0x19B8 + opcode * 4) = 0;
```

So `SMSG_AUTH_CHALLENGE` **does** arrive through `ProcessMessage` — it is simply routed into
`RealmConnection::MessageHandler` for the duration of the auth phase, which is why it behaves unlike
every other opcode.

`RealmConnection::MessageHandler` @ `0x00464F50` then switches on the opcode itself —
`0x3A 0x3B 0x3C 0x41 0x4C 0x4D 0x4F 0x1EE 0x2EF 0x4AB` — and reports anything else as
`"RealmConnection::MessageHandler"` / `"Message Under Read!"` with `ID:%d Read:%d Size:%d`.
`0x1EE` → `FUN_00464640`, which traces the literal `"SMSG_AUTH_RESPONSE"`, so that is the
SMSG_AUTH_RESPONSE handler.

**State `+0x534 == 5` means *connected*, not *logged in*.** `FUN_00464350` is the
connection-established callback: it traces `"Connected"`, clears `+0x2F18`, calls the connection's
vtable `+0x3C`, then sets state to 5. `HandleData`'s `CMP [ESI+0x534],5` is therefore satisfied from
the moment the socket is up — so it is not what excludes the challenge.

#### The auth-phase handler map

`RealmConnection_ctor` registers **11** opcodes, all to `RealmConnection::MessageHandler`:
`0x1EC 0x1EE 0x2EF 0x3A 0x3B 0x3C 0x41 0x4C 0x4D 0x4F 0x4AB`. The handler's own switch covers **ten**
of them — `0x1EC` has **no case**. That is not a decompiler artefact: `grepfn 0x464000 0x465000 0x1ee`
finds `RealmConnection::MessageHandler`, while the same search for `0x1ec` returns nothing in that
range (though `grepfn` has been observed to miss functions elsewhere, so treat this as strong rather
than conclusive).

| opcode | handler | what it does |
|---|---|---|
| 0x3A | `FUN_00464780` | read one u32, forward to connection vtable `+0x50` |
| 0x3B | `FUN_00464C10` | reads ~10 realm-list fields into `+0x2EE4 … +0x2F08`, calls vtable `+0x14` |
| 0x3C | `FUN_004647B0` | read one u32, forward to connection vtable `+0x54` |
| 0x1EE | `FUN_00464640` | `SMSG_AUTH_RESPONSE` (traces the literal name) |
| 0x2EF | `FUN_00464410` | `SMSG_ADDON_INFO` |
| 0x4AB | `FUN_00464730` | `SMSG_CLIENTCACHE_VERSION` |
| 0x4D / 0x4F | vtable `+0x5C` / `+100` | thin |

### `CMSG_AUTH_SESSION` is built by `NetClient_SendAuthSession` @ `0x00464830` (found 2026-10-13)

**FOUND.** The open question from three sessions of T-0009 is closed: the builder is
`NetClient_SendAuthSession` @ `0x00464830`.

```c
// NetClient_OnConnected @ 0x00464350 - the "Connected" callback
(*(int **)(self + 12000) + 0x3C)(self);   // vtable slot +0x3C == 0x009E8294 == FUN_00464830
NetClient_SetStateLoggedIn();             // state +0x534 := 5
```

`0x009E8294` is entry `+0x3C` of `NetConnection::vftable` (`0x009E8258`, installed by
`RealmConnection_ctor`). So `CMSG_AUTH_SESSION` goes out from the connection-established callback
itself — no `SMSG_AUTH_CHALLENGE` handler is involved in sending it at all.

**It calls `NetClient::Send` (0x00632B50) directly, not `ClientServices::SendPacket` (0x006B0B50).**
Measured, not inferred: with a detour on `SendPacket` installed and `OW_SEND_LOG=1`, the login logged
`sendPacket 0x4ff` and `sendPacket 0x38c` but **no** `sendPacket 0x1ed`, while the capture's first
record *is* `0x1ED`. That is why the `SendPacket` detour route (the plan in `.agentwork/NEXT.md`)
would have kept coming up empty, and it is the answer to the "why doesn't the sweep find a literal
`PUSH 0x1ED`" puzzle too: the opcode is pushed to `PutUInt32` as **`0x1ed`**, and the opcode-sweep
tooling missed it.

#### The packet

`CDataStore` build calls in order (all on a stack store, `alloc = -1`):

| # | call | bytes | what |
|---|---|---|---|
| 1 | `PutUInt32(0x1ED)` | 4 | opcode |
| 2 | `PutUInt32(0x3034)` | 4 | build 12340 |
| 3 | `PutUInt32(this+0x504)` | 4 | login server id |
| 4 | `PutCString(this+4)` | strlen+1 | account name (with NUL) |
| 5 | `PutUInt32(this+0x530)` | 4 | login server type |
| 6 | `PutUInt32(CRandom_Next(&rng))` | 4 | random client seed |
| 7-9 | `PutUInt32(this+0x2F30/34/38)` | 12 | region / battlegroup / realm |
| 10 | `PutUInt64(param_2+8, param_2+0xC)` | 8 | DoS response |
| 11 | `PutBytes(digest, 0x14)` | 20 | SHA-1 digest |
| 12 | `AddonInfo_Encode` | 4+N | u32 uncompressed size + zlib blob |

Verified against the real capture `captures/2026-10-13-101206.owpk` (279 bytes):

```
0000  34 30 00 00 | 00 00 00 00 | 4f 50 45 4e 57 4f 57 00   build, serverId, "OPENWOW\0"
0010  40 00 00 00 | 00 00 00 00 | ea d5 b8 0c               type=0x40, 0, seed=0x0CB8D5EA
0020  00 00 00 00 | 01 00 00 00 | 01 00 00 00               region, battlegroup, realm
0028  00 00 00 00 f4 09 9c bd                                 u64 DoS response
0030  8f 77 be 0a 19 cd 3d fe f3 91 3d 81 3d 39 5e 4b       digest[20]
0044  9e 02 00 00 78 9c ...                                  u32 670 + zlib stream
```

The digest input, from the `Sha1_Update` call sequence:

```c
Sha1_Init(&sha);
Sha1_Update(&sha, this+4, CStrLen(this+4));   // account name, no NUL
Sha1_Update(&sha, &zero, 4);                  // u32 0
Sha1_Update(&sha, &random, 4);                // the CRandom_Next seed sent in field 6
Sha1_Update(&sha, param_2, 4);                // serverSeed (param_2 of this function)
Sha1_Update(&sha, this+0x508, 0x28);          // sessionKey K, 40 bytes
Sha1_Final(digest, &sha);
```

i.e. `SHA1(account || u32(0) || clientSeed || serverSeed || K[40])` — which is exactly what
`ow::net::WorldSession::connect` already computes, so our sender matches the original.

The random seed is not `rand()`: `CRandom_Seed(&rng, 0)` then `CRandom_Seed(&rng, OsGetAsyncTimeMs())`
(0x004C1510 / 0x0086AE20) drive a lagged additive generator (`CRandom_Next` @ 0x00464580). Irrelevant
for correctness, but it means the value is not reproducible from a fixed seed — useful when diffing
captures.

**How it was found** (the route that worked, for the next time): a detour on `NetClient::Send` with
`OW_TRACE_OPCODES=1ED` already existed; all it needed was a working stack scan. The scan read 16 KB
above the frame unconditionally and faulted with an access violation at the first traced send, so
nothing had ever come back. Clamping it to the thread's committed stack (`TEB.StackBase`/
`StackLimit`, `fs:[4]`/`fs:[8]`) made it return immediately, and the outermost in-text return address
was `0x004649ed` — inside `FUN_00464830`. That is the whole answer in one run.

#### Dead ends worth not repeating

- **`ClientServices::SendPacket` @ `0x006B0B50`** has ~100 call sites and is *not* on this path. It is
  the general game-UI send helper; the auth session bypasses it. Do not detour it for this.
- The `0x1ED`-immediate sweep: `PUSH 0x1ED` is at `0x004648A5`, so a literal *does* exist. The earlier
  sweep missed it because it only looked in `0x00400000`–`0x00500000` for functions it could
  attribute, and `FUN_00464830` has **no named xrefs from code** — it is only reachable through the
  vtable at `0x009E8294`. `callers 0x00464830` returns nothing; `xrefs` shows only DATA.
- The realm handlers are thin, and so is the answer: the reply is not built by a handler, it is built
  by the connect callback.

### Handler registration
DONE (T-0005): the setter is **`NetClient::SetMessageHandler` @ `0x00631FA0`**

```asm
MOV EAX,[EBP+8]        ; opcode
MOV EDX,[EBP+0xC]      ; handler
MOV [ECX+EAX*4+0x53C],EDX
MOV EDX,[EBP+0x10]     ; context
MOV [ECX+EAX*4+0x19B8],EDX
RET 0xC
```

Registration sites are `push context; push handler; push opcode; call 0x00631FA0`. Many go through
the wrapper `FUN_006B0B80(opcode, handler, context)`, which checks the connection is live first.
`re/scripts/extract_opcodes.py` decodes both and produces **599 registrations** in
`docs/protocol/opcodes.md`. 53 of the 55 server-to-client opcodes in a real capture are covered;
the two exceptions (`SMSG_ACCOUNT_DATA_TIMES`, `SMSG_WARDEN_DATA`) are handled off this path.

## Observed login sequence (capture 2026-10-10, AzerothCore, Warden on)

(Captures taken before the idle-logout fix in docs/re/hook.md end with the client sending `CMSG_LOGOUT_REQUEST`
~0.4 s after `SMSG_LOGIN_VERIFY_WORLD`. That is an artefact of automation, not normal behaviour.)

`CMSG_AUTH_SESSION` → Warden exchange (`SMSG/CMSG_WARDEN_DATA` ×3) → `SMSG_AUTH_RESPONSE` → `SMSG_ADDON_INFO`
→ `SMSG_CLIENTCACHE_VERSION`, `SMSG_TUTORIAL_FLAGS` → `CMSG_READY_FOR_ACCOUNT_DATA_TIMES`, `CMSG_CHAR_ENUM`,
`CMSG_REALM_SPLIT` → `SMSG_ACCOUNT_DATA_TIMES`, `SMSG_REALM_SPLIT`, `SMSG_CHAR_ENUM`.
Entering the world adds `SMSG_LOGIN_VERIFY_WORLD`, `SMSG_UPDATE_OBJECT` plus `SMSG_COMPRESSED_UPDATE_OBJECT`, and
`SMSG_INITIAL_SPELLS`, `SMSG_ACTION_BUTTONS`, `SMSG_INITIALIZE_FACTIONS`, etc. Reproduce with the recipe in docs/TESTING.md.
