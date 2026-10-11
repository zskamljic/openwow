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

`SMSG_AUTH_CHALLENGE` doesn't reach `ProcessMessage`: it arrives before the state becomes 5 and is handled
on another path (TODO: find it, together with CMSG_AUTH_SESSION construction).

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
