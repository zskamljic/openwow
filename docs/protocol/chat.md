# Chat

How we talk and how the server answers, in 3.3.5a (build 12340). Two packets carry nearly all of it:
`CMSG_MESSAGECHAT` (0x095) out and `SMSG_MESSAGECHAT` (0x096) in, with `SMSG_GM_MESSAGECHAT` (0x3B3)
the same thing for a GM's own chat and `SMSG_NOTIFICATION` (0x1CB) a bare line of server text.

Everything below was read out of `Wow.exe` **and** checked against AzerothCore's reader and writer;
where the two could differ, both agree with what a live server sends. Our code:
`src/net/chat.{hpp,cpp}`, `ow::client::Session` (`say`/`whisper`/`channel`, `takeChatLines`), the
interim chat box in `Hud` and `owbot`'s `--say`/`--whisper`.

## `CMSG_MESSAGECHAT` - what we send

From `Script_SendChatMessage` (0x0050D170), the client's own Lua binding for `SendChatMessage`:

```
u32  0x095
u32  type            net::ChatType
u32  language        net::language (kCommon = 7 for /say)
[cstring target]     only for CHAT_MSG_WHISPER (0x07) and CHAT_MSG_CHANNEL (0x11)
cstring text
```

The target is a **name**, not a guid: a whisper carries the recipient's name and a channel message
the channel's name, both as plain null-terminated strings. The client refuses to send a whisper
without a target ("Whisper message missing target player!") and looks the channel up in its own
channel table first. The server reads it the same way (`recv_data >> to` on a `std::string`, which
is `ReadCString`).

The addon path (`LANG_ADDON`, used by add-ons) sends *two* strings (`FUN_005098B0`); we do not.

## `SMSG_MESSAGECHAT` - what we receive

The client's reader is **`FUN_0050BE70`** (`SMSG_MESSAGECHAT` calls it with 0, `SMSG_GM_MESSAGECHAT`
with 1). Header first:

```
u8   type
u32  language
u64  sender          full u64 (CDataStore::GetGuid64)
u32  flags           always 0 from the server so far ("some flags")
```

Then what comes before the text **depends on the type**, which is the whole awkwardness of this
packet - the client has four branches and AzerothCore's writer has the same five cases:

| type | between the header and the text |
|---|---|
| `MONSTER_SAY/PARTY/YELL/WHISPER/EMOTE` (0x0C-0x10), `RAID_BOSS_EMOTE` (0x29), `RAID_BOSS_WHISPER` (0x2A), `BATTLENET` (0x2F) | u32-prefixed **sender name**, u64 receiver, and a u32-prefixed **receiver name** unless the receiver is a player or a pet |
| `WHISPER_FOREIGN` (0x08) | u32-prefixed sender name, u64 receiver |
| `BG_SYSTEM_*` (0x24-0x26) | u64 receiver, and a receiver name unless the receiver is a player or a pet |
| `ACHIEVEMENT` / `GUILD_ACHIEVEMENT` (0x30/0x31) | u64 receiver |
| everything else | [a u32-prefixed sender name, **only for `SMSG_GM_MESSAGECHAT`**], [for `CHANNEL` (0x11) the channel name as a plain null-terminated string], u64 receiver |

and then, for all of them:

```
u32-prefixed text
u8   chatTag            1 when the sender has GM rights (the client's "[GM]" marker)
u32  achievementId      ACHIEVEMENT / GUILD_ACHIEVEMENT only
```

"A u32-prefixed string" means: u32 length **including** the terminator, then the bytes with that
terminator on the wire (`ByteBuffer::operator<<(std::string_view)` appends a `'\0'`, and the length
written next to it is `size() + 1`). The channel name is the exception: no length, just the string,
which is why the client reads it with an inline read into a 0x80 byte stack buffer.

"Unless the receiver is a player or a pet" is the client's `(hi & 0xf0000000) != 0 &&
(hi & 0xf0f00000) != 0xf0400000` with an empty guid excluded - a player guid is a plain number (its
high dword is 0) and a pet's high dword is 0xf1400000. AzerothCore writes the same case as
`receiverGUID && !receiverGUID.IsPlayer() && !receiverGUID.IsPet()`.

For the types that carry no sender name (a plain say, a whisper, a channel line) the client looks the
sender up in its object manager; so do we (`Hud::nameOf` -> the session's name cache, which asks the
server once per guid with `CMSG_NAME_QUERY`).

## `SMSG_NOTIFICATION`

One line of server text and nothing else - "You cannot speak that language", "Player not found",
"Unknown command", an autobroadcast. Both client and server read/write it as a bare null-terminated
string (`ChatHandler::SendNotification` splits on newlines and sends one packet per line).

## Channel join and leave

Joining a channel is a `CHANNEL_MESSAGE`-family packet we do not send yet; what we *do* use is the
server's answer: `CHANNEL_JOIN` (0x12) and `CHANNEL_LEAVE` (0x13) come through `SMSG_MESSAGECHAT`
with the **channel name as the text**, and that is how the client knows which channels it is in.
`Session::joinedChannels()` keeps that list, which is what `/1`..`/4` in the chat box address.

## What the chat box does

`Hud` (the interim one; the real chat frame is T-0114): Enter opens it, typing goes into it (the
character stands still while it is open, as in the client), Enter sends, Escape closes. The line's
first word chooses the type:

| line | sends |
|---|---|
| `hello` | `SAY` |
| `/y hello` | `YELL` |
| `/w Owtwo hello` | `WHISPER` to Owtwo |
| `/1 hello` | `CHANNEL` to the first channel we joined |
| `.tele ...`, `/dance` | `SAY` - the server parses it (a `.` command or a slash emote is just chat) |

For unattended runs `--say TEXT`, `--yell TEXT` and `--whisper NAME TEXT` send the same lines once,
next to `--attack-after` and `--release-after`.

## Not done

- **The real chat frame** (fonts, colours per channel, scrollback, the mouse wheel, tabs): T-0114.
- **Text over heads** for say/yell: the board marks it optional, and it needs the same projection the
  floating damage text uses (which works, see T-0123).
- **Channel join/leave requests** (`CMSG_CHANNEL_JOIN` and friends) and the channel list, so we only
  ever see channels the server puts us in.
- **Text emotes** (`/wave` sends a `TEXT_EMOTE` with an emote id, not text) and `/say`-style
  languages other than common.
- **Add-on messages** (`LANG_ADDON`, two strings) and battle.net chat.