/// @file quest_api.cpp
/// The quest dialog's functions QuestFrame calls (T-0335; the registration table 0x00ACEF78, 0x0058BD10 ..
/// 0x0058DBC0), over FrameScript::Environment::quest (quest_frame.hpp). docs/re/quests.md "The dialog".

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"

#include <array>
#include <cmath>
#include <string>

namespace ow::ui {

namespace {

using lua::owner;
namespace uf = net::uf;

/// How many levels under ours a quest turns grey, by our level / 5 (0x00A12FD0; 8 from level 100 on).
constexpr std::array<int, 20> kGreyDiff{4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8};
constexpr std::uint32_t kEffectLearnSpell = 36, kEffectLearnPetSpell = 57;
constexpr double kMaxDailyQuests = 25.0; // 0x00A13578

QuestFrame& questOf(lua_State* L) { return owner(L).environment.quest; }
GameWorld* worldOf(lua_State* L) { return owner(L).environment.world; }

void fire(lua_State* L, const std::vector<QuestFrame::Event>& events) {
    auto& script = owner(L);
    for (const auto& e : events) {
        script.fireEvent(e.name, std::span<const EventArg>(e.args));
    }
}

void pushString(lua_State* L, const std::string& text) { lua_pushlstring(L, text.data(), text.size()); }

/// orig: Quest_IsTrivialLevel 0x0058ABA0
bool isTrivial(lua_State* L, std::int32_t level) {
    const GameWorld* world = worldOf(L);
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (level == -1 || self == nullptr) {
        return false;
    }
    const auto ours = static_cast<std::int32_t>(self->u32(uf::UNIT_FIELD_LEVEL));
    const auto step = static_cast<std::uint32_t>(ours / 5);
    const int diff = step < kGreyDiff.size() ? kGreyDiff[step] : 8;
    return diff + level < ours;
}

/// An index argument as lua_isnumber accepts it, else `usage` is raised; rounded as the client's FISTP does.
int roundedIndex(lua_State* L, int arg, const char* usage) {
    if (lua_isnumber(L, arg) == 0) {
        lua::raise(L, "{}", usage);
    }
    return static_cast<int>(std::lround(lua_tonumber(L, arg)));
}

/// The same truncated (0x0088B9C0, or FISTP with the truncating control word).
int truncatedIndex(lua_State* L, int arg, const char* usage) {
    if (lua_isnumber(L, arg) == 0) {
        lua::raise(L, "{}", usage);
    }
    return static_cast<int>(lua_tonumber(L, arg));
}

const QuestFrame::ListQuest* listQuest(lua_State* L, int index, bool active) {
    const auto& list = active ? questOf(L).active() : questOf(L).available();
    return index >= 1 && std::cmp_less_equal(index, list.size()) ? &list[static_cast<std::size_t>(index - 1)] : nullptr;
}

// --- texts (0x0058BD10 .. 0x0058BDB0) ------------------------------------------------------------------------
int getTitleText(lua_State* L) { return pushString(L, questOf(L).title()), 1; }
int getGreetingText(lua_State* L) { return pushString(L, questOf(L).greeting()), 1; }
int getQuestText(lua_State* L) { return pushString(L, questOf(L).questText()), 1; }
int getObjectiveText(lua_State* L) { return pushString(L, questOf(L).objectives()), 1; }
int getProgressText(lua_State* L) { return pushString(L, questOf(L).progressText()), 1; }
int getRewardText(lua_State* L) { return pushString(L, questOf(L).rewardText()), 1; }

// --- the greeting's lists -------------------------------------------------------------------------------------
int getNumAvailableQuests(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(questOf(L).available().size()));
    return 1;
}
int getNumActiveQuests(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(questOf(L).active().size()));
    return 1;
}
// GetAvailableTitle(index) (0x0058BE30): the title, nil past the list.
int getAvailableTitle(lua_State* L) {
    const auto* q = listQuest(L, roundedIndex(L, 1, "Usage: GetAvailableTitle(index)"), false);
    if (q == nullptr) {
        lua_pushnil(L);
    } else {
        pushString(L, q->title);
    }
    return 1;
}
// GetActiveTitle(index) (0x0058BED0): the title and whether the log has it complete (0x0058BCB0).
int getActiveTitle(lua_State* L) {
    const int index = roundedIndex(L, 1, "Usage: GetActiveTitle(index)");
    const auto* q = listQuest(L, index, true);
    if (q == nullptr) {
        lua_pushnil(L);
        lua_pushboolean(L, 0);
        return 2;
    }
    pushString(L, q->title);
    bool complete = false;
    if (GameWorld* world = worldOf(L)) {
        complete = owner(L).environment.questLog.readyToHandIn(*world, q->id);
    }
    lua_pushboolean(L, complete ? 1 : 0);
    return 2;
}
// GetAvailableLevel / GetActiveLevel (0x0058BF70 / 0x0058C010): 0 past the list. The usage texts are the client's.
int getAvailableLevel(lua_State* L) {
    const auto* q = listQuest(L, roundedIndex(L, 1, "Usage: GetGetAvailableLevel(index)"), false);
    lua_pushnumber(L, q != nullptr ? q->level : 0);
    return 1;
}
int getActiveLevel(lua_State* L) {
    const auto* q = listQuest(L, roundedIndex(L, 1, "Usage: GetGetActiveLevel(index)"), true);
    lua_pushnumber(L, q != nullptr ? q->level : 0);
    return 1;
}
// IsAvailableQuestTrivial / IsActiveQuestTrivial (0x0058D370 / 0x0058D420): the level of the row (0 past the
// list, which is trivial from level 5 on) under the grey line.
int isAvailableQuestTrivial(lua_State* L) {
    const auto* q = listQuest(L, truncatedIndex(L, 1, "Usage: IsAvailableQuestTrivial(index)"), false);
    lua::pushFlag(L, isTrivial(L, q != nullptr ? q->level : 0));
    return 1;
}
int isActiveQuestTrivial(lua_State* L) {
    const auto* q = listQuest(L, truncatedIndex(L, 1, "Usage: IsActiveQuestTrivial(index)"), true);
    lua::pushFlag(L, isTrivial(L, q != nullptr ? q->level : 0));
    return 1;
}
// GetAvailableQuestInfo(index) (0x0058DBC0): trivial, daily (flags 0x1000), repeatable.
int getAvailableQuestInfo(lua_State* L) {
    const int truncated = truncatedIndex(L, 1, "Usage: GetAvailableQuestInfo(index)");
    const auto* t = listQuest(L, truncated, false);
    lua::pushFlag(L, isTrivial(L, t != nullptr ? t->level : 0));
    const auto* q = listQuest(L, static_cast<int>(std::lround(lua_tonumber(L, 1))), false);
    lua::pushFlag(L, q != nullptr && (q->flags & 0x1000) != 0);
    lua::pushFlag(L, q != nullptr && q->repeatable);
    return 3;
}
int selectAvailableQuest(lua_State* L) {
    const int index = roundedIndex(L, 1, "Usage: SelectAvailableQuest(index)");
    if (GameWorld* world = worldOf(L)) {
        questOf(L).selectQuest(*world, index - 1, false);
    }
    return 0;
}
int selectActiveQuest(lua_State* L) {
    const int index = roundedIndex(L, 1, "Usage: SelectActiveQuest(index)");
    if (GameWorld* world = worldOf(L)) {
        questOf(L).selectQuest(*world, index - 1, true);
    }
    return 0;
}

