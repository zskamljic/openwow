/// @file ui_log_lines_test.cpp
/// The chat lines of the session's logs (T-0281; docs/protocol/logs.md "What the client prints"): the experience
/// line's choice of GlobalStrings key and arguments (0x0050B300, 0x0050B1D0, 0x0050B660), a discovered area's
/// (0x006E2E90 case 0x1F8) and an item push's (0x00523900). The expected values are worked out from those
/// functions by hand, not taken from the output.
#include "ow/db/database.hpp"
#include "ow/net/chat.hpp"
#include "ow/net/logs.hpp"
#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/log_lines.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace uf = ow::net::uf;
using ow::ui::ChatLineView;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kFriend = 0x12;
constexpr std::uint64_t kWolf = 0xF130000299000022ULL;
constexpr std::uint64_t kChest = 0xF110000001000044ULL; // a game object: no name in the line
constexpr std::uint32_t kLinen = 2589;

struct LogWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::map<std::uint64_t, std::string> names{{kPlayer, "Owtest"}, {kFriend, "Owtwo"}, {kWolf, "Young Wolf"}};
    std::map<std::uint32_t, ow::net::ItemStats> items;
    const ow::db::Database* db = nullptr;
    std::uint64_t self = kPlayer;
    std::map<std::uint32_t, std::string> icons{{0, "INV_Icon_Default"}};
    std::array<std::uint32_t, 8> tutorialBits{};

    LogWorld() {
        add(kPlayer, ow::net::ObjectTypeId::Player);
        manager.find(kPlayer)->setField(uf::UNIT_FIELD_LEVEL, 10);
        add(kFriend, ow::net::ObjectTypeId::Player);
        add(kWolf, ow::net::ObjectTypeId::Unit);
        add(kChest, ow::net::ObjectTypeId::GameObject);
        ow::net::ItemStats linen;
        linen.found = true;
        linen.name = "Linen Cloth";
        linen.quality = 1;
        items.emplace(kLinen, linen);
    }
    void add(std::uint64_t guid, ow::net::ObjectTypeId type) {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = guid;
        create.objectType = type;
        manager.apply(create);
    }

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return self; }
    std::uint64_t target() const override { return 0; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& unit) const override {
        const auto it = names.find(unit.guid());
        return it != names.end() ? std::string_view(it->second) : std::string_view{};
    }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 3; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    const ow::net::ItemStats* item(std::uint32_t entry) const override {
        const auto it = items.find(entry);
        return it != items.end() ? &it->second : nullptr;
    }
    const ow::db::Database* database() const override { return db; }
    std::string itemIcon(std::uint32_t displayId) const override {
        const auto it = icons.find(displayId);
        return it != icons.end() ? it->second : std::string{};
    }
    bool tutorialSet(std::uint8_t index) const override {
        return (tutorialBits[index / 32] & (1U << (index % 32))) != 0;
    }
};

// A line as key(arg|arg|...), with its chat type.
std::string show(const ChatLineView& line) {
    std::string out = std::format("{:#x} {}(", line.type, line.notice);
    for (std::size_t i = 0; i < line.noticeArgs.size(); ++i) {
        out += (i != 0 ? "|" : "") + line.noticeArgs[i];
    }
    return out + ")";
}
std::string one(const std::vector<ChatLineView>& lines) {
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].origin == ChatLineView::Origin::Formatted);
    return show(lines[0]);
}

ow::ui::XpGainView kill(std::uint32_t total, float rate) {
    return {.victim = kWolf, .total = total, .base = total, .groupRate = rate, .type = 0};
}

ow::net::ItemPushResult push(std::uint64_t player, std::uint32_t received, std::uint32_t created, std::uint32_t count) {
    ow::net::ItemPushResult p;
    p.player = player;
    p.received = received;
    p.created = created;
    p.showInChat = 1;
    p.itemEntry = kLinen;
    p.count = count;
    return p;
}

// An item push's line as show() prints it, "none" for none, "waits" while the item's record is not there.
std::string pushed(const LogWorld& world, const ow::net::ItemPushResult& p) {
    const auto lines = ow::ui::itemPushLines(world, p);
    if (!lines) {
        return "waits";
    }
    return lines->empty() ? std::string("none") : one(*lines);
}

// The first event's text that the line fires, with a GlobalStrings of one key.
std::string firedText(const LogWorld& world, const ChatLineView& line, std::string_view key, const char* text,
                      std::string& eventName) {
    ow::ui::ChatState chat;
    const auto events =
        chat.lineEvents(world, line, [&](std::string_view k) { return k == key ? std::string(text) : std::string{}; });
    if (events.empty() || events[0].args.empty()) {
        return {};
    }
    eventName = events[0].name;
    const auto* s = std::get_if<std::string>(&events[0].args.front());
    return s != nullptr ? *s : std::string{};
}

