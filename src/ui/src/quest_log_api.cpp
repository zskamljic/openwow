/// @file quest_log_api.cpp
/// The quest log's functions QuestLogFrame and WatchFrame call (T-0335; 0x005DF010 .. 0x005E6DE0), over
/// FrameScript::Environment::questLog (quest_log.hpp). docs/re/quests.md "The quest log".

#include "lua_helpers.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace ow::ui {

namespace {

using lua::owner;
namespace uf = net::uf;

QuestLog& logOf(lua_State* L) { return owner(L).environment().questLog; }

/// The quest of the row given by an optional index argument, else the selection (the functions that take one).
std::uint32_t questArg(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return logOf(L).selection();
    }
    return logOf(L).questAt(lua::slotArg(L, 1, "Usage: GetQuestLogSelection(index)"));
}

const net::QuestRecord* recordOf(lua_State* L, std::uint32_t quest) {
    GameWorld* world = lua::worldOf(L);
    return world != nullptr && quest != 0 ? logOf(L).record(*world, quest) : nullptr;
}

std::int32_t playerLevel(const GameWorld& world) {
    const auto* self = world.objects().find(world.player());
    return self != nullptr ? static_cast<std::int32_t>(self->u32(uf::UNIT_FIELD_LEVEL)) : 0;
}

// GetNumQuestLogEntries() (0x005DF010): the shown rows and the quests.
int getNumQuestLogEntries(lua_State* L) {
    const auto& log = logOf(L);
    lua_pushnumber(L, static_cast<double>(log.shown()));
    lua_pushnumber(L, static_cast<double>(std::ranges::count(log.entries(), false, &QuestLog::Entry::header)));
    return 2;
}

// GetQuestLogTitle(index) (0x005E5CC0): title, level, tag, suggestedGroup, isHeader, isCollapsed, isComplete (1, or
// -1 failed), isDaily, questID. The tenth value (displayQuestID) comes only with that cvar on.
int getQuestLogTitle(lua_State* L) {
    const int index = lua::truncatedSlotArg(L, 1, "Usage: GetQuestLogTitle(index)");
    GameWorld* world = lua::worldOf(L);
    auto& log = logOf(L);
    const auto& entries = log.entries();
    const bool valid = index >= 0 && std::cmp_less(index, entries.size());
    const bool header = valid && entries[static_cast<std::size_t>(index)].header;
    const std::uint32_t quest = log.questAt(index);
    const auto* q = recordOf(L, quest);
    // title
    if (valid && world != nullptr && header) {
        lua::pushString(L, QuestLog::headerTitle(*world, entries[static_cast<std::size_t>(index)].id));
    } else if (valid && world != nullptr && q != nullptr) {
        lua::pushString(L, q->title);
    } else {
        lua_pushnil(L);
    }
    // level (0x005E0D20: -1 is the player's)
    std::int32_t level = q != nullptr ? q->level : 0;
    if (level == -1) {
        level = playerLevel(*world);
    }
    lua_pushnumber(L, level);
    // tag: QuestInfo.dbc's name
    const db::Database* db = world != nullptr ? world->database() : nullptr;
    const auto infos =
        q != nullptr && db != nullptr ? db->table<db::schema::QuestInfo>() : std::unexpected(std::string());
    const auto info = infos ? infos->get().find(q->type) : std::nullopt;
    if (info) {
        lua::pushString(L, info->getLocString(db::schema::QuestInfo::kInfoName));
    } else {
        lua_pushnil(L);
    }
    lua_pushnumber(L, q != nullptr ? q->suggestedPlayers : 0);
    if (header) {
        lua_pushnumber(L, 1);
        lua::pushFlag(L, log.collapsed(log.headerIndex(*world, index)));
    } else {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    if (world != nullptr && world->objects().find(world->player()) != nullptr && log.isFailed(*world, index)) {
        lua_pushnumber(L, -1);
    } else if (world != nullptr && log.isComplete(*world, index, true)) {
        lua_pushnumber(L, 1);
    } else {
        lua_pushnil(L);
    }
    lua::pushFlag(L, q != nullptr && (q->flags & 0x1000) != 0);
    lua_pushnumber(L, quest);
    return 9;
}

int getQuestLogSelection(lua_State* L) {
    lua_pushnumber(L, logOf(L).selectedIndex() + 1);
    return 1;
}
int selectQuestLogEntry(lua_State* L) {
    logOf(L).select(lua::truncatedSlotArg(L, 1, "Usage: SelectQuestLogEntry(index)"));
    return 0;
}
int setAbandonQuest(lua_State* L) {
    logOf(L).setAbandon();
    return 0;
}
int getAbandonQuestName(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).abandonQuest());
    if (q == nullptr) {
        lua_pushnil(L);
    } else {
        lua::pushString(L, q->title);
    }
    return 1;
}
int abandonQuest(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        logOf(L).abandon(*world);
    }
    return 0;
}
// GetAbandonQuestItems() (0x005E3D60): the quest items abandoning destroys - not listed yet: none.
int getAbandonQuestItems(lua_State*) { return 0; }