// --- rewards ----------------------------------------------------------------------------------------------------
int getRewardMoney(lua_State* L) {
    lua_pushnumber(L, questOf(L).rewardMoney());
    return 1;
}
int getRewardXP(lua_State* L) {
    lua_pushnumber(L, questOf(L).rewardXp());
    return 1;
}
int getRewardHonor(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(questOf(L).rewards().honor / 10));
    return 1;
}
int getRewardTalents(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(questOf(L).rewards().talents));
    return 1;
}
int getRewardArenaPoints(lua_State* L) {
    lua_pushnumber(L, questOf(L).rewards().arenaPoints);
    return 1;
}
int getQuestMoneyToGet(lua_State* L) {
    lua_pushnumber(L, questOf(L).moneyToGet());
    return 1;
}
int getNumQuestRewards(lua_State* L) {
    lua_pushnumber(L, questOf(L).rewardCount());
    return 1;
}
int getNumQuestChoices(lua_State* L) {
    lua_pushnumber(L, questOf(L).choiceCount());
    return 1;
}
int getNumQuestItems(lua_State* L) {
    lua_pushnumber(L, questOf(L).requiredCount());
    return 1;
}
int getSuggestedGroupNum(lua_State* L) {
    lua_pushnumber(L, questOf(L).suggestedPlayers());
    return 1;
}
// QuestFlagsPVP (0x0058C3E0): flag 0x2000, unless 0x00B2F998 (not set in the game) says otherwise.
int questFlagsPvp(lua_State* L) {
    lua::pushFlag(L, (questOf(L).flags() & 0x2000) != 0);
    return 1;
}
int questGetAutoAccept(lua_State* L) {
    lua::pushFlag(L, (questOf(L).flags() & 0x80000) != 0);
    return 1;
}
int questIsDaily(lua_State* L) {
    lua::pushFlag(L, (questOf(L).flags() & 0x1000) != 0);
    return 1;
}
int questIsWeekly(lua_State* L) {
    lua::pushFlag(L, (questOf(L).flags() & 0x8000) != 0);
    return 1;
}
int getMaxDailyQuests(lua_State* L) {
    lua_pushnumber(L, kMaxDailyQuests);
    return 1;
}
// GetDailyQuestsCompleted (0x0058DB30): the non-zero PLAYER_FIELD_DAILY_QUESTS.
int getDailyQuestsCompleted(lua_State* L) {
    int n = 0;
    if (const GameWorld* world = worldOf(L)) {
        if (const auto* self = world->objects().find(world->player())) {
            for (std::uint16_t i = 0; i < 25; ++i) {
                n += self->u32(static_cast<std::uint16_t>(uf::PLAYER_FIELD_DAILY_QUESTS_1 + i)) != 0 ? 1 : 0;
            }
        }
    }
    lua_pushnumber(L, n);
    return 1;
}

