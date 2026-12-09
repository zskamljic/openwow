/// @file ui_achievement_test.cpp
/// The achievement packets (net/achievement.hpp), AchievementState and the Lua functions of the client's table
/// 0x00ACFC70 (T-0618) over a small made-up catalog. docs/re/achievements.md.
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/db/database.hpp"
#include "ow/net/achievement.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/achievement_state.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/interface.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using ow::test::UiFixture;
using ow::ui::AchievementCatalog;
using Kind = ow::net::AchievementPacket::Kind;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kOther = 0x22;

// The wire's packed time (0x0076C970's inverse): day and month count from 0, the year from 2000.
std::uint32_t packDate(std::uint32_t minute, std::uint32_t hour, std::uint32_t day, std::uint32_t month,
                       std::uint32_t year) {
    return minute | (hour << 6U) | (3U << 11U) | (day << 14U) | (month << 20U) | (year << 24U);
}

struct Bytes {
    std::vector<std::uint8_t> data;
    Bytes& u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            data.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
        return *this;
    }
    Bytes& guid(std::uint64_t v) { // packed: a mask, then the non-zero bytes
        std::uint8_t mask = 0;
        std::vector<std::uint8_t> bytes;
        for (int i = 0; i < 8; ++i) {
            if (const auto b = static_cast<std::uint8_t>(v >> (8 * i)); b != 0) {
                mask = static_cast<std::uint8_t>(mask | (1U << i));
                bytes.push_back(b);
            }
        }
        data.push_back(mask);
        data.insert(data.end(), bytes.begin(), bytes.end());
        return *this;
    }
};

ow::ui::AchievementRecord achievement(std::int32_t id, std::string name, std::int32_t category, std::int32_t points,
                                      std::int32_t previous = 0, std::uint32_t flags = 0) {
    ow::ui::AchievementRecord r;
    r.id = id;
    r.name = std::move(name);
    r.category = category;
    r.points = points;
    r.previous = previous;
    r.flags = flags;
    return r;
}

ow::ui::AchievementCriteriaRecord criterion(std::int32_t id, std::int32_t achievementId, std::int32_t quantity,
                                            std::string description, std::int32_t type = 0, std::uint32_t flags = 0) {
    ow::ui::AchievementCriteriaRecord c;
    c.id = id;
    c.achievement = achievementId;
    c.quantity = quantity;
    c.description = std::move(description);
    c.type = type;
    c.flags = flags;
    return c;
}

ow::ui::AchievementCategoryRecord category(std::int32_t id, std::int32_t parent, std::string name) {
    ow::ui::AchievementCategoryRecord c;
    c.id = id;
    c.parent = parent;
    c.name = std::move(name);
    return c;
}

AchievementCatalog catalog() {
    std::vector categories{
        category(1, -1, "Statistics"),
        category(92, -1, "General"),
        category(130, 1, "Character"),
        category(81, -1, "Feats of Strength"),
    };
    auto level10 = achievement(6, "Level 10", 92, 10);
    level10.description = "Reach level 10.";
    level10.icon = "a";
    auto alliance = achievement(50, "Alliance only", 92, 5);
    alliance.faction = 1;
    std::vector achievements{
        level10,
        achievement(7, "Level 20", 92, 10, 6),
        achievement(8, "Level 30", 92, 10, 7),
        alliance,
        achievement(60, "Secret", 92, 5, 0, 0x800),
        achievement(70, "Gold", 92, 10),
        achievement(400, "Feat", 81, 0),
        achievement(1000, "Deaths", 130, 0, 0, 0x1 | 0x8),
        achievement(1001, "Largest hit", 130, 0, 0, 0x1 | 0x10),
    };
    std::vector criteria{
        criterion(100, 6, 10, "Level 10", 5),     criterion(101, 7, 20, "Level 20", 5),
        criterion(300, 70, 100, "Gold", 86, 0x1), criterion(200, 1000, 0, "In dungeons"),
        criterion(201, 1000, 0, "In the world"),  criterion(210, 1001, 0, "Melee"),
        criterion(211, 1001, 0, "Spell"),
    };
    return {std::move(achievements), std::move(categories), std::move(criteria)};
}

