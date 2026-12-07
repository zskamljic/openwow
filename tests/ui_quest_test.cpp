/// @file ui_quest_test.cpp
/// The quest dialog (QuestFrame.cpp) and the quest log (QuestLog.cpp) as FrameXML reads them (T-0335): the giver's
/// packets and buttons, the log built from the player's fields and the questcache, the objectives, the watches and
/// the events. docs/re/quests.md.
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/db/database.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/quest_log.hpp"
#include "ow/ui/quest_text.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <format>
#include <map>
#include <optional>
#include <string>
#include <vector>

using ow::test::UiFixture;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kNpc = 0xF130000337000325ull;

ow::net::QuestRecord kobolds() {
    ow::net::QuestRecord q;
    q.id = 7;
    q.level = 2;
    q.zoneOrSort = 9; // Northshire Valley
    q.title = "Kobold Camp Cleanup";
    q.objectives = "Kill 10 Kobold Vermin, $N.";
    q.requiredNpcOrGo[0] = 6;
    q.requiredNpcOrGoCount[0] = 10;
    return q;
}

ow::net::QuestRecord bandanas() {
    ow::net::QuestRecord q;
    q.id = 18;
    q.level = 4;
    q.zoneOrSort = 9;
    q.title = "Brotherhood of Thieves";
    q.requiredItems[0] = 752;
    q.requiredItemCounts[0] = 12;
    return q;
}

struct QuestWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::vector<ow::net::QuestGiverPacket> inbox;
    std::vector<ow::net::QuestUpdate> updates;
    std::map<std::uint32_t, ow::net::QuestRecord> records;
    std::map<std::uint32_t, std::uint32_t> carried;
    std::vector<std::string> sent;
    std::vector<ow::ui::ChatLineView> posted;
    std::map<std::uint32_t, ow::ui::FactionInfo> factions;
    std::uint64_t npcGuid = 0, questNpc = 0;

    QuestWorld() {
        for (const auto& [guid, type] : {
                 std::pair{kPlayer, ow::net::ObjectTypeId::Player},
                 std::pair{kNpc, ow::net::ObjectTypeId::Unit},
             }) {
            ow::net::UpdateBlock create;
            create.type = ow::net::UpdateType::CreateObject2;
            create.guid = guid;
            create.objectType = type;
            manager.apply(create);
        }
        manager.find(kPlayer)->setField(uf::UNIT_FIELD_LEVEL, 3);
        manager.find(kPlayer)->setField(uf::PLAYER_FIELD_MAX_LEVEL, 80);
        manager.find(kNpc)->setField(uf::UNIT_NPC_FLAGS, 0x2); // a quest giver, no gossip
        records[7] = kobolds();
        records[18] = bandanas();
    }
    void slot(std::size_t s, std::uint32_t quest, std::uint32_t state = 0, std::uint32_t counts = 0) {
        auto* p = manager.find(kPlayer);
        p->setField(static_cast<std::uint16_t>(uf::PLAYER_QUEST_LOG_1_1 + s * 5), quest);
        p->setField(static_cast<std::uint16_t>(uf::PLAYER_QUEST_LOG_1_1 + s * 5 + 1), state);
        p->setField(static_cast<std::uint16_t>(uf::PLAYER_QUEST_LOG_1_1 + s * 5 + 2), counts);
    }

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return 0; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& /*unit*/) const override { return {}; }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 4; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    std::optional<ow::ui::FactionInfo> factionInfoById(std::uint32_t id) const override {
        const auto it = factions.find(id);
        return it != factions.end() ? std::optional<ow::ui::FactionInfo>(it->second) : std::nullopt;
    }
    std::vector<ow::net::QuestGiverPacket> takeQuestGiver() override { return std::exchange(inbox, {}); }
    std::vector<ow::net::QuestUpdate> takeQuestUpdates() override { return std::exchange(updates, {}); }
    QuestLookup quest(std::uint32_t id) override {
        const auto it = records.find(id);
        return {.answered = true, .record = it == records.end() ? nullptr : &it->second};
    }
    void questGiverQueryQuest(std::uint64_t /*npc*/, std::uint32_t quest) override {
        sent.push_back(std::format("query {}", quest));
    }
    void questGiverCompleteQuest(std::uint64_t /*npc*/, std::uint32_t quest) override {
        sent.push_back(std::format("complete {}", quest));
    }
    void questGiverAcceptQuest(std::uint64_t guid, std::uint32_t quest, std::uint32_t autoAccept) override {
        sent.push_back(std::format("accept {:#x} {} {}", guid, quest, autoAccept));
    }
    void questGiverRequestReward(std::uint64_t /*npc*/, std::uint32_t quest) override {
        sent.push_back(std::format("request {}", quest));
    }
    void questGiverChooseReward(std::uint64_t /*npc*/, std::uint32_t quest, std::uint32_t choice) override {
        sent.push_back(std::format("choose {} {}", quest, choice));
    }
    void questLogRemoveQuest(std::uint8_t slot) override { sent.push_back(std::format("remove {}", slot)); }
    void questGiverHello(std::uint64_t /*npc*/) override { sent.emplace_back("hello"); }
    std::uint32_t itemCount(std::uint32_t entry) const override {
        const auto it = carried.find(entry);
        return it == carried.end() ? 0 : it->second;
    }
    const ow::net::ItemStats* item(std::uint32_t entry) const override { return entry == 752 ? &bandana : nullptr; }
    ow::net::ItemStats bandana = [] {
        ow::net::ItemStats s;
        s.name = "Red Burlap Bandana";
        return s;
    }();
    std::string_view creatureName(std::uint32_t entry) const override {
        return entry == 6 ? std::string_view("Kobold Vermin") : std::string_view{};
    }
    void postChatLine(const ow::ui::ChatLineView& line) override { posted.push_back(line); }
    std::uint64_t npcUnit() const override { return npcGuid; }
    void setNpcUnit(std::uint64_t guid) override { npcGuid = guid; }
    std::uint64_t questNpcUnit() const override { return questNpc; }
    void setQuestNpcUnit(std::uint64_t guid) override { questNpc = guid; }
    // The rows themselves are ReputationState's (reputation_state_test.cpp); here: what reaches it.
    mutable std::vector<std::string> rowRequests;
    ow::ui::ReputationRewardRows reputationRewardRows(std::span<const ow::ui::QuestRewardReputation> rewards,
                                                      std::uint32_t mask) const override {
        rowRequests.push_back(std::format("{}:{}:{}:{} mask {}", rewards.size(), rewards[0].faction, rewards[0].valueId,
                                          rewards[0].override, mask));
        ow::ui::ReputationRewardRows out;
        out.rows[0] = {.faction = rewards[0].faction, .amount = 25000};
        out.rows[1] = {.faction = 469, .amount = 6250};
        out.count = 2;
        return out;
    }
};