int collapseQuestHeader(lua_State* L) {
    const int index = lua::truncatedSlotArg(L, 1, "Usage: CollapseQuestHeader(index)");
    if (GameWorld* world = lua::worldOf(L)) {
        logOf(L).setCollapsed(*world, index, true);
    }
    return 0;
}
int expandQuestHeader(lua_State* L) {
    const int index = lua::truncatedSlotArg(L, 1, "Usage: ExpandQuestHeader(index)");
    if (GameWorld* world = lua::worldOf(L)) {
        logOf(L).setCollapsed(*world, index, false);
    }
    return 0;
}

// --- the selection's details ----------------------------------------------------------------------------------
// GetQuestLogQuestText() (0x005E0340): details and objectives, with the player's codes filled in.
int getQuestLogQuestText(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    if (q == nullptr) {
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }
    const auto who = questTextSubject(owner(L).environment());
    lua::pushString(L, expandQuestText(q->details, who));
    lua::pushString(L, expandQuestText(q->objectives, who));
    return 2;
}
// GetQuestLogCompletionText([index]) (0x005E06D0): the completed text, else (or with flag 0x40000) the objectives.
int getQuestLogCompletionText(lua_State* L) {
    const auto* q = recordOf(L, questArg(L));
    if (q == nullptr) {
        return 0;
    }
    const auto& text = (q->flags & 0x40000) == 0 && !q->completedText.empty() ? q->completedText : q->objectives;
    lua::pushString(L, expandQuestText(text, questTextSubject(owner(L).environment())));
    return 1;
}
int getQuestLogGroupNum(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    lua_pushnumber(L, q != nullptr ? q->suggestedPlayers : 0);
    return 1;
}
int getQuestLogRequiredMoney(lua_State* L) {
    const auto* q = recordOf(L, questArg(L));
    lua_pushnumber(L, q != nullptr && q->money < 0 ? -static_cast<double>(q->money) : 0.0);
    return 1;
}
// GetQuestLogPushable([index]) (0x005DF520): flag 0x8 (sharable); nothing otherwise.
int getQuestLogPushable(lua_State* L) {
    const std::uint32_t quest = lua_tonumber(L, 1) == 0 ? logOf(L).selection() : questArg(L);
    const auto* q = recordOf(L, quest);
    if (q != nullptr && (q->flags & 0x8) != 0) {
        lua_pushnumber(L, 1);
        return 1;
    }
    return 0;
}
int getNumQuestLogRewards(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    int n = 0;
    while (q != nullptr && n < 4 && q->rewardItems[static_cast<std::size_t>(n)] != 0) {
        ++n;
    }
    lua_pushnumber(L, n);
    return 1;
}
int getNumQuestLogChoices(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    int n = 0;
    while (q != nullptr && n < 6 && q->choiceItems[static_cast<std::size_t>(n)] != 0) {
        ++n;
    }
    lua_pushnumber(L, n);
    return 1;
}

