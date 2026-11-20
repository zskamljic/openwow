# The chat frame (FrameXML's ChatFrame1)

How the 3.3.5a client (build 12340) turns chat packets into the events FrameXML's ChatFrame.lua prints, what its
chat functions answer, and how ScrollingMessageFrame shows the lines. T-0329. The packets themselves are in
`docs/protocol/chat.md`; the UI engine in `docs/re/ui.md`.

Our code: `ow::ui::ChatState` (`src/ui/src/chat.cpp`: the tables, the events of a line), the Lua functions
(`src/ui/src/chat_api.cpp`), ScrollingMessageFrame (`src/ui/src/message_frame.cpp`), the session's lines and its
channel table (`client::Session::ChatLine`, `chatChannels()`), and `app::HudWorld`, which hands them over.

## How it was measured

Besides the decompiles, an original client of our own (`OW_RUN_DIR=.re-cache/client-run-t0329
tools/run-original.sh --hook`, logged in as owtest/Owtwo) with a small add-on in **that overlay only**
(`Interface/AddOns/OwChatTrace`: a frame with `RegisterAllEvents` appending `event|arg1|arg2|...` to a global
table), read back with `tools/orig-lua.sh`. The add-on is new to the overlay, so it starts disabled: `EnableAddOn`,
log out and in again. Every "measured" below comes from that trace.

## A line's events (orig: `0x00509DD0` -> `0x004FDBC0`)