struct QuestUi : UiFixture {
    QuestWorld world;
    QuestUi() {
        script->registerGameApi();
        script->environment().world = &world;
        files["T.toc"] = "A.lua\n";
        files["A.lua"] = R"(
QUEST_MONSTERS_KILLED = "%s slain: %d/%d"
QUEST_ITEMS_NEEDED = "%s: %d/%d"
seen = ""
local f = CreateFrame("Frame")
for _, e in ipairs({"QUEST_GREETING", "QUEST_DETAIL", "QUEST_PROGRESS", "QUEST_COMPLETE", "QUEST_FINISHED",
                    "QUEST_LOG_UPDATE", "QUEST_ACCEPTED", "QUEST_WATCH_UPDATE", "GOSSIP_CLOSED"}) do
    f:RegisterEvent(e)
end
f:SetScript("OnEvent", function(self, event, ...)
    seen = seen .. event
    for i = 1, select("#", ...) do seen = seen .. ":" .. tostring((select(i, ...))) end
    seen = seen .. " "
end)
)";
        load("T.toc");
        CHECK(vm.errors().empty());
    }
    std::string sync() {
        auto& env = script->environment();
        const auto who = [] {
            return ow::ui::QuestTextSubject{.name = "Owcastbar", .className = "Mage", .raceName = "Human", .sex = 0};
        };
        const ow::ui::QuestFrame::GlobalText text = [](std::string_view key) {
            for (const auto& [global, format] : {std::pair{"GOLD_AMOUNT", "%d Gold"},
                                                 std::pair{"SILVER_AMOUNT", "%d Silver"},
                                                 std::pair{"COPPER_AMOUNT", "%d Copper"}}) {
                if (key == global) {
                    return std::string(format);
                }
            }
            return std::string(key);
        };
        for (const auto& e : env.quest.sync(world, env.gossip, env.questLog, who, text)) {
            script->fireEvent(e.name, std::span<const ow::ui::EventArg>(e.args));
        }
        for (const auto& e : env.questLog.sync(world)) {
            script->fireEvent(e.name, std::span<const ow::ui::EventArg>(e.args));
        }
        std::string seen = global("seen");
        CHECK(vm.run("seen = ''", "reset"));
        return seen;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

ow::net::QuestList greeting() {
    ow::net::QuestList list;
    list.npc = kNpc;
    list.greeting = "Hail, $N.";
    list.quests.push_back({.id = 7, .icon = 8, .level = 2, .flags = 0, .repeatable = false, .title = "Kobolds"});
    list.quests.push_back({.id = 33, .icon = 0, .level = 2, .flags = 0, .repeatable = false, .title = "Done one"});
    list.quests.push_back({.id = 18, .icon = 4, .level = 4, .flags = 0, .repeatable = false, .title = "Bandanas"});
    return list;
}

} // namespace