ow::net::AchievementPacket packet(Kind kind, std::int64_t now) {
    ow::net::AchievementPacket p;
    p.kind = kind;
    p.now = now;
    return p;
}

struct AchievementWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::vector<ow::net::AchievementPacket> pending;
    std::vector<std::uint64_t> queried;

    void addUnit(std::uint64_t guid, std::uint32_t race) {
        ow::net::UpdateBlock block;
        block.type = ow::net::UpdateType::CreateObject2;
        block.guid = guid;
        block.objectType = ow::net::ObjectTypeId::Player;
        block.values = {{ow::net::uf::UNIT_FIELD_BYTES_0, race}};
        manager.apply(block);
    }
    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return kOther; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& /*unit*/) const override { return {}; }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 4; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    std::vector<ow::net::AchievementPacket> takeAchievementPackets() override { return std::exchange(pending, {}); }
    void queryInspectAchievements(std::uint64_t guid) override { queried.push_back(guid); }
    std::string_view playerName(std::uint64_t guid) const override { return guid == kPlayer ? "Owtest" : ""; }
};

struct AchievementUi : UiFixture {
    AchievementWorld world;
    std::int64_t now = 1'000'000;
    AchievementUi() : UiFixture(ow::ui::kGameFrameTypes) {
        script->registerGameApi();
        script->environment().world = &world;
        state() = ow::ui::AchievementState([this] { return now; });
        state().setCatalog(catalog());
        auto& races = script->environment().races;
        races.resize(2);
        races[0].id = 1;
        races[0].factionGroup = "Alliance";
        races[1].id = 2;
        races[1].factionGroup = "Horde";
    }
    ow::ui::AchievementState& state() { return script->environment().achievements; }
    std::string eval(const std::string& code) {
        // tostringall: every value through tostring (FrameXML's own lives in UIParent.lua, not loaded here).
        constexpr const char* kHelper = "local function tostringall(...) local t = {} "
                                        "for i = 1, select('#', ...) do t[i] = tostring((select(i, ...))) end "
                                        "return unpack(t, 1, select('#', ...)) end ";
        if (!vm.run(std::string(kHelper) + "out = nil " + code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
    std::string sync() {
        std::string out;
        for (const auto& e : state().sync(world)) {
            out += (out.empty() ? "" : " ") + e.name;
        }
        return out;
    }
    void all(const std::vector<std::pair<std::uint32_t, std::uint32_t>>& done,
             const std::vector<std::pair<std::uint32_t, std::uint64_t>>& criteria) {
        auto p = packet(Kind::All, now);
        for (const auto& [id, date] : done) {
            p.data.achievements.push_back({.id = id, .date = ow::net::unpackAchievementDate(date)});
        }
        for (const auto& [id, counter] : criteria) {
            ow::net::CriteriaProgress progress;
            progress.criteria = id;
            progress.counter = counter;
            progress.player = kPlayer;
            p.data.criteria.push_back(progress);
        }
        world.pending.push_back(std::move(p));
    }
};

} // namespace

TEST_CASE("achievement packets: the packed time and the lists (0x0076C970, 0x005B32F0, 0x005B34A0)") {
    const auto d = ow::net::unpackAchievementDate(packDate(30, 14, 8, 11, 26));
    CHECK(d.minute() == 30);
    CHECK(d.hour() == 14);
    CHECK(d.weekday() == 3);
    CHECK(d.day() == 8);
    CHECK(d.month() == 11);
    CHECK(d.year() == 26);
    CHECK(ow::net::unpackAchievementDate(0xFFFFFFFFU).year() == -1); // all ones: unset

    Bytes all;
    all.u32(6).u32(packDate(0, 0, 8, 11, 26)).u32(0xFFFFFFFFU);
    all.u32(100).guid(10).guid(kPlayer).u32(0).u32(packDate(0, 0, 8, 11, 26)).u32(5).u32(7).u32(0xFFFFFFFFU);
    const auto data = ow::net::parseAllAchievementData(all.data);
    REQUIRE(data.achievements.size() == 1);
    CHECK(data.achievements[0].id == 6);
    REQUIRE(data.criteria.size() == 1);
    CHECK(data.criteria[0].criteria == 100);
    CHECK(data.criteria[0].counter == 10);
    CHECK(data.criteria[0].player == kPlayer);
    CHECK(data.criteria[0].elapsed == 5);
    CHECK(data.criteria[0].second == 7);
    CHECK_FALSE(data.truncated);

    // A list that runs out before its end marker stops there.
    Bytes cut;
    cut.u32(6).u32(0);
    CHECK(ow::net::parseAllAchievementData(cut.data).truncated);

    Bytes inspect;
    inspect.guid(kOther).u32(7).u32(0).u32(0xFFFFFFFFU).u32(0xFFFFFFFFU);
    const auto theirs = ow::net::parseRespondInspectAchievements(inspect.data);
    CHECK(theirs.player == kOther);
    CHECK(theirs.achievements.size() == 1);

    Bytes earned;
    earned.guid(kPlayer).u32(8).u32(packDate(0, 0, 1, 2, 26)).u32(0);
    const auto e = ow::net::parseAchievementEarned(earned.data);
    CHECK(e.player == kPlayer);
    CHECK(e.achievement == 8);
    CHECK(e.date.month() == 2);
    CHECK_FALSE(e.truncated);

    CHECK(ow::net::buildQueryInspectAchievements(kOther) == std::vector<std::uint8_t>{0x01, 0x22});
}

TEST_CASE("achievements: the UI shows once the list arrives (0x005B0CE0, 0x005B32F0)") {
    AchievementUi ui;
    CHECK(ui.eval("out = tostring(CanShowAchievementUI())") == "false");
    CHECK(ui.eval("out = tostring(HasCompletedAnyAchievement())") == "false");
    ui.all({{6, packDate(0, 0, 8, 11, 26)}}, {{100, 10}, {101, 12}});
    CHECK(ui.sync() == "CRITERIA_UPDATE RECEIVED_ACHIEVEMENT_LIST");
    CHECK(ui.eval("out = tostring(CanShowAchievementUI())") == "true");
    CHECK(ui.eval("out = tostring(HasCompletedAnyAchievement())") == "true");
    CHECK(ui.eval("out = GetTotalAchievementPoints()") == "10");
    // id, name, points, completed, month, day, year, description, flags, icon, reward
    CHECK(ui.eval("out = strjoin(',', tostringall(GetAchievementInfo(6)))") ==
          "6,Level 10,10,true,12,9,26,Reach level 10.,0,a,");
    CHECK(ui.eval("out = strjoin(',', tostringall(GetAchievementInfo(7)))") == "7,Level 20,10,false,nil,nil,nil,,0,,");
    CHECK(ui.eval("out = select('#', GetAchievementInfo(60))") == "0"); // 0x800: not until earned
    CHECK(ui.eval("GetAchievementInfo()").find("Usage: GetAchievementInfo(achievementID)") != std::string::npos);
}

TEST_CASE("achievements: categories and counts (0x005B1390, 0x005B14B0, 0x005B15C0, 0x005B38E0, 0x005B3CA0)") {
    AchievementUi ui;
    CHECK(ui.eval("local t = GetCategoryList() out = strjoin(',', unpack(t))") == "92,81");
    CHECK(ui.eval("local t = GetStatisticsCategoryList() out = strjoin(',', unpack(t))") == "130");
    CHECK(ui.eval("out = strjoin(',', tostringall(GetCategoryInfo(130)))") == "Character,-1,0");
    CHECK(ui.eval("out = strjoin(',', tostringall(GetCategoryInfo(92)))") == "General,-1,0");

    // No player object: the faction test is skipped, so the Alliance one counts.
    ui.all({{6, packDate(0, 0, 8, 11, 26)}}, {});
    (void)ui.sync();
    // General: 6 done (its successor 7 is not), 7 shown, 8 folded into its chain, 50, 70; 60 hidden.
    CHECK(ui.eval("out = strjoin(',', GetCategoryNumAchievements(92))") == "4,1");
    CHECK(ui.eval("out = strjoin(',', GetCategoryNumAchievements(92, true))") == "5,1");
    CHECK(ui.eval("out = strjoin(',', GetNumCompletedAchievements())") == "5,1");
    // An orc: the Alliance one is left out.
    ui.world.addUnit(kPlayer, 2);
    CHECK(ui.eval("out = strjoin(',', GetCategoryNumAchievements(92))") == "3,1");
    CHECK(ui.eval("out = strjoin(',', GetNumCompletedAchievements())") == "4,1");
    // Feats of Strength: only the completed ones.
    CHECK(ui.eval("out = strjoin(',', GetCategoryNumAchievements(81))") == "0,0");

    // The category's entries in order: the completed first, then the rest.
    CHECK(ui.eval("out = GetAchievementInfo(92, 1)") == "6");
    CHECK(ui.eval("out = GetAchievementInfo(92, 2)") == "7");
    CHECK(ui.eval("out = GetAchievementInfo(92, 3)") == "70");
    CHECK(ui.eval("out = select('#', GetAchievementInfo(92, 4))") == "0");
    CHECK(ui.eval("out = strjoin(',', tostringall(GetNextAchievement(6)))") == "7");
    CHECK(ui.eval("out = GetPreviousAchievement(7)") == "6");
    CHECK(ui.eval("out = GetAchievementCategory(7)") == "92");
}

TEST_CASE("achievements: criteria and statistics (0x005B5530, 0x005B58B0, 0x005B5620, 0x005B0EA0)") {
    AchievementUi ui;
    ui.script->environment().world = &ui.world;
    ui.all({}, {{100, 7}, {300, 45}, {200, 3}, {201, 4}, {210, 900}, {211, 1200}});
    (void)ui.sync();
    CHECK(ui.eval("out = GetAchievementNumCriteria(6)") == "1");
    // description, type, completed, quantity, required, name, flags, asset, quantity string, criteria id
    CHECK(ui.eval("out = strjoin(',', tostringall(GetAchievementCriteriaInfo(6, 1)))") ==
          "Level 10,5,false,7,10,Owtest,0,0,7,100");
    // A bar criterion: "<have> / <need>".
    CHECK(ui.eval("out = select(9, GetAchievementCriteriaInfo(300))") == "45 / 100");
    // A sum statistic and a max one with its criterion's text.
    CHECK(ui.eval("out = GetStatistic(1000)") == "7");
    CHECK(ui.eval("out = GetStatistic(1001)") == "1200 (Spell)");
    CHECK(ui.eval("out = strjoin(',', GetLatestUpdatedStats())") == "211,201");
}

TEST_CASE("achievements: links and the comparison unit (0x005B6110, 0x005B1AB0, 0x005B4770)") {
    AchievementUi ui;
    ui.all({{6, packDate(0, 0, 8, 11, 26)}}, {{100, 10}});
    (void)ui.sync();
    CHECK(ui.eval("out = GetAchievementLink(6)") ==
          "|cffffff00|Hachievement:6:0000000000000011:1:12:9:26:4294967295:4294967295:4294967295:4294967295|h"
          "[Level 10]|h|r");
    CHECK(ui.eval("out = GetAchievementLink(7)") == "|cffffff00|Hachievement:7:0000000000000011:0:0:0:-1:0:0:0:0|h"
                                                    "[Level 20]|h|r");

    CHECK(ui.eval("out = SetAchievementComparisonUnit('target')") == "1");
    CHECK(ui.world.queried == std::vector<std::uint64_t>{kOther});
    auto inspect = packet(Kind::Inspect, ui.now);
    inspect.data.player = kOther;
    inspect.data.achievements = {{.id = 7, .date = ow::net::unpackAchievementDate(packDate(0, 0, 0, 0, 25))}};
    ui.world.pending.push_back(inspect);
    CHECK(ui.sync() == "INSPECT_ACHIEVEMENT_READY");
    CHECK(ui.eval("out = strjoin(',', tostringall(GetAchievementComparisonInfo(7)))") == "true,1,1,25,0");
    CHECK(ui.eval("out = GetComparisonAchievementPoints()") == "10");
    CHECK(ui.eval("out = strjoin(',', GetLatestCompletedComparisonAchievements())") == "7");
    CHECK(ui.eval("out = GetComparisonCategoryNumAchievements(92)") == "1");
    CHECK(ui.eval("ClearAchievementComparisonUnit() out = GetComparisonAchievementPoints()") == "0");
}

TEST_CASE("achievements: tracking and its cvar (0x005B23E0, 0x005B24D0, 0x005B3840, 0x005B1FA0)") {
    AchievementUi ui;
    CHECK(ui.eval("AddTrackedAchievement(0)").find("Usage: AddTrackedAchievement(achievementID)") != std::string::npos);
    CHECK(ui.eval("AddTrackedAchievement(12345)").starts_with("error: ")); // no such row
    CHECK(ui.eval("AddTrackedAchievement(7) AddTrackedAchievement(70) out = strjoin(',', GetTrackedAchievements())") ==
          "7,70");
    CHECK(ui.eval("out = GetNumTrackedAchievements()") == "2");
    CHECK(ui.eval("out = tostring(IsTrackedAchievement(70))") == "true");
    CHECK(ui.eval("RemoveTrackedAchievement(70) out = tostring(IsTrackedAchievement(70))") == "false");

    // The cvar round trip.
    const std::string saved = ui.state().trackedValue();
    CHECK(saved.starts_with("v\x01"));
    ow::ui::AchievementState fresh;
    fresh.setCatalog(catalog());
    std::vector<ow::ui::AchievementState::Event> events;
    fresh.loadTracked(saved, events);
    CHECK(fresh.tracked() == std::vector<std::uint32_t>{7});
    REQUIRE(events.size() == 1);
    CHECK(events[0].name == "TRACKED_ACHIEVEMENT_UPDATE");

    // Earning a tracked one untracks it and fires ACHIEVEMENT_EARNED.
    auto earned = packet(Kind::Earned, ui.now);
    earned.earned.player = kPlayer;
    earned.earned.achievement = 7;
    earned.earned.date = ow::net::unpackAchievementDate(0);
    ui.world.pending.push_back(earned);
    CHECK(ui.sync() == "TRACKED_ACHIEVEMENT_UPDATE ACHIEVEMENT_EARNED");
    CHECK(ui.eval("out = GetNumTrackedAchievements()") == "0");
}

TEST_CASE("achievements: the DBC offsets read the client's rows" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const ow::db::Database db(fs);
    const auto loaded = AchievementCatalog::load(db);
    const auto* level10 = loaded.achievement(6);
    REQUIRE(level10 != nullptr);
    CHECK(level10->name == "Level 10");
    CHECK(level10->category == 92);
    CHECK(level10->points == 10);
    CHECK(level10->faction == -1);
    CHECK_FALSE(level10->icon.empty());
    const auto* level20 = loaded.achievement(7);
    REQUIRE(level20 != nullptr);
    CHECK(level20->previous == 6);
    const auto* list = loaded.criteriaListOf(6);
    REQUIRE(list != nullptr);
    REQUIRE(list->size() == 1);
    CHECK(list->front()->type == 5); // reach a level
    CHECK(list->front()->quantity == 10);
    const auto* general = loaded.category(92);
    REQUIRE(general != nullptr);
    CHECK(general->name == "General");
    CHECK(general->parent == -1);
    const auto* character = loaded.category(130);
    REQUIRE(character != nullptr);
    CHECK(character->parent == 1);
    CHECK(loaded.underStatistics(*character));
}
