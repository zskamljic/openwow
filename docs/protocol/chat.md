# Chat

How we talk and how the server answers, in 3.3.5a (build 12340). Two packets carry nearly all of it:
`CMSG_MESSAGECHAT` (0x095) out and `SMSG_MESSAGECHAT` (0x096) in, with `SMSG_GM_MESSAGECHAT` (0x3B3)
the same thing for a GM's own chat and `SMSG_NOTIFICATION` (0x1CB) a bare line of server text.

Everything below was read out of `Wow.exe` **and** checked against AzerothCore's reader and writer;
where the two could differ, both agree with what a live server sends. Our code:
`src/net/chat.{hpp,cpp}`, `ow::client::Session` (`say`/`whisper`/`channel`, `takeChatLines`), the
interim chat box in `Hud` and `owbot`'s `--say`/`--whisper`.

The client's own addresses: `Script_SendChatMessage` 0x0050D170 writes `CMSG_MESSAGECHAT`,
`FUN_005098B0` the add-on flavour; `FUN_0050EBA0` → `FUN_0050BE70` reads `SMSG_MESSAGECHAT` and
`FUN_0050EBC0` calls the same reader with the GM flag for `SMSG_GM_MESSAGECHAT`; `FUN_006E2E90`
handles the three notices; `FUN_00507A80` writes `CMSG_JOIN_CHANNEL`, `FUN_005093F0`
`CMSG_LEAVE_CHANNEL`, `FUN_0050E120` reads `SMSG_CHANNEL_NOTIFY` and `FUN_00505DC0`
`SMSG_CHANNEL_LIST`.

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
u8   chatTag            bits: 1 AFK, 2 DND, 4 GM, 0x10 DEV (the reader 0x0050BE70 turns them into the events' flags
                        "AFK", "DND", "GM", "DEV"; corrected T-0329, it said 1 = GM)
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

One line of server text and nothing else - "You cannot speak that language", "Unknown command", an
autobroadcast. Both client and server read/write it as a bare null-terminated string
(`ChatHandler::SendNotification` splits on newlines and sends one packet per line).

## The three chat notices

A chat that *did not happen* comes back as its own packet, not as a line, and the client turns each
into an error box (`FUN_006E2E90` picks the error id per opcode):

| opcode | payload | the client's error |
|---|---|---|
| `0x2A9` `SMSG_CHAT_PLAYER_NOT_FOUND` | cstring name | 0x100, "Player %s not found" |
| `0x32D` `SMSG_CHAT_PLAYER_AMBIGUOUS` | cstring name | (the client ignores this one) |
| `0x219` `SMSG_CHAT_WRONG_FACTION` | nothing | 0xFF |
| `0x2FD` `SMSG_CHAT_RESTRICTED` | `u8` kind (0 combat, 1 silence, 2 profanity, 3 spam, 4 dungeon) | 0x1EF + kind |

Without them a whisper somebody refuses looks exactly like a lost packet - which is how the first
live test went: nothing came back, and it took reading AzerothCore to find out that the answer *was*
there, in 0x2A9.

## Channels

`CMSG_JOIN_CHANNEL` (0x097) and `CMSG_LEAVE_CHANNEL` (0x098) come from the client's own writers,
`FUN_00507A80` and `FUN_005093F0`:

```
join:  u32 channelId, u8 0, u8 0, cstring name, cstring password
leave: u32 channelId, cstring name
list:  cstring name
```

Each writer starts with `PutUInt32(opcode)`, as every client writer does: that u32 is the
packet header's opcode, **not** payload. Until T-0162 openwow wrote it into the payload as well, so
the server read the join's channel id as 0x97 (no such ChatChannels row: dropped silently) and the
list query's name as "\x9A" (`ByteBufferException ... (opcode: 154)` on the worldserver console).

The ids are ChatChannels.dbc's (`owtool dbc dump ChatChannels --csv`): General 1, Trade 2,
LocalDefense 22, WorldDefense 23, GuildRecruitment 25, LookingForGroup 26.