TEST_CASE("quest dialog: a greeting lists the quests; a pick goes out once until the next packet") {
    QuestUi ui;
    ui.world.inbox.emplace_back(greeting());
    CHECK(ui.sync() == "QUEST_GREETING QUEST_LOG_UPDATE "); // the dialog, then the log's first build
    CHECK(ui.eval("out = GetGreetingText() .. '|' .. GetNumAvailableQuests() .. GetNumActiveQuests()") ==
          "Hail, Owcastbar.|21");
    CHECK(ui.eval("out = GetAvailableTitle(2) .. GetAvailableLevel(1) .. tostring(GetAvailableTitle(3))") ==
          "Done one2nil");
    CHECK(ui.eval("out = UnitExists('questnpc') and UnitExists('npc') and 'yes' or 'no'") == "yes");
    CHECK(ui.eval("SelectAvailableQuest(2) SelectAvailableQuest(1) out = ''").empty());
    CHECK(ui.world.sent == std::vector<std::string>{"complete 33"}); // icon 0 hands it in; the second waits
}

TEST_CASE("quest dialog: details, accept, and the giver released") {
    QuestUi ui;
    ow::net::QuestDetails d;
    d.npc = kNpc;
    d.quest = 7;
    d.title = "Kobold Camp Cleanup";
    d.details = "Details for $N.";
    d.objectives = "Kill 10 Kobold Vermin, $N.";
    d.autoAccept = 1;
    d.rewards.money = 25;
    d.rewards.xp = 170;
    d.rewards.choices.push_back({.item = 2224, .count = 1, .displayId = 0});
    ui.world.inbox.emplace_back(d);
    CHECK(ui.sync() == "QUEST_DETAIL QUEST_LOG_UPDATE ");
    CHECK(ui.eval("out = GetTitleText() .. '|' .. GetQuestText() .. '|' .. GetObjectiveText()") ==
          "Kobold Camp Cleanup|Details for Owcastbar.|Kill 10 Kobold Vermin, Owcastbar.");
    CHECK(ui.eval("out = GetNumQuestChoices() .. GetNumQuestRewards() .. GetRewardMoney() .. GetRewardXP()") ==
          "1025170");
    CHECK(ui.eval("AcceptQuest() out = seen seen = ''") == "QUEST_FINISHED ");
    CHECK(ui.world.sent == std::vector<std::string>{"accept 0xf130000337000325 7 1"});
    CHECK(ui.world.npcGuid == 0);
}

