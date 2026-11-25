# Quests (QuestFrame.cpp, QuestLog.cpp)

The client's quest dialog and quest log and what FrameXML's QuestFrame, QuestLogFrame and WatchFrame read from them
(T-0335). The packets are in [`docs/protocol/quests.md`](../protocol/quests.md). openwow: `ui::QuestFrame`
(`src/ui/src/quest_frame.cpp`, Lua in `quest_api.cpp`), `ui::QuestLog` (`quest_log.cpp`, Lua in
`quest_log_api.cpp`), the packets in `net/quest.hpp` and `client/src/quest.cpp`. Build 12340 addresses; symbols in
`re/symbols/*.tsv`, decompiles of this work in `.re-cache/T-0335/` (local).

## The dialog

### State

| Global | What |
|---|---|
| `0x00C0D648` | the giver (the "questnpc" unit token); `0x00C0D650` the informer (a player who shared it) |
| `0x00C0D658` | the dialog: 0 greeting, 1 detail, 2 progress, 3 reward |
| `0x00C0D65C` | the quest |
| `0x00C0D660` | progress: the four "completable" words of REQUEST_ITEMS all non-zero |
| `0x00C0D664` | progress: close on cancel; detail: activate accept; reward: enable next |
| `0x00C0D668` | the details' second byte, sent back with the accept |
| `0x00C0D66C` | the reward item chosen, for "Received item" |
| `0x00C0D670` / `0x00C0D6A4` | the money it gives / takes (GetRewardMoney / GetQuestMoneyToGet) |
| `0x00C0D674` | the experience, 0 at the level cap (PLAYER_FIELD_MAX_LEVEL) |
| `0x00C0D678 .. 0x00C0D698` | honor (GetRewardHonor shows a tenth), its multiplier, spell, spell cast, title, talents, arena points, reputation mask |
| `0x00C0D69C` / `0x00C0D6A0` | the greeting's available / active counts; rows of 0x214 at `0x00C05AE8` / `0x00C01868` (id, level, flags, title +0xC, hand-in +0x20C, repeatable +0x210) |
| `0x00C0D6AC` | a button sent something: the next pick waits for the next packet |
| `0x00C0D6B0` / `0x00C0D6B4` | suggested players, quest flags (daily 0x1000, weekly 0x8000, PvP 0x2000, auto-accept 0x80000) |
| `0x00C0D448`, `0x00C0CC48`, `0x00C0C090`, `0x00C0B4D8`, `0x00C0A920`, `0x00C09D68` | title (0x200), greeting (0x800), details, objectives, progress, reward texts (3000) |
| `0x00C01740` | six rows of 0x24: reward (item, display, count), choice (...), required (...) |

### The packets

- **QUEST_LIST** (`0x006D0240`): opens a greeting (`0x0058C5A0`, which clears every list and text first,
  `0x0058B720`), adds each quest (icon 3 or 4: active `0x0058BA00`, else available `0x0058B990` with hand-in = icon 0),
  plays the giver's emote and fires QUEST_GREETING (0x11D).
- **DETAILS** (`0x006D0460`): a player giver while a dialog is open is answered "busy" (MSG_QUEST_PUSH_RESULT 4) and
  nothing else happens; otherwise opens a detail, fills the objectives (`0x0058C720`) and the rewards (`0x0058DD50`):
  QUEST_DETAIL (0x11E).
- **REQUEST_ITEMS** (`0x006D08F0` -> `0x0058BA80`): the required rows, the money, completable: QUEST_PROGRESS (0x11F).
- **OFFER_REWARD** (`0x006D0AB0` -> `0x0058DD50`): QUEST_COMPLETE (0x120).
- **QUEST_COMPLETE** (`0x006D1110`, callback `0x006D0E10` once the quest is cached): "%s completed." (0x93), the
  experience (0xA1), the money (0xA4, Money_Text with ", "), honor/talent/arena chat lines, "Received item" for the
  record's reward items and the chosen one (0xA2, 0xA3 for more than one), then CloseQuest - kept open when the quest
  has a next one in its chain (the server sends its details).
- **INVALID** (`0x006CD7C0`): a game error by reason (`net::questInvalidError`), CloseQuest. **FAILED** (`0x006CDA70`):
  the error for the reason once the quest is cached, CloseQuest now.

`0x0058C5A0` takes only an item, unit or game object (type mask 0x2A) as giver, parses the text with
QuestTextParser (an empty one becomes " "), and makes the giver the "npc" unit (`0x0051FCE0`): that releases the
old one first, which closes an open gossip (one GOSSIP_CLOSED, before the quest event). A gossip that takes the unit
later closes the dialog the same way (`0x00512E60` -> CloseQuest(0, 0, 1)), as does leaving its reach.