Asking is a third packet, `CMSG_CHANNEL_LIST` (0x09A): just the channel name. The server answers
with `SMSG_CHANNEL_LIST` (0x09B, the reader `FUN_00505DC0`) when we are on the channel and with
`SMSG_CHANNEL_NOTIFY` (0x099, the reader `FUN_0050E120`) when we are not. Both start
`u8 noticeType, cstring name`, and:

| packet | after the name |
|---|---|
| 0x09B | `u8 flags`, `u32 count`, then `count` × (`u64 guid`, `u8 flags`) - who is on it |
| 0x099 `0x00`/`0x01` | `u64 guid` - somebody joined / left |
| 0x099 `0x02` | `u8 flags`, `u32 channelId`, `u32 0` - **we** joined |
| 0x099 `0x03` | `u32 channelId`, `u8 isConstant` - **we** left |
| 0x099 `0x04`.. | nothing (wrong password, not a member, moderation) |

`Session` asks for all six channels once it is in the world and keeps what comes back in
`joinedChannels()`, which is what `/1`..`/9` address.

The server does not put a logging-in player into the initial channels (docs/re/server-quirks.md),
so the answers are NOT_MEMBER until something joins. Verified live (T-0162, 2026-10-20, Owtwo at
Lake Everstill): `--say "/join General"` gets `SMSG_CHANNEL_NOTIFY` 0x02 (`02 "General" 18 01000000
00000000`), the list query for General gets `SMSG_CHANNEL_LIST` with one member (`01 "General" 18
01000000 eb03000000000000 00`), and the other five NOT_MEMBER (0x05).

## Verified live (2026-10-18, Northshire Valley, two clients)

`openwow --login owtest:owtest --char Owtwo --say "hello Northshire" --whisper Owshield "psst, meet
me here"` with `owbot --user openwow --pass openwow --enter Owshield --seconds 130` already in the
world:

```
openwow: we Say "hello Northshire"          openwow: we whisper to Owshield: psst, meet me here
openwow: session: chat 0x3eb type 0x1: hello Northshire     <- our own say, echoed
openwow: session: chat 0x3ec type 0x9: psst, meet me here   <- Owshield's whisper-inform echo
owbot:   36.5s Say #0x3eb: hello Northshire
owbot:   36.5s Whisper #0x3eb: psst, meet me here            <- the whisper arrived
```

A whisper to ourselves (`--whisper Owtwo "hello me"`) comes back as a `WHISPER` (0x07) **and** a
`WHISPER_INFORM` (0x09), which is how AzerothCore's `Player::Whisper` does it: the message to the
target plus the echo to the sender. A whisper to a GM character is refused with
`SMSG_CHAT_PLAYER_NOT_FOUND` until that character has used `.whispers on`.

GM commands from the chat box, verified against the server's own answer:

```
openwow --char Owshield --say ".whispers on"   -> session: chat 0x0 type 0x0: Accepting Whisper: ON
openwow --char Owshield --say ".levelup 1"     -> owbot's next character list: Owshield level 2 (was 1)
```

(`.levelup` wants the levels first and the name second - `.levelup 1` levels *us*,
`.levelup 1 $Owshield` is what the syntax string means but AC's parser takes `$` literally.)

## FrameXML's chat frame

In the game UI (the default) chat is FrameXML's ChatFrame1: the session's lines become the client's CHAT_MSG_*
events and the edit box sends through SendChatMessage, with the client's numbered channel table
(docs/re/chat-frame.md, T-0329). A custom channel (`/join OwChatTest`) goes out with id 0 (0x00507A80 fills the
id only from a ChatChannels row of that name; until T-0329 we refused such names).

## Text emotes (T-0365)

`/bow`, `/wave` and the rest are FrameXML slash commands (the `EMOTE<n>_CMD<n>` / `EMOTE<n>_TOKEN`
globals in ChatFrame.lua), not chat text. They call the client's `DoEmote` (`Script_DoEmote`
`0x00500980`), which finds the name case-insensitively in `EmotesText.dbc` and sends
`CMSG_TEXT_EMOTE` `0x104` (`0x006DD9E0`): `u32` EmotesText id, `u32` language, `u64` target guid
(zero for no target or the player). The original also plays the emote animation locally before
sending; we leave that to the server's `SMSG_EMOTE`, which our unit animator already handles.