TEST_CASE("quest log: a new quest in a slot is announced, listed under its header, counted") {
    QuestUi ui;
    CHECK(ui.sync() == "QUEST_LOG_UPDATE ");
    ui.world.slot(0, 7, 0, 3); // three kobolds
    CHECK(ui.sync() == "QUEST_ACCEPTED:2 QUEST_LOG_UPDATE ");
    REQUIRE(ui.world.posted.size() == 1);
    CHECK(ui.world.posted[0].notice == "ERR_QUEST_ACCEPTED_S");
    CHECK(ui.world.posted[0].noticeArg == "Kobold Camp Cleanup");
    CHECK(ui.eval("out = table.concat({GetNumQuestLogEntries()}, ',')") == "2,1");
    // title, level, tag, group, header, collapsed, complete, daily, id
    CHECK(ui.eval("local t = {GetQuestLogTitle(2)} for i = 1, 9 do t[i] = tostring(t[i]) end "
                  "out = table.concat(t, ',')") == "Kobold Camp Cleanup,2,nil,0,nil,nil,nil,nil,7");
    CHECK(ui.eval("out = tostring(select(5, GetQuestLogTitle(1)))") == "1");
    CHECK(ui.eval("out = GetNumQuestLeaderBoards(2) .. '|' .. table.concat({GetQuestLogLeaderBoard(1, 2)}, '|')") ==
          "1|Kobold Vermin slain: 3/10|monster");
    ui.world.slot(0, 7, 0, 10);
    CHECK(ui.eval("local t = {GetQuestLogTitle(2)} out = tostring(t[7]) .. tostring(select(3, "
                  "GetQuestLogLeaderBoard(1, 2)))") == "11");
    CHECK(ui.eval("CollapseQuestHeader(1) out = table.concat({GetNumQuestLogEntries()}, ',') .. "
                  "tostring(select(6, GetQuestLogTitle(1)))") == "1,11");
    CHECK(ui.sync() == "QUEST_LOG_UPDATE "); // the collapse's, deferred
}

TEST_CASE("quest log: items count from the bags; watches; abandon sends the slot") {
    QuestUi ui;
    ui.world.slot(3, 18);
    ui.world.carried[752] = 5;
    ui.sync();
    CHECK(ui.eval("out = table.concat({GetQuestLogLeaderBoard(1, 2)}, '|')") == "Red Burlap Bandana: 5/12|item");
    CHECK(
        ui.eval(
            "AddQuestWatch(2) out = GetNumQuestWatches() .. GetQuestIndexForWatch(1) .. tostring(IsQuestWatched(2))") ==
        "121");
    CHECK(ui.eval("RemoveQuestWatch(2) out = GetNumQuestWatches()") == "0");
    CHECK(ui.eval("SelectQuestLogEntry(2) SetAbandonQuest() out = GetAbandonQuestName() AbandonQuest()") ==
          "Brotherhood of Thieves");
    CHECK(ui.world.sent == std::vector<std::string>{"remove 3"});
}

TEST_CASE("quest log: the reputation objective uses standings and rank labels (orig 0x005E1460)") {
    QuestUi ui;
    ui.eval("QUEST_FACTION_NEEDED = '%s -- %s/%s' FACTION_STANDING_LABEL4 = 'Neutral' "
            "FACTION_STANDING_LABEL5 = 'Friendly'");
    auto q = kobolds();
    q.id = 99;
    q.title = "Prove Yourself";
    q.requiredNpcOrGo[0] = 0;
    q.repObjectiveFaction = 469;
    q.repObjectiveValue = 3000; // Friendly
    ui.world.records[99] = q;
    ui.world.factions[469] = {.name = "Stormwind", .description = "", .standingID = 4, .barValue = 1000};
    ui.world.slot(0, 99);
    ui.sync();

    auto& log = ui.script->environment().questLog;
    const auto objective = log.objective(ui.world, 99, 0);
    REQUIRE(objective.has_value());
    CHECK(objective->type == "reputation");
    CHECK(objective->key == "QUEST_FACTION_NEEDED");
    CHECK(objective->args ==
          std::vector<std::string>{"Stormwind", "FACTION_STANDING_LABEL4", "FACTION_STANDING_LABEL5"});
    CHECK_FALSE(objective->finished);
    CHECK_FALSE(log.isComplete(ui.world, 1, true)); // row 1 is the header, row 2 the quest
    CHECK(ui.eval("local t = {GetQuestLogLeaderBoard(1, 2)} t[3] = tostring(t[3]) "
                  "out = table.concat(t, '|')") == "Stormwind -- Neutral/Friendly|reputation|nil");

    ui.world.factions[469] = {.name = "Stormwind", .description = "", .standingID = 5, .barValue = 4000};
    const auto done = log.objective(ui.world, 99, 0);
    REQUIRE(done.has_value());
    CHECK(done->finished);
    CHECK(log.isComplete(ui.world, 1, true));
    CHECK(ui.eval("out = tostring(select(3, GetQuestLogLeaderBoard(1, 2)))") == "1");
}