CloseQuest (`0x0058CA70`): clears the giver, releases the "npc" unit unless a gossip holds it, QUEST_FINISHED (0x121).

### The buttons

| Lua | Address | What |
|---|---|---|
| SelectAvailableQuest / SelectActiveQuest | `0x0058CC20` / `0x0058CCB0` | index (rounded) **<= count** (one past the list sends quest 0); hand-in rows and active ones send COMPLETE_QUEST, the rest QUERY_QUEST |
| AcceptQuest | `0x0058CD20` | detail only: ACCEPT_QUEST to the informer (else the giver) with the byte, then CloseQuest's body |
| DeclineQuest | `0x0058CE00` | a gossip NPC: GOSSIP_HELLO; a player, an item or close-on-cancel: CloseQuest(0, quest, 1); a game object: use it again; else QUESTGIVER_HELLO |
| CompleteQuest | `0x0058CF40` | progress only: REQUEST_REWARD |
| GetQuestReward([choice]) | `0x0058CFA0` | reward only; with choices the choice must be one of them (else the Lua error); CHOOSE_REWARD with choice >= 1 or 0 |
| QuestChooseRewardError | `0x0058C3A0` | game error 0xA5 (UI_ERROR_MESSAGE) |

The counts: GetNumQuestRewards and GetNumQuestChoices count rows to the first empty item, GetNumQuestItems to the
first empty **display id**. GetQuestItemInfo / GetQuestItemLink take "reward", "choice" or "required" (case
ignored, `0x0076E780`).

### A reputation change's event order (T-0498)

In `NetClient_HandleSetFactionStanding` (`0x005D20A0`) each entry formats its reputation line with
`FUN_0050B8C0` and its rank line with `FUN_0050BA10`; after the entries come `FUN_005D1880` (visible list),
`QuestLog_Rebuild(0)`, the reaction change (`0x0071F8F0`), the rank-up effect, `Tutorial_Trigger(0xf)` and,
**last**, `FrameScript_SignalEvent(0x16A, 0)` — the `UPDATE_FACTION` event. So in one frame the two chat lines
appear before `UPDATE_FACTION`. openwow used to read its lazy rebuild's flag before the standing lines were
drained, firing the event a frame late; `HudWorld::syncReputation()` now runs explicitly at the start of
`GameUi::fireWorldEvents`, and `app::orderFactionEvents` puts the flag's event after the chat lines.

## The quest log

### State