constexpr std::string_view kLinenLink = "|cffffffff|Hitem:2589:0:0:0:0:0:0:0:10|h[Linen Cloth]|h|r";

} // namespace

TEST_CASE("log lines: a kill's experience, alone, in a group and in a raid") {
    const LogWorld world;
    // No database: no rest state row, so the line without a rest bonus (0x0050B1D0).
    CHECK(one(ow::ui::xpGainLines(world, kill(100, 1.0f))) == "0x21 COMBATLOG_XPGAIN_FIRSTPERSON(Young Wolf|100)");
    // trunc(125 / 1.25) = 100 alone: 25 more is the group's bonus.
    CHECK(one(ow::ui::xpGainLines(world, kill(125, 1.25f))) ==
          "0x21 COMBATLOG_XPGAIN_FIRSTPERSON_GROUP(Young Wolf|125|25)");
    // trunc(50 / 0.5) = 100 alone: 50 less is the raid's penalty.
    CHECK(one(ow::ui::xpGainLines(world, kill(50, 0.5f))) ==
          "0x21 COMBATLOG_XPGAIN_FIRSTPERSON_RAID(Young Wolf|50|50)");
    // 1.2f is 1.20000005: 120 / 1.20000005 = 99.9999996, truncated to 99, so the client shows a bonus of 21.
    CHECK(one(ow::ui::xpGainLines(world, kill(120, 1.2f))) ==
          "0x21 COMBATLOG_XPGAIN_FIRSTPERSON_GROUP(Young Wolf|120|21)");
    // A rate of 0 divides to inf, which CVTTSD2SI makes 0x80000000: less than any xp, a "group bonus" of
    // abs(10 - 0x80000000) in 32 bits: 10 - 0x80000000 wraps to -2147483638, so 2147483638.
    CHECK(one(ow::ui::xpGainLines(world, kill(10, 0.0f))) ==
          "0x21 COMBATLOG_XPGAIN_FIRSTPERSON_GROUP(Young Wolf|10|2147483638)");
}

TEST_CASE("log lines: unnamed experience, a loss, and a recruit-a-friend quest") {
    LogWorld world;
    const ow::ui::XpGainView quest{.total = 450, .type = 1};
    CHECK(one(ow::ui::xpGainLines(world, quest)) == "0x21 COMBATLOG_XPGAIN_FIRSTPERSON_UNNAMED(450)");
    // A kill of something we do not have, or of a game object, is unnamed too.
    auto gone = kill(80, 1.0f);
    gone.victim = 0xF130000299000099ULL;
    CHECK(one(ow::ui::xpGainLines(world, gone)) == "0x21 COMBATLOG_XPGAIN_FIRSTPERSON_UNNAMED(80)");
    auto chest = kill(80, 1.0f);
    chest.victim = kChest;
    CHECK(one(ow::ui::xpGainLines(world, chest)) == "0x21 COMBATLOG_XPGAIN_FIRSTPERSON_UNNAMED(80)");
    // Experience "from" ourselves is lost (0x0050B660 negates it).
    const ow::ui::XpGainView loss{.victim = kPlayer, .total = 30, .type = 1};
    CHECK(one(ow::ui::xpGainLines(world, loss)) == "0x21 COMBATLOG_XPLOSS_FIRSTPERSON_UNNAMED(-30)");
    // RaF quest: round(300 * 0.6666667) = 200 more; Exhaustion row 6's name is empty without the database.
    const ow::ui::XpGainView raf{.total = 300, .type = 1, .recruitAFriend = true};
    CHECK(one(ow::ui::xpGainLines(world, raf)) == "0x21 COMBATLOG_XPGAIN_QUEST(300|+200|)");
    // A kill while our player is not there prints nothing.
    world.self = 0x99;
    CHECK(ow::ui::xpGainLines(world, kill(100, 1.0f)).empty());
}