`SMSG_TEXT_EMOTE` `0x105` (`0x00504070`) carries `u64` sender guid, `u32` EmotesText id, `u32`
emote number (the language the sender chose), `u32` string length (including its NUL) and that
many bytes of target name. The server does not send a line of text: `0x00503660` picks one of the
eight `EmotesTextData` ids at byte offsets +12..+44 of the EmotesText row, using
`(sender is player ? 2 : 0) | (target is player ? 1 : 0) | (no target ? 4 : 0)` and the gender bit 8
(the 3.3.5a rows leave those ids at 0, so the client falls back to the same ids). It fills `%s`
with the sender and target names and fires `CHAT_MSG_TEXT_EMOTE` with the usual 13 chat arguments.
`Session` keeps the packet fields until `HudWorld::takeChatLines` has the DBCs and names to format
it; a sender whose name is not known yet is queued by `0x00502EA0` in the client.

Verified live against the shared server: `/bow` and `/wave Owshield` sent `0x104` with ids 17 and
101, the server answered with `0x103` plus `0x105`, and a `CHAT_MSG_TEXT_EMOTE` listener saw
`You bow down graciously.|Owtwo|0x00000000000003EB` (no FrameXML error).

## What the interim chat box does

`Hud` (the interim one, `--interim-hud` only): Enter opens it, typing goes into it (the
character stands still while it is open, as in the client), Enter sends, Escape closes. The line's
first word chooses the type:

| line | sends |
|---|---|
| `hello` | `SAY` |
| `/y hello` (`/yell`, `/sh`, `/shout`) | `YELL` |
| `/w Owtwo hello` (`/whisper`, `/t`, `/tell`, `/send`) | `WHISPER` to Owtwo |
| `/1 hello` | `CHANNEL` to the first channel we joined |
| `/s hello`, `/say hello` | `SAY` (the command word is matched whole, without case) |
| `/join General`, `/leave Trade` | `CMSG_JOIN_CHANNEL` / `CMSG_LEAVE_CHANNEL` |
| `.tele ...` | `SAY` - the server parses its `.` commands |
| `/dance`, `/cast ...`, any other slash command | nothing: in the client these are Lua (DoEmote, CastSpellByName, ...); never sent as chat (an earlier version said `/dance` as text) |

Which line means what is `net::parseChatCommand`'s job, not the HUD's, so it is unit-tested
(tests/chat_test.cpp). For unattended runs `--say TEXT`, `--yell TEXT` and `--whisper NAME TEXT`
send the same lines once, next to `--attack-after` and `--release-after`; `owbot` grew the same two
options, which is what makes a whisper round trip possible without a second window.

The server writes its chat with the client's colour markup (`|cff4CFF00AccountAchievements |rmodule.`).
`net::stripChatCodes` gives the plain text back for the interim box - ChatFrame1 renders the colours
instead of dropping them.

## Not done

- **The chat frame**: ChatFrame1 is FrameXML's (T-0329; its own "not done yet" in docs/re/chat-frame.md).
- **Text over heads** for say/yell: the board marks it optional, and it needs the same projection the
  floating damage text uses (which works, see T-0123).
- `/say`-style languages other than common; no `/afk` and `/dnd` either (both are just another
  `ChatType` once `Session::say` takes one).
- **Add-on messages** (`LANG_ADDON`, two strings) and battle.net chat.
- **The guild, party and raid channels**: the packets are `CHAT_MSG_*` values in the same packet, so
  they need the social/group state we don't have yet.
- **A channel that works against this server**: see docs/re/server-quirks.md.