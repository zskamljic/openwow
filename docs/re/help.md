# The help frame: GM tickets, the knowledge base, Stuck (T-0623)

FrameXML's HelpFrame (`HelpFrame.lua`) and KnowledgeBaseFrame (`KnowledgeBaseFrame.lua`) call the functions of two
Lua tables: `0x00ACFAF8` (GM tickets, `GMTicketInfo.cpp`) and `0x00ACD488` (the knowledge base,
`KnowledgeBase.cpp`), plus `Stuck` (`0x00ACC248`'s table, `0x00510410`). Addresses are Wow.exe 12340.

## Ticket state

Two globals, both cleared by every packet that ends a ticket or a response:

| global | meaning | set by |
|---|---|---|
| `0x00C1E8D0` | the open ticket's id | SMSG_GMTICKET_GETTICKET status 6, SMSG_GMRESPONSE_RECEIVED |
| `0x00C1E8D4` | the GM response's id (non-zero: a response is waiting) | SMSG_GMRESPONSE_RECEIVED; 0 on GETTICKET 6 |

## The Lua functions

| function | address | what it does |
|---|---|---|
| `GetGMTicket()` | `0x005AD070` | `0x005ACBF0`: sends CMSG_GMTICKET_GETTICKET (0x211), empty |
| `NewGMTicket(text, needResponse)` | `0x005AD080` | `lua_isstring(1)` and `lua_type(2) == boolean`, else "Usage: NewGMTicket(ticketDescription, needResponse)"; `Script_CheckProtected(0x11)`; `0x005AC8F0(text, needResponse, 0)` |
| `UpdateGMTicket(text)` | `0x005AD0F0` | `lua_isstring(1)` else "Usage: UpdateGMTicket(ticketDescription)"; protected 0x11; `0x005ACB50` |
| `DeleteGMTicket()` | `0x005AD140` | `0x005ACC60`: with a ticket (`0x00C1E8D0`) and no response (`0x00C1E8D4 == 0`), CMSG_GMTICKET_DELETETICKET (0x217), empty |
| `GMResponseNeedMoreHelp(text)` | `0x005AD150` | `lua_isstring(1)` else "Usage: GMResponseNeedMoreHelp(newTicketDescription)"; protected 0x11; `0x005AC8F0(text, 1, 1)` |
| `GMResponseResolve()` | `0x005AD1B0` | `0x005ACCE0`: with a response, CMSG_GMRESPONSE_RESOLVE (0x4F0), empty |
| `GetGMStatus()` | `0x005AD1C0` | CMSG_GMTICKET_SYSTEMSTATUS (0x21A), empty, always |
| `GMReportLag(type)` | `0x005AD020` | `lua_isnumber(1)` else "Usage: GMReportLag(number)"; `0x005ACF30(truncated)`: with the active player, CMSG_GM_REPORT_LAG (0x502) u32 type-1, u32 map, f32 x, y, z |
| `Stuck()` | `0x00510410` | `Spell_C_CastSpellAsPlayer(g_stuckSpell 0x00BE7D8C, 0, 0, 0)` |

`g_stuckSpell` is filled by `SpellBook_AddSpell` (`0x00542030`) for a learned spell whose **first** effect is 84
(SPELL_EFFECT_STUCK; the same switch fills g_skinSpells for 95), and zeroed by `SpellBook_RemoveSpell`
(`0x0053FAD0`) and `SpellBook_Clear` (`0x0053EC40`).

### The text check (`0x005AC170`)

Create and update check the text first: more than 500 UTF-8 characters (`String_Utf8Length`) is
`ERR_TICKET_TEXT_TOO_LONG` (0x16E); a text whose first token (`String_NextToken` with the delimiters " \t\r\n",
`0x00A16860`) is empty, i.e. nothing but whitespace, is `ERR_TICKET_NO_TEXT` (0x16D). Both are kind 2 errors
(UI_ERROR_MESSAGE).

### CMSG_GMTICKET_CREATE (0x205; `0x005AC8F0`)

Sent only when (`needMoreHelp == 0` and there is no ticket) or (`needMoreHelp != 0` and a response is waiting),
with the active player, and after the text check:

| field | |
|---|---|
| u32 | map id (`ClntObjMgr_GetMapId`) |
| f32 x3 | the player's position (vtable +0x2C) |
| cstring | the text |
| u32 | `needResponse ? 0x11 : 1` |
| u8 | needMoreHelp (1 from GMResponseNeedMoreHelp) |
| u32 | count of chat-ring lines |
| u32 x count | `time() - line time` for each line, oldest first |
| u32 | size of the chat log **including its NUL**, or 0 when it is empty |
| bytes | the chat log deflated (`0x00778040`: zlib 1.2.2 `deflateInit_` at level -1, one `deflate(Z_FINISH)`), only when the size is not 0 |

The chat log is every ring line's formatted text (below) followed by `"\n"` (`0x009E64DC`), oldest first.
AzerothCore reads the same layout (TicketHandler.cpp, `uncompress` then a cstring).

### The chat ring (`0x00B75A60`, 60 x 0x17C0)

`Chat_AddLine` (`0x00509DD0`) passes every line, just before it fires its CHAT_MSG event, to `0x004FDD80`, which
keeps it when the type is one of 1-7, 9-0xB, 0x11, 0x17, 0x18, 0x27, 0x28, 0x2C, 0x2D, 0x2F, 0x33, 0x35-0x37
(`0x004FB1A0`). An entry holds, at +0x3C, the text
`"Type: [%d], Channel: [%s], Player Name: [%s], Sender GUID: [%016I64X], Active player: [%016I64X], Text: [%s]"`
(3000 bytes) and at +0x17B8 `time()`. The write index `0x00BCEFF4` wraps at 60; the ticket walks the 60 slots
from it (oldest first) and takes those whose text is not empty. `Script_CanComplainChat` (`0x004FB300`) reads
the same ring.

### Other requests

- CMSG_GMTICKET_UPDATETEXT (0x207; `0x005ACB50`): with a ticket and no response, after the text check; cstring.

## The packets (`0x005AD240`, `0x006E2E90`)

| opcode | layout | effect |
|---|---|---|
| SMSG_GMTICKET_CREATE 0x206, SMSG_GMTICKET_UPDATETEXT 0x208 | u32 result | 1 `ERR_TICKET_ALREADY_EXISTS` (0x169); 2, 4 GetGMTicket again; 3 `ERR_TICKET_CREATE_ERROR` (0x16A); 5 `ERR_TICKET_UPDATE_ERROR` (0x16B); else nothing |
| SMSG_GMTICKET_GETTICKET 0x212 | u32 status; for 6: u32 id, cstring text (2000), u8 category, f32 age, f32 oldest, f32 update, u8 assigned, u8 opened | 6: response id = 0, ticket id = id, `UPDATE_TICKET` (0x181) `"%d%s%f%f%f%d%d"` with age clamped to >= 0; 0: `ERR_TICKET_DB_ERROR` (0x16C) then `UPDATE_TICKET` without arguments; anything else (AzerothCore's 10, no ticket): `UPDATE_TICKET` without arguments |
| SMSG_GMTICKET_DELETETICKET 0x218 | u32 result | 9: both ids 0, `UPDATE_TICKET` without arguments; else `ERR_TICKET_DB_ERROR` |
| SMSG_GMTICKET_SYSTEMSTATUS 0x21B | u32 status | `UPDATE_GM_STATUS` (0x187) with it (handled in `ClientServices_HandleChatNotice` 0x006E2E90) |
| SMSG_GM_TICKET_STATUS_UPDATE 0x328 | u32 status | 1, 4: GetGMTicket again; 2: both ids 0, `UPDATE_TICKET` without arguments; 3: both ids 0, `GMSURVEY_DISPLAY` (0x1DD) without arguments; else nothing |
| SMSG_GMRESPONSE_DB_ERROR 0x4EE | - | `ERR_GMRESPONSE_DB_ERROR` (0x2A1) |
| SMSG_GMRESPONSE_RECEIVED 0x4EF | u32 response id, u32 ticket id, cstring text (2000), 4 x cstring (4000 each) | both ids stored; the four parts joined into one text; `GMRESPONSE_RECEIVED` (0x28F) `"%s%s"` text, response |
| SMSG_GMRESPONSE_STATUS_UPDATE 0x4F1 | u8 showSurvey | both ids 0; `GMSURVEY_DISPLAY` when non-zero, else `UPDATE_TICKET` without arguments |

Event ids are indices into the event-name table `0x00C24EB0` (filled by `0x00608880`).

## The knowledge base

The knowledge base is **not** a server feature: three loader objects (setup `0x00ACD538`, query `0x00ACD5B0`,
article `0x00ACD600`; state at +4: 0 idle, 1 loading, 2 loaded, 3..8 failed) fetch XML over HTTP
(`0x00870040`, a 5000 ms request) from a hard-coded Blizzard site chosen by locale (`0x00550940`:
`http://support.worldofwarcraft.com/kb/`, `http://support.wow-europe.com/kb/`, ...):

| function | request |
|---|---|
| `KBSetup_BeginLoading(numArticles, page)` `0x00551720` -> `0x00550E10` | `getKBSetup.xml?languageId=&numArticles=&pageNumber=&locale=` |
| `KBQuery_BeginLoading(text, category, subCategory, numArticles, page)` `0x00552580` -> `0x00552140` | `sendKBQuery.xml?searchQuery=&categoryId=&languageId=&numArticles=&pageNumber=&locale=` |
| `KBArticle_BeginLoading(id, searchType)` `0x00551D60` -> `0x00551430` | `sendKBArticleQuery.xml?articleId=&languageId=&searchType=&locale=` |

A loader that is loading or still queued (+0x3C) ignores another BeginLoading. A started request queues the loader
(`0x00BEA7F8`); one that cannot start fails at once. The HTTP callback (`0x00550B80`) sets the state (2 with a
parsed XML document, else 4..8); `CGGameUI_UpdateTimers` (`0x0052AF40` -> `0x00550A80`) takes every queued loader
that is no longer loading and calls its vtable +8 (loaded) or +0xC (failed). Those fire, while the game UI exists
(`0x00BD0880`), `KNOWLEDGE_BASE_SETUP_LOAD_SUCCESS`/`_FAILURE` (0x1E6/0x1E7, vtable `0x00A0D27C`),
`..._QUERY_LOAD_...` (0x1E8/0x1E9, `0x00A0D33C`) and `..._ARTICLE_LOAD_...` (0x1EA/0x1EB, `0x00A0D7C8`), without
arguments. Leaving the world (`0x00552740`) waits for the queue and resets the three states to 0.

Those sites no longer serve the knowledge base, so every load fails. **openwow sends no HTTP request**: a
BeginLoading queues the loader as loading and the next UI update fails it (the client's outcome without the
service). The getters therefore only ever answer their not-loaded side:

| function | address | not loaded |
|---|---|---|
| `KBSetup_IsLoaded`, `KBQuery_IsLoaded`, `KBArticle_IsLoaded` | `0x00551760`, `0x00551B90`, `0x00551DA0` | false |
| `KBSetup_GetLanguageCount`, `..GetLanguageData`, `..GetCategoryCount`, `..GetCategoryData`, `..GetSubCategoryCount`, `..GetSubCategoryData`, `..GetArticleHeaderCount`, `..GetArticleHeaderData`, `..GetTotalArticleCount` | `0x00551790`, `0x005517D0`, `0x005518C0`, `0x00551900`, `0x005523A0`, `0x00552440`, `0x005519F0`, `0x00551A30`, `0x00551B40` | `luaL_error "<name>() failed because setup is not loaded"` |
| `KBQuery_BeginLoading` | `0x00552580` | `"KBQuery_BeginLoading() failed because setup is not loaded"` (checked first) |
| `KBQuery_GetArticleHeaderCount`, `..GetArticleHeaderData`, `..GetTotalArticleCount` | `0x00551BC0`, `0x00551C00`, `0x00551D10` | `"<name>() failed because query is not loaded"` |
| `KBArticle_GetData` | `0x00551DD0` | `"KBArticle_GetData() failed because article is not loaded"` |
| `KBSystem_GetMOTD`, `KBSystem_GetServerStatus`, `KBSystem_GetServerNotice` | `0x00551FB0`, `0x00551FD0`, `0x00551FF0` | push `0x00BEA804`, `0x00BEA810`, `0x00BEA81C`: nothing in Wow.exe writes them, so always nil |

The loaded sides (XML nodes read through `0x00814730`, article fields, `"Article"/"hotIssue"`) are not
reimplemented: no data can reach them.

## Checked live

2026-12-09 (T-0623), headless gamescope against the local AzerothCore as Owcastbar: the help micro button opened
HelpFrame and KnowledgeBaseFrame (which showed the load failure) with no Lua error; a ticket typed into
HelpFrameOpenTicketEditBox and sent with HelpFrameOpenTicketSubmit reached the server (row in
`acore_characters.gm_ticket` with its text, map 1 and position), the server's SMSG_GMTICKET_GETTICKET answer showed
TicketStatusFrame, and DeleteGMTicket hid it again.