TEST_CASE("log lines: an item push is a loot line once its record is in") {
    const LogWorld world;
    CHECK(pushed(world, push(kPlayer, 0, 0, 1)) == std::format("0x1b LOOT_ITEM_SELF({})", kLinenLink));
    CHECK(pushed(world, push(kPlayer, 1, 0, 5)) ==
          std::format("0x1b LOOT_ITEM_PUSHED_SELF_MULTIPLE({}|5)", kLinenLink));
    CHECK(pushed(world, push(kPlayer, 1, 1, 1)) == std::format("0x1b LOOT_ITEM_CREATED_SELF({})", kLinenLink));
    // A party member's loot and craft are shown with their name; what an NPC gave them is not.
    CHECK(pushed(world, push(kFriend, 0, 0, 2)) == std::format("0x1b LOOT_ITEM_MULTIPLE(Owtwo|{}|2)", kLinenLink));
    CHECK(pushed(world, push(kFriend, 1, 1, 1)) == std::format("0x1b CREATED_ITEM(Owtwo|{})", kLinenLink));
    CHECK(pushed(world, push(kFriend, 1, 0, 1)) == "none");
    auto quiet = push(kPlayer, 0, 0, 1);
    quiet.showInChat = 0;
    CHECK(pushed(world, quiet) == "none");
    // Without the item's record the line waits, as the client's query callback does.
    auto unknown = push(kPlayer, 0, 0, 1);
    unknown.itemEntry = 4306;
    CHECK(pushed(world, unknown) == "waits");
}

TEST_CASE("log lines: an item push's ITEM_PUSH bag, icon, sound and tutorial") {
    const LogWorld world;
    auto p = push(kPlayer, 0, 0, 1);
    p.bag = 3;
    p.slot = 7;
    auto effects = ow::ui::itemPushEffects(world, p);
    CHECK(effects.self);
    CHECK(effects.bag == 4); // bag + 1
    CHECK(effects.icon == "Interface\\Icons\\INV_Icon_Default");
    CHECK(effects.soundDisplayId == 0);
    CHECK(effects.tutorials == std::vector<std::uint8_t>{7});

    // Bag 0xFF is the backpack, except for slots 0x56..0x75, which are the keyring (-2).
    p.bag = 0xFF;
    p.slot = 0x56;
    effects = ow::ui::itemPushEffects(world, p);
    CHECK(effects.bag == -2);
    CHECK(effects.tutorials == (std::vector<std::uint8_t>{7, 0x31}));
    p.slot = 0x55;
    effects = ow::ui::itemPushEffects(world, p);
    CHECK(effects.bag == 0);
    CHECK(effects.tutorials == std::vector<std::uint8_t>{7});

    // Without the item's record there is nothing to signal, just as for the chat line.
    p.itemEntry = 999;
    effects = ow::ui::itemPushEffects(world, p);
    CHECK_FALSE(effects.self);
    CHECK(effects.icon.empty());
    CHECK(effects.tutorials.empty());
}

TEST_CASE("log lines: an item push's remaining tutorial conditions") {
    LogWorld world;
    auto p = push(kPlayer, 0, 0, 1);
    auto& linen = world.items.at(kLinen);

    linen.itemClass = 1;
    CHECK(ow::ui::itemPushEffects(world, p).tutorials == (std::vector<std::uint8_t>{7, 9}));

    // Consumables (class 0, subclass 4 or 5) never flag 8, even with an untriggered spell; others do.
    linen.itemClass = 0;
    linen.subClass = 4;
    linen.spells[0].id = 99;
    CHECK(ow::ui::itemPushEffects(world, p).tutorials == std::vector<std::uint8_t>{7});
    linen.subClass = 6;
    CHECK(ow::ui::itemPushEffects(world, p).tutorials == (std::vector<std::uint8_t>{7, 8}));
    linen.itemClass = 1;
    linen.spells[0].trigger = 1;
    CHECK(ow::ui::itemPushEffects(world, p).tutorials == (std::vector<std::uint8_t>{7, 9}));
    linen.itemClass = 0;
    linen.spells[0] = {};

    // 0x17 needs both the 0x37 tutorial bit and an inventory type whose DAT_00A2D288 mask has a bit set.
    world.tutorialBits[0x37 / 32] = 1U << (0x37 % 32);
    linen.inventoryType = 1; // mask 1: bit 0
    CHECK(ow::ui::itemPushEffects(world, p).tutorials == (std::vector<std::uint8_t>{7, 0x17}));
    linen.inventoryType = 0; // the only zero mask in the table
    CHECK(ow::ui::itemPushEffects(world, p).tutorials == std::vector<std::uint8_t>{7});
    world.tutorialBits = {};

    // The item-entry check and the weapon's 0x2B arm; the latter applies to another player's push too.
    world.items.emplace(0x1B24, linen);
    p.itemEntry = 0x1B24;
    CHECK(ow::ui::itemPushEffects(world, p).tutorials == (std::vector<std::uint8_t>{7, 0x1E}));
    world.items.at(0x1B24).itemClass = 2;
    world.items.at(0x1B24).subClass = 0x13;
    auto effects = ow::ui::itemPushEffects(world, p);
    CHECK(effects.tutorials == (std::vector<std::uint8_t>{7, 0x1E, 0x2B}));
    p.player = kFriend;
    effects = ow::ui::itemPushEffects(world, p);
    CHECK_FALSE(effects.self);
    CHECK(effects.bag == 0); // ITEM_PUSH is only signalled for the player
    CHECK(effects.soundDisplayId == 0);
    CHECK(effects.tutorials == std::vector<std::uint8_t>{0x2B});
}