// GetQuestItemInfo(type, index) (0x0058D980 -> 0x0058D190): name, texture, count, quality, isUsable.
int getQuestItemInfo(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Invalid quest item in GetQuestItemInfo(\"type\", index)");
    }
    const auto index = static_cast<int>(std::lround(lua_tonumber(L, 2))) - 1;
    const auto* row = index >= 0 ? questOf(L).row(lua_tostring(L, 1), static_cast<std::size_t>(index)) : nullptr;
    if (row == nullptr) {
        return lua::raise(L, "Invalid quest item in GetQuestItemInfo(\"type\", index)");
    }
    const GameWorld* world = worldOf(L);
    const auto* stats = world != nullptr && row->item != 0 ? world->item(row->item) : nullptr;
    pushString(L, stats != nullptr ? stats->name : std::string());
    const std::string icon = world != nullptr ? world->itemIcon(row->displayId) : std::string();
    pushString(L, std::format("Interface\\Icons\\{}", icon));
    lua_pushnumber(L, row->count);
    lua_pushnumber(L, stats != nullptr ? static_cast<double>(stats->quality) : 0.0);
    // isUsable (0x006DC3F0, the player may use the item): openwow has no item rules yet, so every item is.
    lua::pushFlag(L, true);
    return 5;
}
// GetQuestItemLink(type, index) (0x0058C2B0): the item's link, nil without one cached.
int getQuestItemLink(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: GetQuestItemLink(\"type\", index)");
    }
    const auto index = static_cast<int>(std::lround(lua_tonumber(L, 2))) - 1;
    const auto* row = index >= 0 ? questOf(L).row(lua_tostring(L, 1), static_cast<std::size_t>(index)) : nullptr;
    const GameWorld* world = worldOf(L);
    const auto* stats = row != nullptr && row->item != 0 && world != nullptr ? world->item(row->item) : nullptr;
    if (stats == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    pushString(L, itemLink(*stats, row->item, 0, 0, 0, 0));
    return 1;
}

/// Spell.dbc's effects of `id` (the reward spell cast teaches when one is LEARN_SPELL or LEARN_PET_SPELL).
bool teaches(const GameWorld& world, std::uint32_t id) {
    const db::Database* db = world.database();
    const auto spells = db != nullptr ? db->table<db::schema::Spell>() : std::unexpected(std::string());
    const auto row = spells ? spells->get().find(id) : std::nullopt;
    if (!row) {
        return false;
    }
    for (std::uint32_t i = 0; i < 3; ++i) {
        const auto effect = row->getUInt32(db::schema::Spell::kEffect0 + i * 4);
        if (effect == kEffectLearnSpell || effect == kEffectLearnPetSpell) {
            return true;
        }
    }
    return false;
}

