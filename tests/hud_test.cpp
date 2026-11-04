// What the HUD says (T-0138): combat text, chat lines, unit frame numbers, and the unattended run's
// schedule. The drawing itself needs a GPU and stays untested; these are its rules.

#include "ow/app/hud_text.hpp"
#include "ow/app/palette.hpp"
#include "ow/app/scripted_run.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

#include <string>
#include <utility>

using namespace ow::app;
namespace uf = ow::net::uf;
using ow::object::Object;

TEST_CASE("hud: combat text words, numbers and colours") {
    constexpr std::uint64_t kSelf = 1, kWolf = 2;
    ow::client::CombatEvent const dodge{.attacker = kSelf, .target = kWolf, .victimState = 2};
    const auto dodged = combatText(dodge, kSelf);
    CHECK(dodged.text == "Dodge");
    CHECK(dodged.guid == kWolf);

    ow::client::CombatEvent hit{.attacker = kSelf, .target = kWolf, .damage = 7};
    CHECK(combatText(hit, kSelf).text == "7");
    const auto white = combatText(hit, kSelf).color;
    hit.crit = true;
    CHECK(combatText(hit, kSelf).color != white);

    ow::client::CombatEvent const bitten{.attacker = kWolf, .target = kSelf, .damage = 3};
    CHECK(combatText(bitten, kSelf).color != white); // what we take is red

    // A partial block still dealt damage: the number, not the word.
    ow::client::CombatEvent const blocked{.attacker = kSelf, .target = kWolf, .damage = 4, .victimState = 4};
    CHECK(combatText(blocked, kSelf).text == "4");

    ow::client::CombatEvent const heal{.attacker = kSelf, .target = kSelf, .damage = 30, .heal = true};
    CHECK(combatText(heal, kSelf).text == "+30");
    // A power gain is a "+N" in the heal's colour too.
    const ow::client::CombatEvent rage{.attacker = kSelf, .target = kSelf, .damage = 90, .energize = true};
    CHECK(combatText(rage, kSelf).text == "+90");
    CHECK(combatText(rage, kSelf).color == combatText(heal, kSelf).color);

    const auto refused = swingErrorText(ow::net::SwingError::NotInRange);
    CHECK(refused.text == "Out of range");
    CHECK(refused.guid == 0); // over us
}

namespace {

ow::client::Session::ChatLine chatLine(std::uint64_t sender, ow::net::ChatType type, std::string name, std::string text,
                                       bool notification = false) {
    ow::client::Session::ChatLine line;
    line.sender = sender;
    line.type = type;
    line.senderName = std::move(name);
    line.text = std::move(text);
    line.notification = notification;
    return line;
}

} // namespace

TEST_CASE("hud: chat lines are built once, with the client's codes stripped") {
    using ow::net::ChatType;
    const auto server =
        ChatEntry::from(chatLine(0, ChatType::System, {}, "running |cff4CFF00AutoBalance |rmodule.", true), 1);
    CHECK(server.line == "[server] running AutoBalance module.");
    CHECK(server.color == palette::kGold);

    auto say = ChatEntry::from(chatLine(5, ChatType::Say, {}, "hi"), 1);
    CHECK(say.needsName()); // SMSG_MESSAGECHAT carries no name for a say
    CHECK(say.line == "hi");
    say.setName("Owtwo");
    CHECK_FALSE(say.needsName());
    CHECK(say.line == "Owtwo: hi");

    CHECK(ChatEntry::from(chatLine(5, ChatType::Whisper, "Owtwo", "psst"), 1).line == "Owtwo whispers: psst");
    CHECK(ChatEntry::from(chatLine(1, ChatType::WhisperInform, "Owtwo", "hey"), 1).line == "to Owtwo: hey");
}