TEST_CASE("log lines: a formatted line fires its chat type's event with the filled GlobalStrings text") {
    const LogWorld world;
    const auto lines = ow::ui::xpGainLines(world, kill(125, 1.25f));
    REQUIRE(lines.size() == 1);
    std::string event;
    CHECK(firedText(world, lines[0], "COMBATLOG_XPGAIN_FIRSTPERSON_GROUP",
                    "%s dies, you gain %d experience. (+%d group bonus)",
                    event) == "Young Wolf dies, you gain 125 experience. (+25 group bonus)");
    CHECK(event == "CHAT_MSG_COMBAT_XP_GAIN");
}

TEST_CASE("log lines: the rested bonus and a discovered area, from the client's tables" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    LogWorld world;
    world.db = &db;
    // Rest state 1 (PLAYER_BYTES_2's top byte) is Exhaustion.dbc's "Rested", factor 2: 100 of the 200 are its bonus.
    world.manager.find(kPlayer)->setField(uf::PLAYER_BYTES_2, 1U << 24U);
    auto rested = kill(200, 1.0f);
    rested.base = 100;
    CHECK(one(ow::ui::xpGainLines(world, rested)) == "0x21 COMBATLOG_XPGAIN_EXHAUSTION1(Young Wolf|200|+100|Rested)");
    // ... in a group: the base of 125 at 1.25 is 100 alone, 25 the group's.
    auto grouped = kill(250, 1.25f);
    grouped.base = 125;
    CHECK(one(ow::ui::xpGainLines(world, grouped)) ==
          "0x21 COMBATLOG_XPGAIN_EXHAUSTION1_GROUP(Young Wolf|250|+125|Rested|25)");
    // Rest state 2, "Normal", has factor 1: no bonus to show.
    world.manager.find(kPlayer)->setField(uf::PLAYER_BYTES_2, 2U << 24U);
    CHECK(one(ow::ui::xpGainLines(world, kill(100, 1.0f))) == "0x21 COMBATLOG_XPGAIN_FIRSTPERSON(Young Wolf|100)");

    // AreaTable 87 is Goldshire.
    auto found = ow::ui::explorationLines(world, 87, 40);
    REQUIRE(found.size() == 2);
    CHECK(found[0].origin == ChatLineView::Origin::ChatError);
    CHECK(found[0].infoMessage);
    CHECK(show(found[0]) == "0x0 ERR_ZONE_EXPLORED(Goldshire)");
    CHECK(found[1].errorInChat);
    CHECK(show(found[1]) == "0x0 ERR_ZONE_EXPLORED_XP(Goldshire|40)");
    // PLAYER_FLAGS_NO_XP_GAIN keeps the xp line away; no xp has none; an unknown area has neither.
    world.manager.find(kPlayer)->setField(uf::PLAYER_FLAGS, 0x02000000U);
    CHECK(ow::ui::explorationLines(world, 87, 40).size() == 1);
    world.manager.find(kPlayer)->setField(uf::PLAYER_FLAGS, 0U);
    CHECK(ow::ui::explorationLines(world, 87, 0).size() == 1);
    CHECK(ow::ui::explorationLines(world, 999999, 40).empty());
}

namespace {

// LogWorld with the name cache's names, which the roll lines read (GameWorld::playerName).
struct RollWorld : LogWorld {
    std::string_view playerName(std::uint64_t guid) const override {
        const auto it = names.find(guid);
        return it != names.end() ? std::string_view(it->second) : std::string_view{};
    }
};

std::string rollLine(const RollWorld& world, ow::ui::LootRollNoticeView n, bool spam = true) {
    n.itemId = kLinen;
    const auto lines = ow::ui::lootRollLines(world, n, spam);
    return lines.empty() ? std::string("none") : one(lines);
}

} // namespace