// T-0481: ProcessQuestLogRewardFactions (0x005DF8A0) hands the selection's five rewards and mask to the row builder;
// GetQuestLogRewardFactionInfo (0x005DF940) reads rows 1..10 and answers 0, 0 outside them.
TEST_CASE("quest log: the selected quest's reward reputation rows") {
    QuestUi ui;
    ui.world.records[18].reputationFactions[0] = 72;
    ui.world.records[18].reputationValues[0] = 5;
    ui.world.records[18].reputationOverrides[0] = 0;
    ui.world.records[18].reputationMask = 0x4;
    ui.world.slot(3, 18);
    ui.sync();
    CHECK(ui.eval("out = GetNumQuestLogRewardFactions()") == "0");
    CHECK(ui.eval("SelectQuestLogEntry(2) ProcessQuestLogRewardFactions() out = GetNumQuestLogRewardFactions()") ==
          "2");
    CHECK(ui.world.rowRequests == std::vector<std::string>{"5:72:5:0 mask 4"});
    CHECK(ui.eval("out = table.concat({GetQuestLogRewardFactionInfo(1)}, ',') .. '|' .. "
                  "table.concat({GetQuestLogRewardFactionInfo(2)}, ',') .. '|' .. "
                  "table.concat({GetQuestLogRewardFactionInfo(3)}, ',') .. '|' .. "
                  "table.concat({GetQuestLogRewardFactionInfo(0)}, ',') .. '|' .. "
                  "table.concat({GetQuestLogRewardFactionInfo(11)}, ',')") == "72,25000|469,6250|0,0|0,0|0,0");
}

TEST_CASE("quest log: a kill update shows its message and asks the watch to update") {
    QuestUi ui;
    ui.world.slot(0, 7);
    ui.sync();
    ui.world.posted.clear();
    ui.world.updates.push_back({
        .opcode = ow::net::opcode::SMSG_QUESTUPDATE_ADD_KILL,
        .quest = 7,
        .entry = 6,
        .count = 4,
        .needed = 10,
        .guid = 0,
    });
    CHECK(ui.sync() == "QUEST_WATCH_UPDATE:2 ");
    REQUIRE(ui.world.posted.size() == 1);
    CHECK(ui.world.posted[0].notice == "ERR_QUEST_ADD_KILL_SII");
    CHECK(ui.world.posted[0].infoMessage);
    CHECK(ui.world.posted[0].noticeArgs == std::vector<std::string>{"Kobold Vermin", "4", "10"});
}

TEST_CASE("quest log: an item push's objective message, watch update and auto-complete flag") {
    QuestUi ui;
    ui.world.slot(3, 18); // the second row after the zone header
    ui.sync();
    ui.world.posted.clear();

    ow::ui::ItemPushEffects push;
    push.self = true;
    push.push.itemEntry = 752;
    push.push.count = 2;
    push.push.countInInventory = 5;
    const auto update = ow::ui::questItemPushUpdate(ui.world, push, ui.script->environment().questLog);
    REQUIRE(update.has_value());
    CHECK(update->quest == 18);
    CHECK(update->index == 1); // the event the app fires uses this + 1: QUEST_WATCH_UPDATE(2)
    CHECK(update->line.origin == ow::ui::ChatLineView::Origin::ChatError);
    CHECK(update->line.notice == "ERR_QUEST_ADD_ITEM_SII");
    CHECK(update->line.noticeArgs == std::vector<std::string>{"Red Burlap Bandana", "5", "12"});
    CHECK_FALSE(update->line.errorInChat); // the error table's kind 2, UI_ERROR_MESSAGE
    CHECK_FALSE(update->autoComplete);

    // The client compares the packet's before/after counts, not the bag counter QuestLog reads each frame.
    push.push.countInInventory = 15;
    push.push.count = 3;
    CHECK_FALSE(ow::ui::questItemPushUpdate(ui.world, push, ui.script->environment().questLog));
    push.self = false;
    push.push.countInInventory = 5;
    push.push.count = 2;
    CHECK_FALSE(ow::ui::questItemPushUpdate(ui.world, push, ui.script->environment().questLog));

    ui.world.records[18].flags |= 0x10000;
    ui.world.carried[752] = 12;
    push.self = true;
    const auto done = ow::ui::questItemPushUpdate(ui.world, push, ui.script->environment().questLog);
    REQUIRE(done.has_value());
    CHECK(done->autoComplete);
    CHECK(ui.script->environment().questLog.isComplete(ui.world, done->index, false));
}