/// GetQuestLogRewardInfo / GetQuestLogChoiceInfo (0x005E4490 / 0x005E4660): name, texture, count, quality,
/// isUsable; nil, nil, 1, 0, nil without the item.
int itemInfo(lua_State* L, bool choice) {
    const int index = lua::truncatedSlotArg(L, 1, "Usage: GetQuestLogRewardInfo(index)");
    const auto* q = recordOf(L, logOf(L).selection());
    const std::size_t cap = choice ? 6 : 4;
    const GameWorld* world = lua::worldOf(L);
    if (q != nullptr && index >= 0 && std::cmp_less(index, cap)) {
        const auto i = static_cast<std::size_t>(index);
        const std::uint32_t item = choice ? q->choiceItems[i] : q->rewardItems[i];
        const std::uint32_t count = choice ? q->choiceItemCounts[i] : q->rewardItemCounts[i];
        if (const auto* stats = item != 0 ? world->item(item) : nullptr) {
            lua::pushString(L, stats->name);
            lua::pushString(L, std::format("Interface\\Icons\\{}", world->itemIcon(stats->displayId)));
            lua_pushnumber(L, count);
            lua_pushnumber(L, stats->quality);
            lua_pushnumber(L, 1); // isUsable (0x006DC3F0): no item rules yet
            return 5;
        }
    }
    lua_pushnil(L);
    lua_pushnil(L);
    lua_pushnumber(L, 1);
    lua_pushnumber(L, 0);
    lua_pushnil(L);
    return 5;
}
int getQuestLogRewardInfo(lua_State* L) { return itemInfo(L, false); }
int getQuestLogChoiceInfo(lua_State* L) { return itemInfo(L, true); }
// GetQuestLogItemLink(type, index) (0x005DF250)
int getQuestLogItemLink(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: GetQuestLogItemLink(\"type\", index)");
    }
    const std::string type = lua_tostring(L, 1);
    const int index = static_cast<int>(lua_tonumber(L, 2)) - 1;
    const auto* q = recordOf(L, logOf(L).selection());
    std::uint32_t item = 0;
    if (q != nullptr && index >= 0) {
        const auto i = static_cast<std::size_t>(index);
        if (core::iequals(type, "choice") && i < 6) {
            item = q->choiceItems[i];
        } else if (core::iequals(type, "reward") && i < 4) {
            item = q->rewardItems[i];
        }
    }
    const GameWorld* world = lua::worldOf(L);
    const auto* stats = item != 0 ? world->item(item) : nullptr;
    if (stats == nullptr) {
        lua_pushnil(L);
    } else {
        lua::pushString(L, itemLink(*stats, item, 0, 0, 0, 0));
    }
    return 1;
}
// GetQuestLogRewardMoney() (0x005E48F0): the money it gives; at the level cap the max-level money when more.
int getQuestLogRewardMoney(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    std::int32_t money = 0;
    if (q != nullptr) {
        money = std::max(q->money, 0);
        const GameWorld* world = lua::worldOf(L);
        const auto* self = world->objects().find(world->player());
        const bool capped = self != nullptr && self->u32(uf::UNIT_FIELD_LEVEL) >= self->u32(uf::PLAYER_FIELD_MAX_LEVEL);
        if (capped && std::cmp_less_equal(money, q->moneyMaxLevel)) {
            money = static_cast<std::int32_t>(q->moneyMaxLevel);
        }
    }
    lua_pushnumber(L, money);
    return 1;
}
// GetQuestLogRewardXP() (0x005E49B0): below the player's maximum level, questRewardXp for the selection, times the
// player's quest experience rate (GameWorld::questXpRate), rounded. The client also triples it for a party member
// within 10000 yards (0x00AD1238; squared distance, so 100) linked by Refer-a-Friend, near enough in level; the party
// is not kept yet (T-0467), so that part is left out.
int getQuestLogRewardXP(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto* q = recordOf(L, logOf(L).selection());
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    double xp = 0;
    if (q != nullptr && self != nullptr && world->database() != nullptr &&
        self->u32(uf::UNIT_FIELD_LEVEL) < self->u32(uf::PLAYER_FIELD_MAX_LEVEL)) {
        const int reward = questRewardXp(*world->database(), q->level, q->xpId,
                                         static_cast<std::int32_t>(self->u32(uf::UNIT_FIELD_LEVEL)));
        xp = std::round(static_cast<float>(reward) * world->questXpRate());
    }
    lua_pushnumber(L, xp);
    return 1;
}
// GetQuestLogRewardHonor() (0x005E4B70): the honor plus the multiplier's share (0x00737F30 of it, not done: 0).
int getQuestLogRewardHonor(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    lua_pushinteger(L, q != nullptr && static_cast<std::int32_t>(q->rewardHonor) > 0
                           ? static_cast<lua_Integer>(q->rewardHonor)
                           : 0);
    return 1;
}
int getQuestLogRewardTalents(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    lua_pushinteger(L, q != nullptr ? std::max<lua_Integer>(static_cast<std::int32_t>(q->bonusTalents), 0) : 0);
    return 1;
}
int getQuestLogRewardArenaPoints(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    lua_pushinteger(L, q != nullptr ? std::max<lua_Integer>(static_cast<std::int32_t>(q->arenaPoints), 0) : 0);
    return 1;
}
// GetQuestLogRewardSpell() (0x005E4D10): texture, name, isTradeskill, isLearned of the selection's reward spell.
int getQuestLogRewardSpell(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    const GameWorld* world = lua::worldOf(L);
    const auto spell = q != nullptr && q->rewardSpell != 0 ? world->spell(q->rewardSpell) : std::nullopt;
    if (!spell) {
        for (int i = 0; i < 4; ++i) {
            lua_pushnil(L);
        }
        return 4;
    }
    lua::pushString(L, spell->icon);
    lua::pushString(L, spell->name);
    lua::pushFlag(L, spell->tradeSkill);
    lua_pushnil(L); // isLearned: the LEARN_SPELL check of the cast spell is the dialog's (GetRewardSpell)
    return 4;
}
int getQuestLogRewardTitle(lua_State* L) {
    lua_pushnil(L); // the title's text is the dialog's (GetRewardTitle); the log's is not done
    return 1;
}
int getQuestLogSpellLink(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    const GameWorld* world = lua::worldOf(L);
    const auto spell = q != nullptr && q->rewardSpell != 0 ? world->spell(q->rewardSpell) : std::nullopt;
    if (!spell) {
        lua_pushnil(L);
    } else {
        lua::pushString(L, spellLink(q->rewardSpell, spell->name));
    }
    return 1;
}
// GetQuestLink(index) (0x005E51D0 -> 0x0061E5C0): the quest's link at its level.
int getQuestLink(lua_State* L) {
    const std::uint32_t quest = logOf(L).questAt(lua::truncatedSlotArg(L, 1, "Usage: GetQuestLink(questID)"));
    const auto* q = recordOf(L, quest);
    if (q == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const std::int32_t level = q->level == -1 ? playerLevel(*lua::worldOf(L)) : q->level;
    lua::pushString(L, std::format("|cffffff00|Hquest:{}:{}|h[{}]|h|r", quest, level, q->title));
    return 1;
}
// IsUnitOnQuest(index, unit) (0x005E4070): only the player's log is known; a group member's fields are not read.
int isUnitOnQuest(lua_State* L) {
    const std::uint32_t quest = logOf(L).questAt(lua::truncatedSlotArg(L, 1, "Usage: IsUnitOnQuest(index, \"unit\")"));
    const char* unit = lua_tostring(L, 2);
    const GameWorld* world = lua::worldOf(L);
    lua::pushFlag(L, quest != 0 && unit != nullptr && world != nullptr &&
                         resolveUnit(*world, unit).guid == world->player());
    return 1;
}
// GetQuestLogTimeLeft() (0x005E4320): the selection's timer in seconds; nil without one.
int getQuestLogTimeLeft(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto fields = world != nullptr ? logOf(L).slotFields(*world, logOf(L).selectedIndex()) : std::nullopt;
    const std::int64_t now = world != nullptr ? world->unixTime() : 0;
    if (!fields || (*fields)[4] == 0 || ((*fields)[1] & 0x2) != 0 || now == 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushnumber(L,
                   static_cast<double>(std::max<std::int64_t>(static_cast<std::int64_t>((*fields)[4]) - now - 1, 0)));
    return 1;
}
int isCurrentQuestFailed(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushFlag(L, world != nullptr && logOf(L).isFailed(*world, logOf(L).selectedIndex()));
    return 1;
}
// GetQuestTimers() (0x005E6240): the seconds left of each running timer, in log order.
int getQuestTimers(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr || world->unixTime() == 0) {
        return 0;
    }
    int n = 0;
    const auto& entries = logOf(L).entries();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto f = logOf(L).slotFields(*world, static_cast<int>(i));
        if (!f || (*f)[4] == 0 || ((*f)[1] & 0x2) != 0 || entries[i].failed) {
            continue;
        }
        const std::int64_t left = static_cast<std::int64_t>((*f)[4]) - world->unixTime() - 1;
        if (left >= 0) {
            lua_checkstack(L, 1);
            lua_pushnumber(L, static_cast<double>(left));
            ++n;
        }
    }
    return n;
}
int getQuestIndexForTimer(lua_State* L) {
    const int wanted = lua::truncatedSlotArg(L, 1, "Usage: GetQuestIndexForTimer(index)");
    const GameWorld* world = lua::worldOf(L);
    int n = 0;
    const auto& entries = logOf(L).entries();
    for (std::size_t i = 0; world != nullptr && i < entries.size(); ++i) {
        const auto f = logOf(L).slotFields(*world, static_cast<int>(i));
        if (!f || (*f)[4] == 0 || ((*f)[1] & 0x2) != 0 ||
            static_cast<std::int64_t>((*f)[4]) - world->unixTime() - 1 < 0) {
            continue;
        }
        if (n++ == wanted) {
            lua_pushnumber(L, static_cast<double>(i + 1));
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

// --- objectives ---------------------------------------------------------------------------------------------------
int getNumQuestLeaderBoards(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    int n = 0;
    if (world != nullptr && world->objects().find(world->player()) != nullptr) {
        const std::uint32_t quest = lua_isnumber(L, 1) != 0
                                        ? logOf(L).questAt(lua::slotArg(L, 1, "Usage: GetQuestLogSelection(index)"))
                                        : logOf(L).selection();
        n = logOf(L).objectiveCount(*world, quest);
    }
    lua_pushnumber(L, n);
    return 1;
}
// GetQuestLogLeaderBoard(n[, index]) (0x005E5F60): text, type, finished.
int getQuestLogLeaderBoard(lua_State* L) {
    const int n = lua::truncatedSlotArg(L, 1, "Usage: GetQuestLogLeaderBoard(index)");
    const int index = static_cast<int>(lua_tonumber(L, 2)) - 1;
    GameWorld* world = lua::worldOf(L);
    const std::uint32_t quest = logOf(L).questAt(index);
    const auto o = world != nullptr ? logOf(L).objective(*world, quest, n) : std::nullopt;
    if (!o) {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnil(L);
        return 3;
    }
    std::string text = o->text;
    std::vector<std::string> args = o->args;
    if (!o->key.empty()) {
        // 0x005E1460 looks the two standing labels up in GlobalStrings before it fills
        // QUEST_FACTION_NEEDED; the objective keeps the keys for the Lua layer to resolve.
        if (o->type == "reputation") {
            for (std::size_t i = 1; i < args.size(); ++i) {
                if (args[i].starts_with("FACTION_STANDING_LABEL")) {
                    args[i] = owner(L).globalText(args[i]);
                }
            }
        }
        text = fillFormat(owner(L).globalText(o->key), args);
    } else if (o->expand) {
        text = expandQuestText(text, questTextSubject(owner(L).environment()));
    }
    lua::pushString(L, text);
    lua::pushString(L, o->type);
    lua::pushFlag(L, o->finished);
    return 3;
}

// --- watches ------------------------------------------------------------------------------------------------------
int getNumQuestWatches(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(logOf(L).watches().size()));
    return 1;
}
int isQuestWatched(lua_State* L) {
    const std::uint32_t quest = logOf(L).questAt(lua::slotArg(L, 1, "Usage: IsQuestWatched(index)"));
    lua::pushFlag(L, quest != 0 && std::ranges::find(logOf(L).watches(), quest, &QuestLog::Watch::quest) !=
                                       logOf(L).watches().end());
    return 1;
}
int addQuestWatch(lua_State* L) {
    const std::uint32_t quest = questArg(L);
    GameWorld* world = lua::worldOf(L);
    if (quest != 0 && world != nullptr) {
        const int seconds =
            lua_isnumber(L, 2) != 0 ? lua::roundedArg(L, 2, "Usage: AddQuestWatch(questID[, seconds])") : 0;
        logOf(L).addWatch(*world, quest, seconds);
    }
    return 0;
}
int removeQuestWatch(lua_State* L) {
    if (const std::uint32_t quest = questArg(L); quest != 0) {
        logOf(L).removeWatch(quest);
    }
    return 0;
}
// GetQuestIndexForWatch(n) (0x005DF780): the log row of the n-th watch.
int getQuestIndexForWatch(lua_State* L) {
    const int n = lua::slotArg(L, 1, "Usage: GetQuestIndexForWatch(index)");
    const auto& watches = logOf(L).watches();
    if (n >= 0 && std::cmp_less(n, watches.size())) {
        if (const int row = logOf(L).indexOf(watches[static_cast<std::size_t>(n)].quest); row >= 0) {
            lua_pushnumber(L, row + 1);
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}
// GetQuestWatchIndex(index) (0x005DFC40): which watch the row is; nothing when it is none.
int getQuestWatchIndex(lua_State* L) {
    const std::uint32_t quest = logOf(L).questAt(lua::slotArg(L, 1, "Usage: GetQuestWatchIndex(index)"));
    const auto& watches = logOf(L).watches();
    for (std::size_t i = 0; quest != 0 && i < watches.size(); ++i) {
        if (watches[i].quest == quest) {
            lua_pushnumber(L, static_cast<double>(i + 1));
            return 1;
        }
    }
    return 0;
}
int shiftQuestWatches(lua_State* L) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: ShiftQuestWatches(indexFrom, indexTo)");
    }
    logOf(L).shiftWatch(lua::slotArg(L, 1, "Usage: ShiftQuestWatches(indexFrom, indexTo)"),
                        lua::slotArg(L, 2, "Usage: ShiftQuestWatches(indexFrom, indexTo)"));
    return 0;
}
// SortQuestWatches() (0x005E64B0): whether the order changed - openwow keeps the watch order (no distance sort).
int sortQuestWatches(lua_State* L) {
    lua::pushBoolean(L, 0);
    return 1;
}

// The quest's reward reputation rows. ProcessQuestLogRewardFactions (0x005DF8A0) copies the selected quest's five
// reward factions, values and overrides and its mask into the rows QuestFrame_SetReputationRows (0x0058D050)
// builds (QuestFrame::setReputationRows); the NPC dialog's rewards rebuild the same rows. GetNumQuestLogRewardFactions
// (0x005DF910) and GetQuestLogRewardFactionInfo (0x005DF940: faction id and amount in hundredths, 0, 0 out of
// 1..10) read them. 3.3.5's FrameXML calls only ProcessQuestLogRewardFactions (QuestInfo_DoReputations has no
// caller), so the rows are for addons.
int processQuestLogRewardFactions(lua_State* L) {
    const auto* q = recordOf(L, logOf(L).selection());
    if (q == nullptr) {
        return 0; // the client leaves the rows as they were
    }
    std::array<QuestRewardReputation, net::kQuestReputations> rewards{};
    for (std::size_t i = 0; i < rewards.size(); ++i) {
        rewards[i] = {
            .faction = q->reputationFactions[i],
            .valueId = q->reputationValues[i],
            .override = q->reputationOverrides[i],
        };
    }
    owner(L).environment().quest.setReputationRows(*lua::worldOf(L), rewards, q->reputationMask);
    return 0;
}
int getNumQuestLogRewardFactions(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(owner(L).environment().quest.reputationRows().count));
    return 1;
}
int getQuestLogRewardFactionInfo(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: Script_GetQuestLogRewardFactionInfo(index)");
    }
    // The index is rounded (x87) then taken as unsigned: 1..10 reads the rows, past the count their cleared entries.
    const auto index = std::llrint(lua_tonumber(L, 1) - 1.0);
    const auto& rows = owner(L).environment().quest.reputationRows().rows;
    const bool inRange = index >= 0 && std::cmp_less(index, rows.size());
    const auto row = inRange ? rows[static_cast<std::size_t>(index)] : ReputationRewardRow{};
    lua_pushnumber(L, row.faction);
    lua_pushnumber(L, row.amount);
    return 2;
}