// GetRewardSpell() (0x0058D670): texture, name, isTradeskillSpell, isSpellLearned; nils without one.
int getRewardSpell(lua_State* L) {
    const GameWorld* world = worldOf(L);
    const std::uint32_t id = questOf(L).rewards().spell;
    const auto spell = world != nullptr && id != 0 ? world->spell(id) : std::nullopt;
    if (!spell) {
        for (int i = 0; i < 4; ++i) {
            lua_pushnil(L);
        }
        return 4;
    }
    if (spell->icon.empty()) {
        lua_pushnil(L);
    } else {
        pushString(L, spell->icon);
    }
    pushString(L, spell->name);
    lua::pushFlag(L, spell->tradeSkill);
    const auto cast = static_cast<std::uint32_t>(questOf(L).rewards().spellCast);
    lua::pushFlag(L, cast != 0 && teaches(*world, cast));
    return 4;
}
// GetQuestSpellLink() (0x0058DAB0): the reward spell's link.
int getQuestSpellLink(lua_State* L) {
    const GameWorld* world = worldOf(L);
    const std::uint32_t id = questOf(L).rewards().spell;
    const auto spell = world != nullptr && id != 0 ? world->spell(id) : std::nullopt;
    if (!spell) {
        lua_pushnil(L);
        return 1;
    }
    pushString(L, std::format("|cff71d5ff|Hspell:{}|h[{}]|h|r", id, spell->name)); // 0x0061E4B0
    return 1;
}
// GetRewardTitle() (0x0058D810): CharTitles' name in the player's sex with the player's name in it.
int getRewardTitle(lua_State* L) {
    const GameWorld* world = worldOf(L);
    const db::Database* db = world != nullptr ? world->database() : nullptr;
    const auto titles = db != nullptr ? db->table<db::schema::CharTitles>() : std::unexpected(std::string());
    const auto row = titles ? titles->get().find(questOf(L).rewards().title) : std::nullopt;
    if (!row) {
        lua_pushnil(L);
        return 1;
    }
    constexpr std::uint32_t kMale = 8; // the two locstrings after id and condition
    constexpr std::uint32_t kFemale = 8 + 68;
    const auto& who = owner(L).environment.character;
    const std::string_view male = row->getLocString(kMale);
    const std::string_view female = row->getLocString(kFemale);
    std::string_view title = who.sex == 1 ? female : male;
    if (title.empty()) {
        title = who.sex == 1 ? male : female;
    }
    const std::array args{who.name};
    pushString(L, fillFormat(title, args));
    return 1;
}
// GetQuestBackgroundMaterial() (0x0058C990): the item's or game object's page material; nil for a creature.
int getQuestBackgroundMaterial(lua_State* L) {
    lua_pushnil(L); // the page materials (PageTextMaterial.dbc through the item/object record) are not read yet
    return 1;
}

// --- buttons ----------------------------------------------------------------------------------------------------
int acceptQuest(lua_State* L) {
    if (GameWorld* world = worldOf(L)) {
        fire(L, questOf(L).accept(*world, owner(L).environment.gossip));
    }
    return 0;
}
int declineQuest(lua_State* L) {
    if (GameWorld* world = worldOf(L)) {
        fire(L, questOf(L).decline(*world, owner(L).environment.gossip));
    }
    return 0;
}
int completeQuest(lua_State* L) {
    if (GameWorld* world = worldOf(L)) {
        questOf(L).complete(*world);
    }
    return 0;
}
int closeQuest(lua_State* L) {
    if (GameWorld* world = worldOf(L)) {
        fire(L, questOf(L).close(*world, owner(L).environment.gossip));
    }
    return 0;
}
int isQuestCompletable(lua_State* L) {
    const GameWorld* world = worldOf(L);
    lua::pushFlag(L, world != nullptr && questOf(L).completable(*world));
    return 1;
}
// GetQuestReward([choice]) (0x0058D620): choice truncated, -1 without one.
int getQuestReward(lua_State* L) {
    int choice = -1;
    if (lua_isnumber(L, 1) != 0) {
        choice = static_cast<int>(lua_tonumber(L, 1)) - 1;
    }
    GameWorld* world = worldOf(L);
    if (world != nullptr && !questOf(L).getReward(*world, choice)) {
        return lua::raise(L, "Invalid reward choice in GetQuestReward([choice])");
    }
    return 0;
}
// QuestChooseRewardError() (0x0058C3A0): game error 0xA5, ERR_QUEST_MUST_CHOOSE (UI_ERROR_MESSAGE).
int questChooseRewardError(lua_State* L) {
    owner(L).fireEvent("UI_ERROR_MESSAGE", std::array<EventArg, 1>{owner(L).globalText("ERR_QUEST_MUST_CHOOSE")});
    return 0;
}
// ConfirmAcceptQuest() (0x0058C910): MSG_QUEST_CONFIRM_ACCEPT (0x19B) for an escort shared by a group member -
// there are no groups yet.
int confirmAcceptQuest(lua_State*) {
    log::info("ui: ConfirmAcceptQuest() - no group quest to confirm (0x19B not sent)");
    return 0;
}