TEST_CASE("roll lines: the LOOT_ROLL_* key and arguments by whose roll, its type and number (0x006FA840)") {
    const RollWorld world;
    using Kind = ow::ui::LootRollNoticeView::Kind;
    const std::string link = "|cffffffff|Hitem:2589:0:0:0:0:0:0:0:10|h[Linen Cloth]|h|r";
    const auto roll = [](std::uint64_t who, std::int8_t number, std::uint8_t type, bool autoPass = false) {
        return ow::ui::LootRollNoticeView{
            .kind = Kind::Roll,
            .player = who,
            .number = number,
            .type = type,
            .autoPass = autoPass,
        };
    };
    // A choice: number -128, type 0 pass / 2 greed / 3 disenchant; need chosen is number 0, type 0 (AzerothCore's
    // Group::CountRollVote).
    CHECK(rollLine(world, roll(kFriend, -128, 0)) == "0x1b LOOT_ROLL_PASSED(Owtwo|" + link + ")");
    CHECK(rollLine(world, roll(kPlayer, -128, 0)) == "0x1b LOOT_ROLL_PASSED_SELF(" + link + ")");
    CHECK(rollLine(world, roll(kFriend, -128, 2)) == "0x1b LOOT_ROLL_GREED(Owtwo|" + link + ")");
    CHECK(rollLine(world, roll(kPlayer, -128, 3)) == "0x1b LOOT_ROLL_DISENCHANT_SELF(" + link + ")");
    CHECK(rollLine(world, roll(kFriend, 0, 0)) == "0x1b LOOT_ROLL_NEED(Owtwo|" + link + ")");
    CHECK(rollLine(world, roll(kPlayer, 0, 0)) == "0x1b LOOT_ROLL_NEED_SELF(" + link + ")");
    // A number: "Need Roll - %d for %s by %s", ours too.
    CHECK(rollLine(world, roll(kFriend, 94, 1)) == "0x1b LOOT_ROLL_ROLLED_NEED(94|" + link + "|Owtwo)");
    CHECK(rollLine(world, roll(kPlayer, 7, 2)) == "0x1b LOOT_ROLL_ROLLED_GREED(7|" + link + "|Owtest)");
    CHECK(rollLine(world, roll(kFriend, 12, 3)) == "0x1b LOOT_ROLL_ROLLED_DE(12|" + link + "|Owtwo)");
    // An automatic pass; the other player's names their sex (male here: no unit fields set).
    CHECK(rollLine(world, roll(kFriend, -128, 0, true)) == "0x1b LOOT_ROLL_PASSED_AUTO(Owtwo|" + link + ")");
    CHECK(rollLine(world, roll(kPlayer, -128, 0, true)) == "0x1b LOOT_ROLL_PASSED_SELF_AUTO(" + link + ")");
    // showLootSpam off: only our own automatic pass.
    CHECK(rollLine(world, roll(kFriend, 94, 1), false) == "none");
    CHECK(rollLine(world, roll(kPlayer, -128, 0), false) == "none");
    CHECK(rollLine(world, roll(kPlayer, -128, 0, true), false) == "0x1b LOOT_ROLL_PASSED_SELF_AUTO(" + link + ")");
}

TEST_CASE("roll lines: a win (0x006FB700) and everyone passing (0x006FB470)") {
    RollWorld world;
    using Kind = ow::ui::LootRollNoticeView::Kind;
    const std::string link = "|cffffffff|Hitem:2589:0:0:0:0:0:0:0:10|h[Linen Cloth]|h|r";
    const auto won = [](std::uint64_t who, std::uint8_t type) {
        return ow::ui::LootRollNoticeView{.kind = Kind::Won, .player = who, .number = 94, .type = type};
    };
    CHECK(rollLine(world, won(kPlayer, 1)) == "0x1b LOOT_ROLL_YOU_WON(" + link + ")");
    CHECK(rollLine(world, won(kFriend, 2)) == "0x1b LOOT_ROLL_WON(Owtwo|" + link + ")");
    CHECK(rollLine(world, won(kPlayer, 3), false) == "0x1b LOOT_ROLL_YOU_WON_NO_SPAM_DE(94|" + link + ")");
    CHECK(rollLine(world, won(kFriend, 1), false) == "0x1b LOOT_ROLL_WON_NO_SPAM_NEED(Owtwo|94|" + link + ")");
    CHECK(rollLine(world, won(kFriend, 0), false) == "none");
    CHECK(rollLine(world, {.kind = Kind::AllPassed}, false) == "0x1b LOOT_ROLL_ALL_PASSED(" + link + ")");
    world.items.clear(); // not cached: nothing yet
    CHECK(rollLine(world, won(kPlayer, 1)) == "none");
}
