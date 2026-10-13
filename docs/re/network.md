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

### Why `SMSG_AUTH_CHALLENGE` never reaches `ProcessMessage` (narrowed, T-0009)

The opcode **is** registered like any other — `docs/protocol/opcodes.md` gives `0x1EC` →
handler `0x00464F50` — so the table entry exists. It is never *reached*, because
`NetClient::HandleData` gates the whole dispatch on the connection state:

```asm
0063247c  CMP dword ptr [ESI + 0x534], 0x5
00632496  JNZ 0x006324f0              ; not logged in -> fall through to
006324c9  CALL 0x00631fe0             ;   ...release the lock and return 1
006324f0  CALL 0x004d3700             ; (FUN_004D3700, lock release)
006324f5  MOV EAX, 0x1
```

`SMSG_AUTH_CHALLENGE` arrives while state < 5, so `HandleData` drops it before
`ProcessMessage` runs.

There are exactly **three** callers of `ProcessMessage`: `NetClient::HandleData` plus
`FUN_00714AD0` and `FUN_007169A0`. The login path must be one of those two (neither is
decompiled yet — `FUN_007169A0` uses a fastcall/`in_EAX` shape that Ghidra mangles, so read it in
disassembly). The neighbouring `NetClient` methods show the state machine: `0x00632510` sets
state = **5** (the logged-in transition, called after login) and `0x00632540` sets state = **2**
and calls `FUN_007653B0`.

**Still open:** which of the two `ProcessMessage` callers runs during login, and where
`CMSG_AUTH_SESSION` (0x1ED) is built. `docs/re/network.md` line 54 records the observed sequence.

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