Every chat line goes through `Chat_AddLine` (`0x00509DD0`): the packet reader `0x0050BE70`, the channel notices
`0x0050E120`, the game errors (`GameError_Show` `0x005216F0`) and the MOTD. It fills in the names from the caches,
counts the line (`0x00BCF000`) and fires the event `0x009FBE80[type]` (the CHAT_MSG_* ids; 7 and 8 both
CHAT_MSG_WHISPER, BATTLENET's id has no name) with thirteen arguments, `"%s%s%s%s%s%s%d%d%s%d%d%s%u"`:

| # | what | where from |
|---|---|---|
| 1 | text | the packet's; an empty SAY/YELL becomes the emote `CHAT_SAY_UNKNOWN`/`CHAT_YELL_UNKNOWN` |
| 2 | sender | the packet's name, else a player's from the name cache |
| 3 | language | Languages.dbc's name for the id (`0x00AD3FF4`); "" for 0 (Universal has no row); 0 for EMOTE, MONSTER_EMOTE, SYSTEM, RAID_BOSS_EMOTE |
| 4 | channel | `"%d. %s"` (number, name) when the channel table has the name, else the name; "" for no channel |
| 5 | target | the receiver's name: the packet's, else a player's from the cache (AzerothCore's receiver for a say is the sender, so a say's target is the sayer) |
| 6 | flags | from the chat tag: 0x10 DEV, 4 GM, 2 DND, 1 AFK (only the ordinary types); "MOTD" for the message of the day |
| 7..10 | zone channel id, number, name, instance | the channel's slot (+0x94, +0, +4, +0x98); 0, 0, "", 0 without one |
| 11 | line id | one more for every line |
| 12 | sender guid | `"0x%016X"` for a player (`0x0074D0D0`), else "" |
| 13 | Battle.net presence | 0 |

Measured: `CHAT_MSG_SAY|hello there|Owtwo|||Owtwo||0|0||0|13|0x00000000000003EB|0`,
`CHAT_MSG_CHANNEL|chan msg|Owtwo||1. General - Elwynn Forest|Owtwo||1|1|General - Elwynn Forest|0|16|...`,
`CHAT_MSG_CHANNEL_JOIN||Owshield||6. OwChatTest|||0|6|OwChatTest|0|104|0x00000000000003EC|0` (an empty text still
fires), the MOTD as `CHAT_MSG_SYSTEM|Welcome to an AzerothCore server.|||||MOTD|0|0||0|1||0`. A whisper to
yourself comes back as WHISPER then WHISPER_INFORM. tests/ui_chat_test.cpp holds them.

Not chat: **SMSG_NOTIFICATION** (`0x00401280`) is `UI_ERROR_MESSAGE` (through `0x00513290`). The **refused chats**
(`0x006E2E90`) are game errors: `GameError_Show` reads the error table `0x00AC8AF0` (0x14 each: GlobalStrings key,
display kind, ..., chat type); kind 0 is a chat line of that type with the formatted string, 2 `UI_ERROR_MESSAGE`.
0x2A9 is `ERR_CHAT_PLAYER_NOT_FOUND_S` with the name, 0x219 `ERR_CHAT_WRONG_FACTION`, 0x2FD error 0x1EF + kind
(`ERR_CHAT_RESTRICTED`, `ERR_CHAT_THROTTLED`, then whatever follows in the table: `ERR_MAIL_REACHED_CAP` and
`ERR_INVALID_RAID_TARGET` as UI errors, `ERR_RAID_LEADER_READY_CHECK_START_S`); 0x32D nothing.
`net::chatNoticeError` is that mapping.

**Channel notices** (`0x0050E120`): our own become `CHAT_MSG_CHANNEL_NOTICE` (0x15) with a word for the text:
YOU_JOINED (YOU_CHANGED when the slot was active), YOU_LEFT (SUSPENDED for a constant channel), WRONG_PASSWORD,
NOT_MEMBER, NOT_MODERATOR, ... and moderation ones `CHAT_MSG_CHANNEL_NOTICE_USER` (0x16). Another player's join or
leave is CHAT_MSG_CHANNEL_JOIN / _LEAVE from their guid, only for a channel in the table (`0x004FDEE0`).
Measured at login: `CHAT_MSG_CHANNEL_NOTICE|YOU_JOINED|||1. General - Elwynn Forest|||1|1|General - Elwynn Forest|0|8||0`.

## The channel table (`0x00BCF094`)

0xA8 a slot, at most ten (`0x00BCF090`): +0 number, +4 name, +0x90 flags, +0x94 the ChatChannels id, +0x98 the
instance, +0x9C inactive. Joining (`ClientServices_SendJoinChannel` `0x00507A80` -> `0x005076B0`) takes the lowest
slot with number 0 (number = slot + 1) unless the name or id has one; with ten taken, error 0x1BA and no packet.
The id sent is the ChatChannels row's whose name matches, **0 for a custom channel**. YOU_JOINED (`0x00507880`)
makes the slot active; YOU_LEFT (`0x00507900`) inactive and `0x00507A30` frees it after the line took its number.
SendChatMessage's CHANNEL target is a slot number; GetChannelName answers number, name, instance;
GetChannelList number and name for every active slot, a zone channel by its ChatChannels name ("General").

The client joins the zone channels by itself on entering a zone (measured: General - Elwynn Forest as 1,
LocalDefense - Elwynn Forest as 3, Trade's 2 kept free). **Not done yet**: we join only what /join asks for.

## The chat windows (`0x00BCF0B0`) and the chat types (`0x00B746E8`)

Ten windows of 0x100 (layout in globals.tsv). Without a chat-cache.txt the client keeps what `0x0050EDD0` set
at start (`0x00501800` per window): no name, font size 0, black at alpha 40/255, locked, saved size 430 x 120,
no saved place; window 1 shown and docked 1 with the first 40 message groups of `0x009FB7C0`, window 2 shown and
docked 2 with the last six (OPENING .. COMBAT_MISC_INFO). FloatingChatFrame names them "General" and "Combat Log".
Measured: `GetChatWindowInfo(1)` = General 0 0 0 0 0.157 1 1 1 nil, `GetChatWindowSavedDimensions` 430 120.

The type table: 62 types in ChatType order (defaults at `0x009FA558`, 0x4C each: name, r, g, b, version,
colorNameByClass), then CHANNEL1..10 in CHANNEL's colour. GetChatTypeIndex is the position + 1 (SAY 2, CHANNEL1 63).
The chat-cache reader `0x00508320` without a file fires UPDATE_CHAT_WINDOWS, then UPDATE_CHAT_COLOR (name, r, g,
b) and UPDATE_CHAT_COLOR_NAME_BY_CLASS (name, false) for all 72; measured right after VARIABLES_LOADED, which is
where `Interface::enterWorld` fires them.

## Sending (`Script_SendChatMessage` `0x0050D170`)

`SendChatMessage(text [,type] [,language] [,target])`: the type by name (`0x004FBB20`), an unknown one raises; an
empty text sends nothing (except AFK/DND); the language by name among the known ones (default: ChrRaces'
BaseLanguage, `0x006D5E70`); WHISPER needs a target, CHANNEL a slot number. Only `||` and `|c...|r` escapes may
be in the text (a `|c` without `|r` is cut there; any other raises). **Not done yet**: the group types (the
client checks the group and shows error 0x50 without one), AFK/DND (`0x006DC640`), the drunk slur (`0x00577F60`).

The default language (`0x006D5E70`) is the player's race only: UNIT_FIELD_BYTES_0's race byte, its ChrRaces row's
BaseLanguage (+0x1C), 0 without a row; so every Horde race speaks Orcish and every Alliance race Common. The
session's own `say`/`whisper`/`channel` (interim HUD, `--say`, `--yell`, `--whisper`) send the same language,
set at login from the character's race (`ow::app::raceLanguage`, T-0258): AzerothCore drops a line in a language the
character doesn't know without an answer, GM commands included. owbot has no DBCs and still sends Common.

ChatFrame.lua's edit box does the rest (slash commands are its own SlashCmdList): ENTER runs the OPENCHAT binding,
the box parses the line and calls SendChatMessage, JoinPermanentChannel (`/join`), ... GetAutoCompleteResults
(`0x0057B3A0`) searches friends, guild, group and recent whisperers; we keep none of those, so it finds nothing.

**SDL text input and the first characters (T-0394)**: OPENCHAT opens and focuses ChatFrame1EditBox from a key
event, but the host only called `SDL_StartTextInput` in `GameUi::update()` at the end of the frame. Keystrokes
that arrived in the same SDL poll loop were delivered before text input was enabled, so SDL never generated
their `SDL_EVENT_TEXT_INPUT` events and the first characters were lost (the nested-X recipe lost most of a
line at a 0.2 s delay, less at 0.5 s, none at 1.5 s). `GameUi::handle()` now calls `syncTextInput()` after each
event, so the focus change reaches SDL before the next key in the queue; `update()` still syncs for focus changed
by a frame's `OnUpdate`. `GameUi::typeText()` checks `SDL_TextInputActive()` so a scripted `type()` models that
same gate and can reproduce the bug without X11 input automation (docs/TESTING.md "Typing immediately after
Return"). The original client has no SDL layer; this is ours to match its behaviour.

## ScrollingMessageFrame (CSimpleMessageScrollFrame)

Its Lua table is `0x00B2CEE0` (`0x00B2D068` is MessageFrame's), its XML `0x0096AC50`: font, fade,
displayDuration, fadeDuration, maxLines, insertMode (TOP or not), `<FontString>` (the lines' font: **not a
region**, GetRegions answers none) and `<TextInsets>`. Measured defaults of `CreateFrame("ScrollingMessageFrame")`:
8 lines, fading after 10 s over 3 s, BOTTOM, CENTER, no font, hyperlinks on.

`AddMessage(text, [r, g, b,] typeID, backFill, accessID, extraData)` (`0x0096A9F0`) puts the message in a ring of
maxLines; without r, g, b it takes the font's colour. The layout (`0x00969FA0`) makes one FontString per message
from the bottom one up, wrapped to the width, each on the one before a line spacing apart, while it fits (the first
always). GetNumLinesDisplayed counts messages, not wrapped lines (measured: 50 high, 12-point lines: 4).
The scroll offset is in messages from the newest: ScrollUp moves while the oldest is not on show, PageUp/Down by the
messages shown, SetScrollOffset clamps to the oldest; a new message keeps a scrolled-up view where it is (measured:
offset 2 became 3), but before the frame was first laid out it counts as at the bottom (measured: 0).
GetCurrentLine is the newest's slot in the ring (-1 after Clear).

**Not done yet**: indented word wrap, hyperlink clicks (OnHyperlinkClick), the per-message fade state the
client keeps (we fade by age), the mouse wheel.
