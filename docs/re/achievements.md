# Achievements (AchievementInfo.cpp)

The client's achievement state, its packets and the Lua functions the achievement UI (`Blizzard_AchievementUI`,
load-on-demand) and FrameXML call. All addresses are Wow.exe 3.3.5a (12340). T-0618.

## Data

**DBC tables** (the client's compact records; the files carry the 16 locale strings + flags of each string column,
the loader keeps the client locale's pointer):

| Table | Globals (count, max id, min id, rows, by id) | Record |
|---|---|---|
| Achievement.dbc | `0x00AD3064`, `0x00AD3068`, `0x00AD306C`, `0x00AD3078`, `0x00AD307C` | 0x38: id, faction (-1 both, 0 Horde, 1 Alliance), map, previous (+0xC), name (+0x10), description (+0x14), category (+0x18), points (+0x1C), order (+0x20), flags (+0x24), icon (SpellIcon id, +0x28), reward text (+0x2C), required criteria count (+0x30), shares criteria of (+0x34) |
| Achievement_Category.dbc | `0x00AD30AC`, `0x00AD30B0`, `0x00AD30B4`, `0x00AD30C0`, `0x00AD30C4` | 0x10: id, parent (-1 top), name, order |
| Achievement_Criteria.dbc | `0x00AD3088`, `0x00AD308C`, `0x00AD3090`, `0x00AD309C`, `0x00AD30A0` | 0x3C: id, achievement (+4), type (+8), asset (+0xC), quantity (+0x10), start event/asset, fail event/asset, description (+0x24), flags (+0x28), timer start event/asset, timer time (+0x34), order |

File columns: Achievement 0 id, 1 faction, 2 map, 3 previous, 4-20 name, 21-37 description, 38 category, 39 points,
40 order, 41 flags, 42 icon, 43-59 reward, 60 required count, 61 shares criteria. Category 0 id, 1 parent, 2-18 name,
19 order. Criteria 0-8 as above, 9-25 description, 26 flags, 27-29 timer, 30 order.

Category 1 is Statistics; category 81 (0x51) is Feats of Strength. Achievement flags the client tests: 0x1
statistic, 0x2 hidden (never shown), 0x4 no earned visual, 0x8 sum the criteria, 0x10 show the largest criterion,
0x20 count the completed criteria (against the required count +0x30), 0x40 per-day average, 0x80 progress bar, 0x400
the largest criterion only when unique, 0x800 hidden until earned. Criteria flags: 0x1 progress bar, 0x2 hidden, 0x10
the value is a packed date, 0x20 the value is money.

**Per achievement, its criteria** (`0x005B6DF0`, at world entry): a hash by achievement id (`0x00C207C0`, node +0x18 =
the record, +0x24 = the criteria list) gets every Achievement_Criteria row whose achievement exists and whose type is
below 0x7C, in **file order**. An achievement that shares criteria (+0x34) reads the list of the one it names.
`GlyphMap_Find` (mis-named, it is the hash's find) is this lookup.

**The lists** (TSList, each node's id at +8):

| List | Global | Node |
|---|---|---|
| criteria progress | `0x00ACFDA0` | 0x50: id +8, counter u64 +0x10, flags +0x18, date +0x1C (8 ints), player guid +0x40, now - first time +0x48, now - second time +0x4C |
| latest updated statistics | `0x00ACFDAC` | copies of progress nodes |
| completed achievements | `0x00ACFDB8` | 0x2C: id +8, date +0xC (8 ints) |
| comparison progress / latest / completed | `0x00ACFDC4`, `0x00ACFDD0`, `0x00ACFDDC` | as the player's |
| tracked | `0x00ACFDE8` | id +8 |

A date is 8 ints: minute, hour, weekday, day (0-based), month (0-based), year (since 2000), two zeros; -1 is unset
(`0x0076C190`). The wire's packed time (`0x0076CB60` -> `0x0076C970`): minute bits 0-5, hour 6-10, weekday 11-13,
day 14-19, month 20-23, year 24-28; an all-ones field is -1.

**Completed list order** (`0x005B28D0`): newest first. A new entry goes before the first entry whose date is earlier
(`0x0076C7B0`: year, month, day, weekday, hour, minute, skipping a field either side has -1); among equal dates
(`0x0076C890`, -1 matches anything), before the first entry whose achievement's order (+0x20) is below its own. An
existing entry only takes the new date. The comparison list (`0x005B2AB0`) is the same.

**Progress** (`0x005B2520`): the node is created (unordered for our purposes) or updated in place; flags bit 0
deletes it instead. When the criterion belongs to a statistic (`0x005B0DE0`: its achievement's category is 1 or under
1), a copy goes to the head of the latest-statistics list; of the next five old entries the first with the same
criterion or the same achievement is deleted, and if none matched the sixth old entry is.

## Packets (`0x005B6DF0` registers, `0x005B4F00` unregisters and clears at world leave)

- **SMSG_ACHIEVEMENT_EARNED 0x468** (`0x005B3020`): packed guid, u32 achievement, packed time, u32. For the active
  player the achievement goes into the completed list. If the achievement exists and the last u32 is 0: unless
  flag 0x4, an effect object on that unit (`0x006F9D70`/`0x006F9260` kind 0xB, not modelled); for the active
  player, RemoveTrackedAchievement (`0x005B24D0`) and **ACHIEVEMENT_EARNED** (0x258, "%d" id).
- **SMSG_CRITERIA_UPDATE 0x46A** (`0x005B3160`): sets `g_canShowAchievementUI` (`0x00C1F454`). u32 criterion, packed
  guid counter, packed guid player, u32 flags, packed time, u32 elapsed, u32 second time. Stores progress, fires
  **CRITERIA_UPDATE** (0x259). A timed criterion (+0x34) fires **TRACKED_ACHIEVEMENT_UPDATE** (0x269,
  "%d%d%d%d": achievement, criterion, elapsed, timer time); otherwise each tracked achievement that is the
  criterion's achievement, or shares its criteria, fires TRACKED_ACHIEVEMENT_UPDATE ("%d" tracked id).
- **SMSG_ALL_ACHIEVEMENT_DATA 0x47D** (`0x005B32F0`): sets `g_canShowAchievementUI`. Achievements: u32 id, packed
  time, until an id below 0. Criteria: u32 id (below 0 ends), then as in 0x46A; each timed one fires
  TRACKED_ACHIEVEMENT_UPDATE "%d%d%d%d". Then **CRITERIA_UPDATE** and **RECEIVED_ACHIEVEMENT_LIST** (0x25A). Nothing
  is cleared first.
- **SMSG_RESPOND_INSPECT_ACHIEVEMENTS 0x46C** (`0x005B34A0`): packed guid, then the 0x47D body; kept only when the
  guid is the comparison unit (`0x005B2AB0`, `0x005B2CB0`). Fires **INSPECT_ACHIEVEMENT_READY** (0x26B).
- **SMSG_CRITERIA_DELETED 0x49E** (`0x005B36F0`): u32; deletes the progress node, fires CRITERIA_UPDATE.
- **SMSG_ACHIEVEMENT_DELETED 0x49F** (`0x005B3610`): u32; deletes the completed node, fires ACHIEVEMENT_EARNED with
  that id (event 600 = 0x258).
- 0x501 (`0x005B5190`) is the completed-quests reply (`GetQuestsCompleted`), not part of this.

`g_canShowAchievementUI` is cleared at world entry (`0x005B6DF0`); the comparison unit `0x00C1F458` too.

**Tracked achievements** persist in the per-character cvar `trackedAchievements` (registered by `0x0051D9B0`,
flags 0x120): loaded at login by `0x005B3840` (each token through `0x005B23E0`), saved by `0x005B1FA0` from
`CGGameUI_Shutdown`. Add (`0x005B23E0`): already tracked or not, fires TRACKED_ACHIEVEMENT_UPDATE "%d" id; refuses
(returns 0, nothing fired) when 10 are tracked. New ones go to the tail. Remove (`0x005B24D0`): every node with that
id; one event ("%d" id) when any.

## Lua (table `0x00ACFC70`)

Every id argument goes through `Math_TruncateToInt` (truncation).

- `CanShowAchievementUI` `0x005B0CE0`: `g_canShowAchievementUI`.
- `GetCategoryList` `0x005B1390`: a table of the category ids, file order, except Statistics (1) and anything under
  it. `GetStatisticsCategoryList` `0x005B14B0`: those whose parent chain reaches 1 (not 1 itself).
- `GetCategoryInfo(id)` `0x005B15C0`: name, parent (-1 when the parent is 1), 0.
- `GetCategoryNumAchievements(id[, includeAll])` `0x005B38E0`: total, completed. -1 is every non-statistic, -2 every
  statistic. Walks Achievement.dbc in file order; skips hidden (0x2) and the other faction's (unless the comparison
  unit has it); counts Feats of Strength and 0x800 ones only when earned by either. A chain (previous = the last
  counted uncompleted) counts once unless includeAll. Feats of Strength: total = completed + the comparison's.
- `GetComparisonCategoryNumAchievements(id)` `0x005B3B30`: the comparison's completed in that category (an entry
  with a completed successor only with -1/-2).
- `GetAchievementInfo(id)` / `(category, index)` `0x005B3FC0`: id, name, points, completed, month, day, year,
  description, flags, icon, reward text (11), nothing for a hidden one or an unearned 0x800 one. Strings through
  `QuestTextParser_Parse` (`$` codes). By index: completed by both, by the player only, by the comparison only (each
  in list order), then the rest of Achievement.dbc in file order, the same filters as the count; nothing past the end
  and nothing for unearned Feats of Strength.
- `GetAchievementNumRewards` `0x005B1970`: 1 (nil for hidden). `GetAchievementReward(id, i)` `0x005B1A00`: points.
- `GetAchievementNumCriteria` `0x005B5530`, `GetAchievementCriteriaInfo(id, i)` / `(criteriaId)` `0x005B58B0`:
  description, type, completed, quantity, required, character name, flags, asset, quantity string, criteria id. The
  quantity string is `0x005B0EA0` (below). Hidden criteria count only for achievements with flags 0xB0.
- `GetAchievementCategory` `0x005B18E0`, `GetPreviousAchievement` `0x005B1690`, `GetNextAchievement` `0x005B3EF0`
  (the first row whose previous is it; completed as a second value only when true).
- `GetAchievementLink` `0x005B6110` -> `0x0061BFF0`:
  `|cffffff00|Hachievement:%d:%016I64X:%d:%d:%d:%d:%u:%u:%u:%u|h[%s]|h|r`: id, the active player's guid, completed,
  month+1, day+1, year (unset date: 0, 0, -1), four criteria bit masks (bit n = the n-th visible criterion is done;
  all 0xFFFFFFFF when completed and the required count is 0).
- `GetNumCompletedAchievements` `0x005B3CA0`: total, completed (non-statistics; Feats of Strength not counted).
- `GetLatestCompletedAchievements` `0x005B1C20`: up to 5 completed non-statistics, newest first.
- `GetLatestUpdatedStats` `0x005B1C90`: up to 5 criterion ids from the latest-statistics list.
- `GetTotalAchievementPoints` `0x005B1DC0`, `GetComparisonAchievementPoints` `0x005B1E40`.
- `GetAchievementInfoFromCriteria` `0x005B1720`: id, name, points, description, flags, icon, reward (7).
- `GetStatistic(id)` `0x005B5620`, `GetComparisonStatistic` `0x005B5E70`: the formatted value.
- `SetAchievementComparisonUnit(unit)` `0x005B1AB0`: stores the guid, sends CMSG_QUERY_INSPECT_ACHIEVEMENTS (0x46B,
  packed guid), returns 1. `ClearAchievementComparisonUnit` `0x005B4760` frees the comparison lists (`0x005B2FB0`)
  but keeps the guid. `GetAchievementComparisonInfo(id)` `0x005B4770`: completed, month, day, year, faction... (5:
  true, month+1, day+1, year, the record's flags).
- Tracking: `GetTrackedAchievements` `0x005B2040`, `AddTrackedAchievement` `0x005B4870`, `RemoveTrackedAchievement`
  `0x005B48D0`, `IsTrackedAchievement` `0x005B2090`, `GetNumTrackedAchievements` `0x005B2120`.
- `HasCompletedAnyAchievement` `0x005B1EC0`.

**The quantity string** (`0x005B0EA0`), from the achievement flags A and criteria flags C:
A&0x8 sum (A&0x40 and a progress node: divided by whole days since its +0x4C, "%0.2f" when non-zero); A&0x10 the
largest ("%I64d (%s)" with that criterion's description for a statistic); A&0x20 the completed count; otherwise the
criterion's counter, capped at its quantity for a non-statistic, per-day under A&0x40, as a date ("%02d/%02d/%d") or
money when C has 0x10/0x20. Zero is "0" ("--" for a statistic). Money: `0x007E7E10` (the *_AMOUNT_TEXTURE globals)
or, with the `colorblindMode` cvar, `0x007E7EE0` ("%d%s" with *_AMOUNT_SYMBOL, joined by a space). C&0x1 appends
" / " and the required amount.

## Live comparison (T-0618, 2026-12-09)

Owcastbar (9 achievements, 90 points), the same Lua in both clients (ours: a `--script` run with `ui()`, the original:
`tools/orig-lua.sh -f`): for every category of GetCategoryList and GetStatisticsCategoryList, and -1 and -2,
`GetCategoryNumAchievements(c)` and `(c, true)`, every `GetAchievementInfo(c, i)` until nil, and for each of those
`GetAchievementNumCriteria`, every `GetAchievementCriteriaInfo(id, k)` and `GetStatistic(id)`; then
`GetLatestUpdatedStats()`. 3042 lines, no difference. Y opens AchievementFrame (Summary: 9/1058, General 6/54,
Professions 3/75) and closes it again. AddTrackedAchievement(1017) and (556), a logout and a new run:
GetTrackedAchievements() is 1017, 556 and the cvar holds `v\x01#-z#(~`.

Not modelled: the earned effect on the unit (`0x006F9D70`), and the tooltip of an achievement link
(`GameTooltip:SetHyperlink`).