TEST_CASE("hud: unit frame numbers") {
    UnitTextBuffer buf;
    CHECK(levelText(12, 0, buf) == "12");
    CHECK(levelText(12, 1, buf) == "12+"); // elite
    CHECK(levelText(63, 3, buf) == "??");  // boss

    Object warrior(1, ow::object::ObjectTypeId::Player);
    warrior.applyValues({{uf::UNIT_FIELD_HEALTH, 80},
                         {uf::UNIT_FIELD_MAXHEALTH, 100},
                         {uf::UNIT_FIELD_BYTES_0, 1u << 24}, // power type 1: rage
                         {uf::UNIT_FIELD_POWER2, 235},
                         {uf::UNIT_FIELD_MAXPOWER2, 1000}});
    CHECK(healthText(warrior, buf) == "80 / 100");
    const auto rage = powerShown(warrior);
    REQUIRE(rage);
    CHECK(rage->type == 1);     // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 97.
    CHECK(rage->current == 23); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 97.
    CHECK(rage->max == 100);    // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 97.

    warrior.applyValues({{uf::UNIT_FIELD_HEALTH, 0}});
    CHECK(healthText(warrior, buf) == "Dead");

    Object rabbit(2, ow::object::ObjectTypeId::Unit); // no power at all
    CHECK_FALSE(powerShown(rabbit));
}

// The client extrapolates from the start packet (Script_GetMirrorTimerProgress 0x00517AA0); the bar
// clamps, and a paused timer holds still (MirrorTimerFrame_OnUpdate).
TEST_CASE("hud: mirror timers run from their start, clamp and hold while paused") {
    using ow::client::MirrorTimer;
    const MirrorTimer breath{.value = 60000, .max = 60000, .scale = -1, .startedAt = 1000};
    CHECK(breath.progressAt(1000) == 60000);
    CHECK(breath.progressAt(31000) == 30000);
    CHECK(mirrorTimerFill(breath, 31000) == doctest::Approx(0.5f));
    CHECK(breath.progressAt(91000) == -30000);     // the client does not clamp ...
    CHECK(mirrorTimerFill(breath, 91000) == 0.0f); // ... the status bar does

    const MirrorTimer refill{.value = 30000, .max = 60000, .scale = 10, .startedAt = 0};
    CHECK(mirrorTimerFill(refill, 1500) == doctest::Approx(0.75f));
    CHECK(mirrorTimerFill(refill, 9000) == 1.0f);

    MirrorTimer paused = breath;
    paused.paused = true;
    CHECK(paused.progressAt(31000) == 60000);

    CHECK(mirrorTimerName(1) == "BREATH");
    CHECK(mirrorTimerName(7) == "UNKNOWN");
    CHECK(mirrorTimerLabelKey(0) == "EXHAUSTION_LABEL");
    CHECK(mirrorTimerColor(1).b == 1.0f);
}

TEST_CASE("hud: the unattended run fires each key once, --cast-every again and again") {
    Options o;
    o.tabAfter = 2.0f;
    o.attackAfter = 3.0f;
    o.castEvery = 4.0f;
    o.sayText = "hello";
    o.autoDelay = 1.0f;
    o.face = 90.0f;
    ScriptedRun run(o);

    auto due = run.due(0.5f);
    CHECK_FALSE((due.tab || due.attackNearest || due.castSlot || due.speak));
    due = run.due(1.0f);
    CHECK(due.speak);
    CHECK_FALSE(run.due(1.5f).speak); // once
    due = run.due(3.0f);
    CHECK(due.tab);
    CHECK(due.attackNearest);
    CHECK_FALSE(run.due(3.1f).tab);
    CHECK(run.due(4.0f).castSlot);
    CHECK_FALSE(run.due(7.9f).castSlot);
    CHECK(run.due(8.0f).castSlot);
    CHECK_FALSE(run.due(100.0f).releaseSpirit); // not asked for

    CHECK(run.faceOnce() == 90.0f);
    CHECK_FALSE(run.faceOnce());

    const Options quiet;
    ScriptedRun silent(quiet); // nothing to say: nothing due
    CHECK_FALSE(silent.due(10.0f).speak);
}