constexpr auto kQuestGlobals = std::to_array<luaL_Reg>({
    {.name = "GetTitleText", .func = getTitleText},
    {.name = "GetGreetingText", .func = getGreetingText},
    {.name = "GetQuestText", .func = getQuestText},
    {.name = "GetObjectiveText", .func = getObjectiveText},
    {.name = "GetProgressText", .func = getProgressText},
    {.name = "GetRewardText", .func = getRewardText},
    {.name = "GetNumAvailableQuests", .func = getNumAvailableQuests},
    {.name = "GetNumActiveQuests", .func = getNumActiveQuests},
    {.name = "GetAvailableTitle", .func = getAvailableTitle},
    {.name = "GetActiveTitle", .func = getActiveTitle},
    {.name = "GetAvailableLevel", .func = getAvailableLevel},
    {.name = "GetActiveLevel", .func = getActiveLevel},
    {.name = "IsAvailableQuestTrivial", .func = isAvailableQuestTrivial},
    {.name = "IsActiveQuestTrivial", .func = isActiveQuestTrivial},
    {.name = "GetAvailableQuestInfo", .func = getAvailableQuestInfo},
    {.name = "SelectAvailableQuest", .func = selectAvailableQuest},
    {.name = "SelectActiveQuest", .func = selectActiveQuest},
    {.name = "GetRewardMoney", .func = getRewardMoney},
    {.name = "GetRewardXP", .func = getRewardXP},
    {.name = "GetRewardHonor", .func = getRewardHonor},
    {.name = "GetRewardTalents", .func = getRewardTalents},
    {.name = "GetRewardArenaPoints", .func = getRewardArenaPoints},
    {.name = "GetQuestMoneyToGet", .func = getQuestMoneyToGet},
    {.name = "GetNumQuestRewards", .func = getNumQuestRewards},
    {.name = "GetNumQuestChoices", .func = getNumQuestChoices},
    {.name = "GetNumQuestItems", .func = getNumQuestItems},
    {.name = "GetSuggestedGroupNum", .func = getSuggestedGroupNum},
    {.name = "QuestFlagsPVP", .func = questFlagsPvp},
    {.name = "QuestGetAutoAccept", .func = questGetAutoAccept},
    {.name = "QuestIsDaily", .func = questIsDaily},
    {.name = "QuestIsWeekly", .func = questIsWeekly},
    {.name = "GetMaxDailyQuests", .func = getMaxDailyQuests},
    {.name = "GetDailyQuestsCompleted", .func = getDailyQuestsCompleted},
    {.name = "GetQuestItemInfo", .func = getQuestItemInfo},
    {.name = "GetQuestItemLink", .func = getQuestItemLink},
    {.name = "GetRewardSpell", .func = getRewardSpell},
    {.name = "GetQuestSpellLink", .func = getQuestSpellLink},
    {.name = "GetRewardTitle", .func = getRewardTitle},
    {.name = "GetQuestBackgroundMaterial", .func = getQuestBackgroundMaterial},
    {.name = "AcceptQuest", .func = acceptQuest},
    {.name = "DeclineQuest", .func = declineQuest},
    {.name = "CompleteQuest", .func = completeQuest},
    {.name = "CloseQuest", .func = closeQuest},
    {.name = "IsQuestCompletable", .func = isQuestCompletable},
    {.name = "GetQuestReward", .func = getQuestReward},
    {.name = "QuestChooseRewardError", .func = questChooseRewardError},
    {.name = "ConfirmAcceptQuest", .func = confirmAcceptQuest},
});

} // namespace

QuestTextSubject questTextSubject(const FrameScript::Environment& env) {
    const auto& who = env.character;
    const bool female = who.sex == 1;
    QuestTextSubject out{.name = who.name, .className = {}, .raceName = {}, .sex = who.sex};
    // A ChrClasses/ChrRaces name in a sex: the female or male form when the row has one, else the plain name.
    const auto sexed = [female](const std::string& f, const std::string& m, const std::string& plain) {
        if (female && !f.empty()) {
            return f;
        }
        return !m.empty() ? m : plain;
    };
    for (const auto& c : env.classes) {
        if (c.id == who.classId) {
            out.className = sexed(c.female, c.male, c.name);
        }
    }
    for (const auto& r : env.races) {
        if (r.id == who.race) {
            out.raceName = sexed(r.female, r.male, r.name);
        }
    }
    return out;
}

void FrameScript::registerQuestApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kQuestGlobals); }

} // namespace ow::ui