constexpr auto kQuestLogGlobals = std::to_array<luaL_Reg>({
    {.name = "GetNumQuestLogEntries", .func = getNumQuestLogEntries},
    {.name = "GetQuestLogTitle", .func = getQuestLogTitle},
    {.name = "GetQuestLogSelection", .func = getQuestLogSelection},
    {.name = "SelectQuestLogEntry", .func = selectQuestLogEntry},
    {.name = "SetAbandonQuest", .func = setAbandonQuest},
    {.name = "GetAbandonQuestName", .func = getAbandonQuestName},
    {.name = "AbandonQuest", .func = abandonQuest},
    {.name = "GetAbandonQuestItems", .func = getAbandonQuestItems},
    {.name = "CollapseQuestHeader", .func = collapseQuestHeader},
    {.name = "ExpandQuestHeader", .func = expandQuestHeader},
    {.name = "GetQuestLogQuestText", .func = getQuestLogQuestText},
    {.name = "GetQuestLogCompletionText", .func = getQuestLogCompletionText},
    {.name = "GetQuestLogGroupNum", .func = getQuestLogGroupNum},
    {.name = "GetQuestLogRequiredMoney", .func = getQuestLogRequiredMoney},
    {.name = "GetQuestLogPushable", .func = getQuestLogPushable},
    {.name = "GetNumQuestLogRewards", .func = getNumQuestLogRewards},
    {.name = "GetNumQuestLogChoices", .func = getNumQuestLogChoices},
    {.name = "GetQuestLogRewardInfo", .func = getQuestLogRewardInfo},
    {.name = "GetQuestLogChoiceInfo", .func = getQuestLogChoiceInfo},
    {.name = "GetQuestLogItemLink", .func = getQuestLogItemLink},
    {.name = "GetQuestLogRewardMoney", .func = getQuestLogRewardMoney},
    {.name = "GetQuestLogRewardXP", .func = getQuestLogRewardXP},
    {.name = "GetQuestLogRewardHonor", .func = getQuestLogRewardHonor},
    {.name = "GetQuestLogRewardTalents", .func = getQuestLogRewardTalents},
    {.name = "GetQuestLogRewardArenaPoints", .func = getQuestLogRewardArenaPoints},
    {.name = "GetQuestLogRewardSpell", .func = getQuestLogRewardSpell},
    {.name = "GetQuestLogRewardTitle", .func = getQuestLogRewardTitle},
    {.name = "ProcessQuestLogRewardFactions", .func = processQuestLogRewardFactions},
    {.name = "GetNumQuestLogRewardFactions", .func = getNumQuestLogRewardFactions},
    {.name = "GetQuestLogRewardFactionInfo", .func = getQuestLogRewardFactionInfo},
    {.name = "GetQuestLogSpellLink", .func = getQuestLogSpellLink},
    {.name = "GetQuestLink", .func = getQuestLink},
    {.name = "IsUnitOnQuest", .func = isUnitOnQuest},
    {.name = "GetQuestLogTimeLeft", .func = getQuestLogTimeLeft},
    {.name = "IsCurrentQuestFailed", .func = isCurrentQuestFailed},
    {.name = "GetQuestTimers", .func = getQuestTimers},
    {.name = "GetQuestIndexForTimer", .func = getQuestIndexForTimer},
    {.name = "GetNumQuestLeaderBoards", .func = getNumQuestLeaderBoards},
    {.name = "GetQuestLogLeaderBoard", .func = getQuestLogLeaderBoard},
    {.name = "GetNumQuestWatches", .func = getNumQuestWatches},
    {.name = "IsQuestWatched", .func = isQuestWatched},
    {.name = "AddQuestWatch", .func = addQuestWatch},
    {.name = "RemoveQuestWatch", .func = removeQuestWatch},
    {.name = "GetQuestIndexForWatch", .func = getQuestIndexForWatch},
    {.name = "GetQuestWatchIndex", .func = getQuestWatchIndex},
    {.name = "ShiftQuestWatches", .func = shiftQuestWatches},
    {.name = "SortQuestWatches", .func = sortQuestWatches},
});

} // namespace

void FrameScript::registerQuestLogApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kQuestLogGlobals); }

} // namespace ow::ui
