# Gossip (GossipInfo.cpp)

The client's gossip state and what FrameXML's GossipFrame reads from it (T-0334). The packets are in
[`docs/protocol/gossip.md`](../protocol/gossip.md). openwow: `ui::GossipFrame` (`src/ui/src/gossip_frame.cpp`),
the Lua functions in `src/ui/src/gossip_api.cpp`, the text codes in `src/ui/src/quest_text.cpp`, the reach check
in `app::HudWorld::npcInteractionHolds`. Build 12340 addresses; symbols in `re/symbols/*.tsv`.

## State

| Global | What |
|---|---|
| `0x00C016F0` | the gossip NPC's guid |
| `0x00C016F8` | the menu id, sent back with the choice |
| `0x00C016FC` | the option count (GetNumGossipOptions) |
| `0x00C00BF0` | 32 options of 0x18: text +0, box text +4 (null when empty), id +8 (-1: empty row), coded +0xC, box money +0x10, icon +0x14 |
| `0x00BFC968` | 32 quests of 0x214: id +0 (0 ends the list), level +4, flags +8, repeatable +0xC, icon +0x10, title +0x14 |
| `0x00C00EF0` | the text (0x800), GetGossipText; it outlives the conversation |
| `0x00C00BE8` | 1 while the menu's NPC text is not cached: SelectGossipOption does nothing |
| `0x00BD07A8` | g_npcGuid, the "npc" unit token: the NPC whose window is open (any window, not only gossip) |
| `0x00BD0798` | that NPC's range squared, (combat reach + 4)^2, set with it (`0x0051FCE0`) |

## A menu arrives (`0x0058B1B0`)

SetGossipNpc(guid) (`0x0058A550`), clear the menu (`0x0058A7B0`: count 0, option ids -1, quest ids 0; the text
stays), read the menu, then show it (`0x0058AC30`):

1. Look the text id up in the npccache (`0x0067D0D0`). Id 0 is never looked up: the menu waits for good. Not cached:
   `0x00C00BE8 = 1` and a callback (`0x0058AAE0`) shows it when the text comes, or closes the gossip when the server
   has none.
2. Which sex: a unit's own (UNIT_FIELD_BYTES_0 byte 2 == 1: the female texts); a non-unit takes the female texts
   when the first male text is empty.
3. Which of the eight: the sum of the probabilities of the non-empty texts of that sex; r in [1, 2) from CRandom; the
   first text whose running sum reaches (2 - r) * sum (`g_defaultStepHeight` at `0x00A4040C` is the 2.0). None:
   "Missing gossip text!" and the gossip closes. AzerothCore's default text has probability 0: the sum is 0 and the
   first non-empty text wins.
4. The text's emotes play on the NPC (`0x007207C0`; pairs (emote +0xE0, delay +0x80) until emote 0) - **not done**.
5. QuestTextParser fills in its codes (below), then `0x00505930` garbles it for a language the player does not
   know - **not done**: texts are shown as they are (nearly all are language 0).
6. GOSSIP_SHOW (event 0x118).

## The events

Names from the event table `0x00C24EB0`: 0x118 GOSSIP_SHOW, 0x119 GOSSIP_CONFIRM, 0x11A GOSSIP_CONFIRM_CANCEL,
0x11B GOSSIP_ENTER_CODE, 0x11C GOSSIP_CLOSED.

**Closing fires GOSSIP_CLOSED twice.** SetGossipNpc(0) first releases the "npc" unit (`0x00518D50`) unless a quest
dialog holds it (`0x00C0D648`); the release (`0x00512E60`) clears g_npcGuid and closes the window that NPC belongs
to - the gossip, through SetGossipNpc(0) again, which fires GOSSIP_CLOSED - and then the outer call clears the same
state and fires it again. Observed in the original under the hook: `CloseGossip()` gives `GOSSIP_CLOSED
GOSSIP_CLOSED`. Paths that release g_npcGuid first fire it once: the reach check (observed: teleporting away gives one)
and another NPC's menu (the new NPC's 0x0051FCE0 releases the old one).

| Who closes | Path | GOSSIP_CLOSED |
|---|---|---|
| CloseGossip (`0x0058AA40`), SMSG_GOSSIP_COMPLETE (`0x0058A840`) | SetGossipNpc(0) | twice |
| the NPC lost its gossip flag (`0x0071A0B0`) | SetGossipNpc(0) | twice |
| no such text (npccache callback), "Missing gossip text!" | SetGossipNpc(0) | twice |
| out of reach, gone, no longer talkable (`0x0051FDE0`, per frame) | 0x00518D50 -> 0x00512E60 -> SetGossipNpc(0) | once |
| another NPC's menu | 0x0051FCE0 -> 0x00518D50 -> ... | once, then GOSSIP_SHOW |

Nothing goes to the server on any of these.