| Global | What |
|---|---|
| `0x00C237B0` | up to 50 rows of 0x10: id (a quest, or a header's zoneOrSort), the quest's slot, header, failed |
| `0x00C23AD0` / `0x00C23AE4` | the rows / the rows shown (not under a collapsed header) |
| `0x00C23618` | the headers (count `0x00C23AD4`), sorted by name |
| `0x00BD0A34` | the collapse cvar (+0x30): a **set** bit is an **expanded** header |
| `0x00C23AD8` / `0x00C23ADC` | the selection / the quest to abandon (quest ids) |
| `0x00C23680` | up to 25 watches of 0xC (quest, expiry time, distance), count `0x00C23AE0` |
| `0x00C23AF4` | slots whose record the cache did not have at the last build |

### Building it (`0x005E6940`)

Waits while any record is out (`0x00C23AF4`; the last answer, `0x005DE8F0`, rebuilds). Each of the 25 slots
(PLAYER_QUEST_LOG_x_1 .. x_5: id, state (1 complete, 2 failed), four u16 counts, timer) with a cached quest becomes a
row, its zone or sort a header row the first time. A timer that ran out marks the row failed unless the quest is
complete (`0x005E57E0`). The headers are sorted by name (`0x005DFDC0`: AreaTable for a positive id, QuestSort for a
negative one, 0 first, the client's case-folding compare `0x0076EC80`); a header keeps its collapse bit, a new one
is expanded. The rows are sorted (`0x005E08F0`): quests under collapsed headers last, then by header, the header
first, then by level (-1 is the player's) and title. Watches of quests no longer in the log go. QUEST_LOG_UPDATE
(0x125) is deferred and deduplicated per frame (`0x006143F0`). Not done: the POI query (CMSG 0x1E3) for quests the
map has no POI for, the daily reset query, restoring the watches from the trackedQuests cvar (`0x005E65B0`).

### The slot watcher (`0x006DF370`)

Registered on each slot's id field: a change rebuilds, and a new quest in a slot (or a failed one taken again) shows
"Quest accepted: %s" (0x92) and fires QUEST_ACCEPTED(log index); a quest with flag 0x10000 that is complete is
handed in at once (COMPLETE_QUEST with the player's own guid). The whole quest-log range also has the unit watcher's
UNIT_QUEST_LOG_CHANGED (`0x0060C280`, from `0x00614190`), so a count change fires that, not QUEST_LOG_UPDATE.

### Complete (`0x005E0EA0`)

Not failed (state 2 or the row's flag); quests with flags 0x6 (exploration, events) need the state's complete bit;
the reputation objectives, the money it needs, each creature/object count (u16 counts) against its need, each item
against the bags (`0x00754D00` with 8: also the bank), the players slain against count 0. With `strict`, a quest
with nothing to do is not complete. `0x005E10B0` is the other half of "complete" in the givers' lists: nothing to do
but come back. T-0497: the standings kept since T-0466 answer both slots - the first needs
`required <= standing`, the second the reverse (`standing <= required`); a faction with no row cannot complete.

### Objectives (`0x005E1460`, GetQuestLogLeaderBoard)

The end text first ("event", finished by the state's bit), then each creature or object (the objective text if the
record has one, else the cached name: QUEST_MONSTERS_KILLED / QUEST_OBJECTS_FOUND "%s: %d/%d"), each item
(QUEST_ITEMS_NEEDED; an item that is the quest's own source item with a count under 2 is skipped), the source items
while not complete (QUEST_INTERMEDIATE_ITEMS_NEEDED), the players slain, the reputation, and for a complete quest
without any of these the objectives text ("log"). T-0497: the reputation objective is `QUEST_FACTION_NEEDED`
(type "reputation") with the faction name, its current rank label and the required rank label
(`FACTION_STANDING_LABEL%d`, 0x005E1460's ladder in `ReputationState::rankForStanding`), which the Lua layer
resolves through GlobalStrings. A name the cache does not have yet is " " and its answer fires
QUEST_LOG_UPDATE. GetNumQuestLeaderBoards (`0x005E1300`) counts the same; with none it is 1 for a complete quest.
Items too (T-0473): GetQuestLogLeaderBoard (`0x005E5F60`) passes the item cache the callback `0x005DEA40`, which fires
QUEST_LOG_UPDATE (event 0x125) when the record arrives, so " : 0/8" becomes "Tough Wolf Meat: 0/8" by itself (the
original shows " : 0/8" too while the item is not cached).

### The experience reward (`0x005E49B0`, GetQuestLogRewardXP; T-0473)

Only below the player's maximum level (PLAYER_FIELD_MAX_LEVEL): `0x005E0420` reads QuestXP.dbc's row for the quest's
level (+0x08; -1 is the player's), column RewardXPDifficulty (+0x30, record +4 + 4 x column), times
clamp((questLevel - playerLevel) x 2 + 20, 1, 10) tenths, rounded to 5 (up to 100), 10 (500), 25 (1000) or 50. Then
x3 for each of the five party members within 100 yards (squared distance under 10000, `0x00AD1238`) linked by
Refer-a-Friend (`0x006D7590`, player +0xD0 +0x124 bit 6) whose level and the player's are within the quest's
range, while the player is under 60 (not done: no party list yet, T-0467), and times the quest experience rate
`0x007246A0`: 1 + (base points + 1) / 100 for each Spell.dbc effect of type 291 among the player's auras
(GameWorld::questXpRate). Owcastbar (10): 5545 (level 9, 5) 775, 33 (2, 5) 70, 18 (4, 6) 360, as the original.

### Reward reputations (`0x005DF8A0`, ProcessQuestLogRewardFactions; T-0473, T-0481)

Copies the selection's five reward factions (+0x28A4), value ids (+0x28B8) and overrides (+0x28CC) and a mask
(+0x28E0, the field AzerothCore's quest query sends as 0 after the arena points) into `0x0058BB60`/`0x0058BB90`,
then QuestFrame_SetReputationRows (`0x0058D050`) builds up to ten rows (ids 0x00C01840, amounts 0x00C01818, count
0x00C0173C). The NPC dialog's rewards (`0x0058DD50`) rebuild the same rows from the details/offer packet, so
GetQuestLogRewardFactionInfo reads whichever came last (openwow: `QuestFrame::setReputationRows`).

- Per reward with a Faction.dbc row: QuestFactionReward.dbc row 1 for a positive value id, 2 for a negative one,
  column |value id| (under 10). An amount of 0 adds nothing (an override does not help); else the override, or
  amount x 100. Mask bit i (`0x00ACF160`: 1, 2, 4, 8, 16) makes reward i a row without spillover.
- `0x0058C790` (faction, amount, capUp, capDown, from, noSpill): the standing now is `0x005D05B0` (the reputation
  index's base + server standing, in whole points; 0 without an index). A cap is a rank index into `0x00A2D2FC`
  (-42000, -6000, -3000, 0, 3000, 9000, 21000, 42000, 43000, 0, 0) **x 100**: up, rank capUp + 1's floor x 100 - 100;
  down, rank capDown's floor x 100. These are compared with the whole-point standing, so in practice only a huge
  standing is capped. Reaching or passing the cap clamps to it, starting past it gives no row; a row is added when
  the result differs from now and fewer than ten exist. It keeps the **uncapped** amount.
- Then, unless noSpill: the parent (row +0x48, not `from`) gets round(amount x row +0x50) with cap row +0x58; then
  each child (the 0x00C2349C list `0x005D2BC0` fills: rows with a reputation index and a parent, appended last row
  first and read backwards, so row order) except `from` gets round(amount x child +0x4C) with cap child +0x54.
  Rounding is the x87 FISTP's (to nearest even).
- GetNumQuestLogRewardFactions (`0x005DF910`) gives the count; GetQuestLogRewardFactionInfo (`0x005DF940`) rounds
  (n - 1) and reads rows 1..10 (zeroed past the count), else 0, 0.

Owcastbar (human mage) on quests 18 and 33 (Stormwind, value id 5): 72:25000, 469:6250, 47:6250, 54:6250, 69:6250,
930:6250; 5545: none. Identical in the original and in openwow (T-0481). 3.3.5's FrameXML only calls
ProcessQuestLogRewardFactions (QuestInfo_DoReputations has no caller): the rows are for addons.

### Progress (`0x006D8030`)

ADD_KILL: the objective's own text if it has one (ERR_QUEST_ADD_FOUND_SII), else the creature's (ADD_KILL_SII) or
object's name - nothing while the name is not cached - then QUEST_WATCH_UPDATE(log index). These are game errors of
kind 1: UI_INFO_MESSAGE. COMPLETE: the end text (OBJECTIVE_COMPLETE_S) or UNKNOWN_COMPLETE; FAILEDTIMER marks the row
failed (`0x005E5840`), and both failures show ERR_QUEST_FAILED_S. Nothing for a failed quest.

### An item push's objective (`0x006D7DE0` -> `0x006D7C30`)

The packet handler's case 0x166 calls this after `GameUI_ItemPushResult`: for the active player only, it walks the
25 log slots from `+0x28` at stride `0x14`, skips `QuestLog_IsQuestFailed` (`0x005DEE60`) and asks the questcache
(`0x0067DE90`, answer callback `0x006D7D70`). A record's six required items at `+0x1C44` and counts at `+0x1C5C`
are compared with the packet's entry; `countInInventory - count < required` gives game error 0x109
(ERR_QUEST_ADD_ITEM_SII, "%s: %d/%d", kind 2 UI_ERROR_MESSAGE), QUEST_WATCH_UPDATE(`QuestLog_IndexOf + 1`), and,
for QuestFlags 0x10000 with `QuestLog_IsComplete` true, CMSG_QUESTGIVER_COMPLETE_QUEST from the active player's
guid. It returns at the first matching quest. openwow: `ui::questItemPushUpdate` and `GameUi::fireWorldEvents`;
the item name uses the query's single name (the plural lookup `0x00817D10` has no equivalent).

## Checked live (2026-11-09, debug build, AzerothCore, Owcastbar)

Deputy Willem's gossip lists "A Threat Within"; picking it closes the gossip and shows QUEST_DETAIL; AcceptQuest
gives QUEST_FINISHED, UNIT_QUEST_LOG_CHANGED, QUEST_ACCEPTED(2), "Quest accepted: A Threat Within" and the log with
its Northshire Valley header. Handing it in at Marshal McBride: QUEST_COMPLETE, then "A Threat Within completed.",
"Experience gained: 40." and Kobold Camp Cleanup's details (the chain). A kill at the kobold camp: "Kobold Vermin
slain: 1/10" as UI_INFO_MESSAGE, QUEST_WATCH_UPDATE, the WatchFrame tracker counting. Brotherhood of Thieves at
Deputy Willem: QUEST_PROGRESS, CompleteQuest, five choices, GetQuestReward(2) -> "Received item: [Militia Hammer]",
and the log empty as the server's. Recipe: docs/TESTING.md "Quests (T-0335)".

**Not compared with the original client yet** (no oracle run for this task): the event order within a frame differs
where openwow pumps by kind (the unit events before the quest packets' events, the game-error chat lines after).
