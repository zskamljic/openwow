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

**Still open: where `CMSG_AUTH_SESSION` (0x1ED) is constructed.** Two constraints now bound the search:

- It is **not** built by pushing a literal opcode — an immediate sweep of `0x00400000`–`0x00500000`
  found only the register/clear pair above, plus unrelated uses of `0x1EC` as a struct offset.
- The realm handlers are all **thin**; none contains crypto. They forward through
  `(**(int **)(self + 12000))`, i.e. the `NetClient` pointer stored by the constructor. So the reply is
  almost certainly sent via `ClientServices::SendPacket` @ `0x006B0B50`, reached indirectly.

Next step: find the callers of `0x006B0B50` in the `0x00464xxx`–`0x00465xxx` login region, or simply
detour `SendPacket` and dump what the client sends while logging in — the capture then answers it
directly.
sweep (the only `0x1ED` hits are `FUN_0047B0A0`/`FUN_0081B530`/`FUN_005216F0` calls, all
coincidental), so the auth-server send path uses a different mechanism than a literal push.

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