TEST_CASE("quest dialog: a reward choice is required; the completion's messages, then the dialog closes") {
    QuestUi ui;
    ow::net::QuestOfferReward o;
    o.npc = kNpc;
    o.quest = 18;
    o.title = "Brotherhood of Thieves";
    o.rewards.choices = {{.item = 2224, .count = 1, .displayId = 1}, {.item = 5580, .count = 1, .displayId = 2}};
    ui.world.inbox.emplace_back(o);
    CHECK(ui.sync() == "QUEST_COMPLETE QUEST_LOG_UPDATE ");
    CHECK(ui.eval("GetQuestReward(9)").starts_with("error: "));
    CHECK(ui.eval("GetQuestReward(2) out = ''").empty());
    CHECK(ui.world.sent == std::vector<std::string>{"choose 18 1"});
    ui.world.inbox.emplace_back(ow::net::QuestComplete{.quest = 18, .xp = 355, .money = 0});
    CHECK(ui.sync() == "QUEST_FINISHED ");
    REQUIRE(ui.world.posted.size() >= 2);
    CHECK(ui.world.posted[0].notice == "ERR_QUEST_COMPLETE_S");
    CHECK(ui.world.posted[1].notice == "ERR_QUEST_REWARD_EXP_I");
    CHECK(ui.world.posted[1].noticeArgs == std::vector<std::string>{"355"});
}

// The reward money's text (0x007E7D80 with ", "): gold, silver and copper, zero parts left out (T-0606).
TEST_CASE("quest dialog: the completion's money text") {
    for (const auto& [money, text] : {std::pair<std::uint32_t, const char*>{50000, "5 Gold"},
                                      std::pair<std::uint32_t, const char*>{10203, "1 Gold, 2 Silver, 3 Copper"},
                                      std::pair<std::uint32_t, const char*>{7, "7 Copper"},
                                      std::pair<std::uint32_t, const char*>{0, nullptr}}) {
        CAPTURE(money);
        QuestUi ui;
        ow::net::QuestOfferReward o;
        o.npc = kNpc;
        o.quest = 18;
        o.title = "Brotherhood of Thieves";
        ui.world.inbox.emplace_back(o);
        ui.sync();
        ui.world.inbox.emplace_back(ow::net::QuestComplete{.quest = 18, .xp = 0, .money = money});
        ui.sync();
        std::vector<std::string> got;
        for (const auto& line : ui.world.posted) {
            if (line.notice == "ERR_QUEST_REWARD_MONEY_S") {
                got = line.noticeArgs;
            }
        }
        CHECK(got == (text != nullptr ? std::vector<std::string>{text} : std::vector<std::string>{}));
    }
}

// GetQuestLogRewardXP's base (0x005E0420) for Owcastbar (level 10) as the original showed it (T-0473): quests 5545
// (level 9, RewardXPDifficulty 5), 33 (level 2, 5) and 18 (level 4, 6).
TEST_CASE("quest log: a quest's experience from QuestXP.dbc and the level gap" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    CHECK(ow::ui::questRewardXp(db, 9, 5, 10) == 775);
    CHECK(ow::ui::questRewardXp(db, 2, 5, 10) == 70);
    CHECK(ow::ui::questRewardXp(db, 4, 6, 10) == 360);
    CHECK(ow::ui::questRewardXp(db, -1, 5, 9) == ow::ui::questRewardXp(db, 9, 5, 9)); // -1: the player's level
    CHECK(ow::ui::questRewardXp(db, 9, 10, 10) == 0);                                 // no such column
}