**The reach check** (`0x0051FDE0`, each frame while g_npcGuid is set and its range is above 0): the object is gone or
flagged 0x10000 at +0xBC; a creature no longer CanInteractAsNpc (`0x00729530`); a unit farther than the range.
Items never close; another player (a trade-like window) closes only when `0x00729B30` says so, at any distance (its
range is a huge constant); a game object asks `0x0071F8B0` / `0x0070BA30`. openwow checks creatures, and keeps
players and game objects open while they exist.

## Choosing (`0x0058AF10`)

SelectGossipOption(index, text, confirmed), refused while the text is pending, for an index past 32 or an empty row:

1. a box text and not `confirmed`: GOSSIP_CONFIRM(index, box text, box money), nothing sent (StaticPopup
   GOSSIP_CONFIRM calls back with confirmed);
2. coded and no text: GOSSIP_ENTER_CODE(index);
3. less money than the box money: game error 0x28 (not shown yet; logged);
4. CMSG_GOSSIP_SELECT_OPTION, clear the options, GOSSIP_CONFIRM_CANCEL. The window stays; the server answers with
   a new menu (GOSSIP_SHOW) or SMSG_GOSSIP_COMPLETE. Observed in the original: "What can I do at an inn?" gives
   `GOSSIP_CONFIRM_CANCEL GOSSIP_SHOW` and a menu without options.

The quests: SelectGossipAvailableQuest sends CMSG_QUESTGIVER_COMPLETE_QUEST (0x18A) for a quest with icon 0 and
CMSG_QUESTGIVER_QUERY_QUEST (0x186) for the rest; SelectGossipActiveQuest always 0x18A. The answers are the quest
dialogs (T-0335).

## The Lua functions

| Function | Address | Answer |
|---|---|---|
| GetGossipText | `0x0058A900` | the text buffer |
| GetNumGossipOptions | `0x0058A920` | the menu's count |
| GetNumGossipAvailableQuests / ActiveQuests | `0x0058A960` / `0x0058A9A0` | quests before the first id 0, by icon |
| GetGossipOptions | `0x0058A9E0` | text, icon name per non-empty row (an icon past the table: nil here; the client reads the next table as strings) |
| GetGossipAvailableQuests | `0x0058B3A0` | title, level, trivial, daily (flags 0x1000), repeatable: 1 or nil |
| GetGossipActiveQuests | `0x0058B490` | title, level, trivial, complete (the quest log, `0x005DEEB0`/`0x005E0EA0`/`0x005E10B0`: **nil until T-0335**) |
| SelectGossipOption | `0x0058B590` | index truncated; arg 2 the code, arg 3 confirmed |
| SelectGossipAvailableQuest / ActiveQuest | `0x0058B600` / `0x0058B670` | index rounded |
| CloseGossip | `0x0058AA40` | SetGossipNpc(0) |
| ForceGossip | `0x0058AB50` | boolean: the creature record's type flag 0x08000000 (`0x00715E10`) |

Trivial (`0x0058ABA0`): a level other than -1 with level + d < our level, d from `0x00A12FD0` by our level / 5
(4, 4, 5, 5, 6, 6, 7, 7, then 8). Usage errors: "Usage: SelectGossipOption(index)" and the like.

## Text codes (QuestTextParser `0x00579590`, `0x00578F20`)

Each `$`, any digits after it, then a letter, for the subject (the active player in gossip):

| Code | Text |
|---|---|
| `$N` `$n` | the name |
| `$C` / `$c`, `$R` / `$r` | the class / race in the player's sex; lower case for the small letter |
| `$B` `$b` | a new line |
| `$Gmale:female;` | the part for the sex (male for 0, the other otherwise); a third part `a:b:Xc;` chooses by class or race (X = C/R) - openwow takes the middle part |
| `$Tmale:female;` | the PvP rank title PVP_RANK_<rank>_<sex> if there is one, else as $G; openwow skips the rank lookup |
| `$A` `$D` `$E` `$K` `$W` | spell and duration numbers (digits before the letter) - **not done**: openwow treats them as unknown |
| anything else | `$`, and the letter stays as text (the digits are dropped) |

`$G` without its `:` or `;` drops the letter and one character more; `$T` drops only the letter. The result is cut
at 3000 bytes, the gossip text at 0x800.

## Checked against the original

`.re-cache/T-0334/oracle-*.lua` run with `tools/orig-lua.sh` (Owcastbar at Innkeeper Farley, `TargetUnit` +
`InteractUnit("target")`), and the same dump in openwow with `--interact-after` (docs/TESTING.md): the same
GOSSIP_SHOW, text, options and icons, buttons; the same `GOSSIP_CONFIRM_CANCEL GOSSIP_SHOW` and second text after
choosing option 2; one GOSSIP_CLOSED on teleporting away in both. `CloseGossip()`'s two GOSSIP_CLOSED were seen in the
original and are in the unit tests (`tests/ui_gossip_test.cpp`).

## Not done yet

The NPC's emotes; the language garbling; the codes `$A $D $E $K $W`; the money error 0x28's text; the gossip portrait
(SetPortraitTexture); a player's and a game object's reach rules; quest completeness in GetGossipActiveQuests (T-0335);
SMSG_GOSSIP_POI on the world map.
