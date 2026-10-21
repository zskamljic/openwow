# Account data (macros, bindings, config)

The client's per-account and per-character files, kept on the server zlib-compressed. Read out of Wow.exe build 12340
and the original's captures (T-0195).

| Type | Contents | Scope |
|---|---|---|
| 0 / 1 | config-cache.wtf | account / character |
| 2 / 3 | bindings-cache.wtf | account / character |
| 4 / 5 | macros-cache.txt | account / character |
| 6 | layout-cache.txt | character |
| 7 | chat-cache.txt | character |

## Packets

- `CMSG_READY_FOR_ACCOUNT_DATA_TIMES` (0x4FF, no payload): the glue screens send it before the character list; the
  server answers with the account's times. AzerothCore accepts it (STATUS_AUTHED) in the world too.
- `SMSG_ACCOUNT_DATA_TIMES` (0x209): u32 server time, u8 1, u32 type mask, one u32 time per set bit in type order
  (0 = nothing stored). At login the mask is 0x15 (types 0, 2, 4), on entering the world 0xEA (1, 3, 5, 6, 7) -
  measured in the captures.
- `CMSG_REQUEST_ACCOUNT_DATA` (0x20A): u32 type. The client asks for a type whose server time is newer than its
  cached copy; we keep no cache, so we ask for the macro types the server has a time for.
- `SMSG_UPDATE_ACCOUNT_DATA` (0x20C, `0x006B9730`): u64 guid (0 for an account type, the player's for a character
  one), u32 type, u32 time, u32 uncompressed size, then the zlib data (none when the size is 0); inflated by
  `0x00778180`.
- `CMSG_UPDATE_ACCOUNT_DATA` (0x20B): u32 type, u32 time, u32 uncompressed size, zlib data. The original uploaded its
  files when the server's times were 0, and a changed macro file on logout.

## The macro file

Written by `0x005668F0`: per macro `MACRO <id> "<name>" <icon>`, its body one line at a time, `END`, each line ending
in CR LF (the server stores them with LF). Measured: a character macro the original created on Owbot is
`MACRO 16777217 "OwTest" INV_Misc_QuestionMark` (id 0x01000001).

An action slot holds a macro when its top **nibble** is 4 (`0x005648A0`: `& 0xF0000000 == 0x40000000`); the macro's id
is the low 28 bits. The same macro on slot 12 was stored as type 0x41, action 1 = 0x41000001. UseAction runs it by id
(`0x00566DC0` -> `0x00564DB0`): each line through the chat box's slash commands, which are Lua (`/cast` is
CastSpellByName, `/target` TargetUnit). Ours: `client::parseMacros`, `Session::macro`, `app::parseMacroLine` and
`Hud::runMacro` (/cast and /use for spells, /target, /cleartarget, /startattack, /stopattack, the chat commands;
conditionals and other slash commands are logged and skipped).
