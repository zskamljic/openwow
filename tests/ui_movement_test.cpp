/// @file ui_movement_test.cpp
/// The movement keys through the bindings (T-0341): the input control's flag word (0x005FA170, 0x005FA450), a
/// pressed key's names with fewer modifiers (0x005622E0), the movement functions of table 0x00AD1938 and the stand
/// and target functions, and FrameXML's MOVEFORWARD and TOGGLEGAMEMENU. docs/re/bindings.md.
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/ui/bindings.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/input_control.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/load_log.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using ow::test::UiFixture;
using ow::ui::InputControl;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x21;
constexpr ow::net::Vec3 kOrigin{.x = 0, .y = 0, .z = 0};

struct MoveWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::uint64_t targetGuid = 0;
    std::vector<std::string> done;

    std::map<std::uint64_t, std::string> names;
    std::map<std::uint64_t, int> reactions; // our reaction to a unit; friendly (4) when absent
    std::vector<std::string> targetCalls;   // TargetNearest*/TargetLast* (T-0532)

    MoveWorld() {
        add(kPlayer, ow::net::ObjectTypeId::Player, kOrigin, "Me");
        set(uf::UNIT_FIELD_HEALTH, 100);
    }
    void set(std::uint16_t field, std::uint32_t value) { manager.find(kPlayer)->setField(field, value); }
    // A living unit (OBJECT_FIELD_TYPE 0x19 for a player, 9 for a creature) at `at`, named `name`.
    ow::object::Object& add(std::uint64_t guid, ow::net::ObjectTypeId type, ow::net::Vec3 at, std::string name) {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = guid;
        create.objectType = type;
        create.movement.emplace().position = at;
        manager.apply(create);
        auto& o = *manager.find(guid);
        o.setField(uf::OBJECT_FIELD_TYPE, type == ow::net::ObjectTypeId::Player ? 0x19 : 0x9);
        o.setField(uf::UNIT_FIELD_HEALTH, 100);
        names[guid] = std::move(name);
        return o;
    }

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return targetGuid; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& unit) const override {
        const auto it = names.find(unit.guid());
        return it != names.end() ? std::string_view(it->second) : std::string_view();
    }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& other) const override {
        const auto it = reactions.find(other.guid());
        return it != reactions.end() ? it->second : 4;
    }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    bool clearTarget() override {
        done.emplace_back("clear target");
        return std::exchange(targetGuid, 0) != 0;
    }
    void requestStandState(std::uint8_t state) override { done.push_back("stand " + std::to_string(state)); }
    float cameraTurn = 0.0f;
    void turnCamera(float radians) override { cameraTurn += radians; }
    void setTarget(std::uint64_t guid) override { targetGuid = guid; }
    void targetNearest(int mode, bool reverse) override {
        targetCalls.emplace_back("nearest " + std::to_string(mode) + (reverse ? " reverse" : " forward"));
    }
    void targetLastTarget() override { targetCalls.emplace_back("last target"); }
    void targetLastEnemy() override { targetCalls.emplace_back("last enemy"); }
    void targetLastFriend() override { targetCalls.emplace_back("last friend"); }
    void followUnit(std::string_view text, std::optional<std::uint64_t> token) override {
        done.push_back("follow " + std::string(text) + " " + (token ? std::to_string(*token) : "name"));
    }
};

struct MoveUi : UiFixture {
    MoveWorld world;
    MoveUi() : UiFixture(ow::ui::kGameFrameTypes) {
        script->registerGameApi();
        script->environment().world = &world;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
    bool run(const std::string& code) { return vm.run(code, "test"); }
    InputControl& input() { return script->environment().input; }
};

} // namespace

TEST_CASE("input control: the flag word's set and clear (0x005FA170, 0x005FA450)") {
    InputControl c;
    CHECK(c.set(InputControl::kTurnLeft));
    CHECK_FALSE(c.set(InputControl::kTurnLeft));                            // already set: nothing to do
    CHECK_FALSE(c.set(InputControl::kTurnLeft | InputControl::kTurnRight)); // one of them is set: refused whole
    CHECK_FALSE(c.has(InputControl::kTurnRight));
    CHECK(c.clear(InputControl::kTurnLeft | InputControl::kTurnRight)); // one of them is set: both cleared
    CHECK(c.flags() == 0);
    CHECK_FALSE(c.clear(InputControl::kTurnLeft));

    // Forward or backward stops the autorun; strafing does not.
    CHECK(c.set(InputControl::kAutoRun));
    CHECK(c.set(InputControl::kStrafeLeft));
    CHECK(c.has(InputControl::kAutoRun));
    CHECK(c.set(InputControl::kBackward));
    CHECK_FALSE(c.has(InputControl::kAutoRun));

    // Both mouse buttons coming down stop it too, but not a button pressed while the other is already down.
    InputControl m;
    m.set(InputControl::kAutoRun);
    m.set(InputControl::kRightButton);
    CHECK(m.has(InputControl::kAutoRun));
    m.set(InputControl::kLeftButton);
    CHECK_FALSE(m.has(InputControl::kAutoRun));
}

TEST_CASE("bindings: a pressed key runs its name with fewer modifiers (0x005622E0)") {
    ow::ui::Bindings b;
    REQUIRE(b.loadXml(R"(<Bindings>
        <Binding name="A">a()</Binding><Binding name="B">b()</Binding><Binding name="C">c()</Binding>
    </Bindings>)"));
    b.loadWtf("bind W A\nbind SHIFT-W B\nbind CTRL-SHIFT-1 A\nbind ALT-1 B\nbind ALT-SHIFT-2 A\nbind SHIFT-2 B\n"
              "bind - C\nbind Q NOSUCHCOMMAND\n");
    CHECK(b.resolve("W") == "W");
    CHECK(b.resolve("SHIFT-W") == "SHIFT-W");
    CHECK(b.resolve("CTRL-W") == "W");
    CHECK(b.resolve("ALT-CTRL-W") == "W");
    // Three modifiers: both of CTRL-SHIFT (mask 6) come before ALT alone (mask 1).
    CHECK(b.resolve("ALT-CTRL-SHIFT-1") == "CTRL-SHIFT-1");
    // ALT-SHIFT (mask 5) comes before SHIFT alone (mask 4).
    CHECK(b.resolve("ALT-CTRL-SHIFT-2") == "ALT-SHIFT-2");
    CHECK(b.resolve("CTRL-2") == std::nullopt);
    // The minus key is a key, not a modifier.
    CHECK(b.resolve("-") == "-");
    CHECK(b.resolve("SHIFT--") == "-");
    CHECK(b.resolve("Q") == std::nullopt); // bound to no command Bindings.xml has
    CHECK(b.resolve("") == std::nullopt);
}

TEST_CASE("movement: the Start and Stop functions set and clear the input control's bits") {
    MoveUi ui;
    REQUIRE(ui.run("MoveForwardStart(); TurnLeftStart(); StrafeRightStart(); PitchUpStart()"));
    CHECK(ui.input().flags() ==
          (InputControl::kForward | InputControl::kTurnLeft | InputControl::kStrafeRight | InputControl::kPitchUp));
    REQUIRE(ui.run("MoveForwardStop(); TurnLeftStop(); StrafeRightStop(); PitchUpStop()"));
    CHECK(ui.input().flags() == 0);
    REQUIRE(ui.run("MoveBackwardStart(); TurnRightStart(); StrafeLeftStart(); PitchDownStart()"));
    CHECK(ui.input().flags() ==
          (InputControl::kBackward | InputControl::kTurnRight | InputControl::kStrafeLeft | InputControl::kPitchDown));
    REQUIRE(ui.run("MoveBackwardStop(); TurnRightStop(); StrafeLeftStop(); PitchDownStop()"));
    CHECK(ui.input().flags() == 0);

    REQUIRE(ui.run("JumpOrAscendStart()"));
    CHECK(ui.input().has(InputControl::kAscend));
    REQUIRE(ui.run("AscendStop()"));
    CHECK(ui.input().flags() == 0);

    REQUIRE(ui.run("ToggleAutoRun()"));
    CHECK(ui.input().has(InputControl::kAutoRun));
    REQUIRE(ui.run("ToggleAutoRun()"));
    CHECK_FALSE(ui.input().has(InputControl::kAutoRun));
    REQUIRE(ui.run("ToggleAutoRun(); MoveForwardStart()")); // forward ends the autorun
    CHECK(ui.input().flags() == InputControl::kForward);
}

TEST_CASE("camera: FlipCameraYaw turns the camera by degrees (0x005FF2C0)") {
    // orig: adds degrees * 0x009E2B40 (pi/180) to the camera's +0x12C; checked against the original in T-0526: after
    // FlipCameraYaw(90) facing north both clients look from the east (+0x12C read back as 1.5707964).
    MoveUi ui;
    REQUIRE(ui.run("FlipCameraYaw(90) FlipCameraYaw(-45)"));
    CHECK(ui.world.cameraTurn == doctest::Approx(std::numbers::pi_v<float> / 4.0f));
    CHECK(ui.eval("out = select(2, pcall(FlipCameraYaw))") == "Usage: FlipCameraYaw(degrees)");
}

TEST_CASE("targeting: TargetUnit takes a token or a name of a unit we have (0x00525A30)") {
    // Seen in the original (T-0523): TargetUnit('player') makes us our target, so our own combat-log entries carry the
    // target flag 0x10000.
    MoveUi ui;
    REQUIRE(ui.run("TargetUnit('player')"));
    CHECK(ui.world.targetGuid == kPlayer);
    ui.world.targetGuid = 0;
    REQUIRE(ui.run("TargetUnit('nobody')"));
    CHECK(ui.world.targetGuid == 0);
}

TEST_CASE("targeting: TargetUnit finds a creature by name (0x00525A30, T-0532)") {
    MoveUi ui;
    ui.world.add(0x42, ow::net::ObjectTypeId::Unit, {.x = 2.0f, .y = 0.0f, .z = 0.0f}, "Stormwind Guard");
    REQUIRE(ui.run("TargetUnit('Stormwind Guard')"));
    CHECK(ui.world.targetGuid == 0x42);
    // Its second argument goes through the client's FUN_00815500: strings are flags too.
    ui.world.targetGuid = 0;
    REQUIRE(ui.run("TargetUnit('Stormwind Guard', '1')"));
    CHECK(ui.world.targetGuid == 0x42);
    // With no name, the client resolves the empty token as "target".
    ui.world.targetGuid = 0x42;
    REQUIRE(ui.run("TargetUnit()"));
    CHECK(ui.world.targetGuid == 0x42);
}

TEST_CASE("targeting: the TargetNearest* and TargetLast* globals (T-0532)") {
    MoveUi ui;
    REQUIRE(ui.run([&] {
        std::string code;
        for (const char* name :
             {"TargetNearest", "TargetNearestEnemy", "TargetNearestEnemyPlayer", "TargetNearestFriend",
              "TargetNearestFriendPlayer", "TargetNearestPartyMember", "TargetNearestRaidMember", "TargetLastTarget",
              "TargetLastEnemy", "TargetLastFriend"}) {
            code += name;
            code += "() ";
        }
        return code;
    }()));
    CHECK(ui.world.targetCalls ==
          std::vector<std::string>{"nearest 0 forward", "nearest 1 forward", "nearest 2 forward", "nearest 3 forward",
                                   "nearest 4 forward", "nearest 5 forward", "nearest 6 forward", "last target",
                                   "last enemy", "last friend"});
    ui.world.targetCalls.clear();
    // A number, a boolean and a string all count as reverse, as in FUN_00815500.
    REQUIRE(ui.run("TargetNearestEnemy(1) TargetNearestFriend(true) TargetNearestRaidMember('yes')"));
    CHECK(ui.world.targetCalls ==
          std::vector<std::string>{"nearest 1 reverse", "nearest 3 reverse", "nearest 6 reverse"});
}

TEST_CASE("movement: ToggleRun walks a living player (0x005FAAE0)") {
    MoveUi ui;
    REQUIRE(ui.run("ToggleRun()"));
    CHECK(ui.input().walking());
    REQUIRE(ui.run("ToggleRun()"));
    CHECK_FALSE(ui.input().walking());
    ui.world.set(uf::UNIT_FIELD_HEALTH, 0); // dead: no toggle
    REQUIRE(ui.run("ToggleRun()"));
    CHECK_FALSE(ui.input().walking());
}

TEST_CASE("movement: SitStandOrDescendStart descends and sits or stands (0x0051B1D0)") {
    MoveUi ui;
    REQUIRE(ui.run("SitStandOrDescendStart()"));
    CHECK(ui.input().has(InputControl::kDescend));
    REQUIRE(ui.run("DescendStop()"));
    CHECK(ui.input().flags() == 0);
    ui.world.set(uf::UNIT_FIELD_BYTES_1, 1); // sitting
    REQUIRE(ui.run("SitStandOrDescendStart()"));
    CHECK(ui.world.done == std::vector<std::string>{"stand 1", "stand 0"});
}

TEST_CASE("movement: ClearTarget, SpellStopTargeting and UnitIsCharmed") {
    MoveUi ui;
    ui.world.targetGuid = 0x99;
    CHECK(ui.eval("out = tostring(ClearTarget())") == "1");
    CHECK(ui.eval("out = tostring(ClearTarget())") == "nil");
    CHECK(ui.eval("out = tostring(SpellStopTargeting())") == "nil"); // no cast waits for its target
    CHECK(ui.eval(R"(out = tostring(UnitIsCharmed("player")))") == "nil");
    ui.world.set(uf::UNIT_FIELD_CHARMEDBY, 0x42);
    CHECK(ui.eval(R"(out = tostring(UnitIsCharmed("player")))") == "1");
}

// FollowUnit hands the host the text and what it is as a token: a unit's guid, 0 for a token naming nothing
// ("target" without one), nothing for a name; no text is the target (orig: 0x005224C0 -> 0x00520190).
TEST_CASE("movement: FollowUnit resolves the token first") {
    MoveUi ui;
    ui.world.targetGuid = 0x99;
    REQUIRE(ui.run(R"(FollowUnit("player") FollowUnit("focus") FollowUnit("Bob") FollowUnit())"));
    CHECK(ui.world.done ==
          std::vector<std::string>{"follow player 33", "follow focus 0", "follow Bob name", "follow  153"});
}

// The name search (0x00520190 / 0x0051FFE0): the nearest object whose name starts with the text (all of it with the
// second argument), players we can assist before any unit, a dead unit 10000 behind the living, ourselves last.
TEST_CASE("movement: FollowUnit by name takes the nearest match") {
    using ow::net::ObjectTypeId;
    MoveUi ui;
    auto& w = ui.world;
    w.add(0x40, ObjectTypeId::Player, {.x = 30, .y = 0, .z = 0}, "Bobby");
    w.add(0x41, ObjectTypeId::Player, {.x = 10, .y = 0, .z = 0}, "Bob");
    w.add(0x42, ObjectTypeId::Unit, {.x = 2, .y = 0, .z = 0}, "Boar");
    w.add(0x43, ObjectTypeId::Unit, {.x = 5, .y = 0, .z = 0}, "Grunt");
    const auto follow = [&](const std::string& code) {
        w.done.clear();
        REQUIRE(ui.run(code));
        return w.done.at(0);
    };
    CHECK(follow(R"(FollowUnit("bob"))") == "follow bob 65");         // the nearer of Bob and Bobby
    CHECK(follow(R"(FollowUnit("Bo"))") == "follow Bo 65");           // players first: Bob, not the nearer Boar
    CHECK(follow(R"(FollowUnit("Bobby", 1))") == "follow Bobby 64");  // whole names only
    CHECK(follow(R"(FollowUnit("Bobb", 1))") == "follow Bobb name");  // no whole name is Bobb
    CHECK(follow(R"(FollowUnit("Grunt"))") == "follow Grunt 67");     // no player: any unit
    CHECK(follow(R"(FollowUnit("Nobody"))") == "follow Nobody name"); // nothing: the host's error
    CHECK(follow(R"(FollowUnit("M"))") == "follow M 33");             // only ourselves match

    // A dead player is no friend to follow (mode 3 wants health) but still a unit: the second pass finds it.
    w.manager.find(0x41)->setField(uf::UNIT_FIELD_HEALTH, 0);
    CHECK(follow(R"(FollowUnit("Bob"))") == "follow Bob 64"); // Bobby, the living one
    w.manager.find(0x40)->setField(uf::UNIT_FIELD_HEALTH, 0);
    CHECK(follow(R"(FollowUnit("Bob"))") == "follow Bob 65"); // both dead: the nearer, 10000 behind any living
    w.add(0x44, ObjectTypeId::Unit, {.x = 100, .y = 0, .z = 0}, "Bobcat");
    CHECK(follow(R"(FollowUnit("Bob"))") == "follow Bob 68"); // a living cat 100 yards off beats them (10000 > 100^2)
}

// CGUnit_C__CanAssist (0x007293D0, flag 0) as the name search's players pass uses it.
TEST_CASE("movement: the assist test") {
    using ow::net::ObjectTypeId;
    MoveWorld w;
    auto& self = *w.manager.find(kPlayer);
    self.setField(uf::UNIT_FIELD_FLAGS, 0x8); // a player: player-controlled
    auto& other = w.add(0x50, ObjectTypeId::Player, kOrigin, "Ally");
    other.setField(uf::UNIT_FIELD_FLAGS, 0x8);
    CHECK(ow::ui::canAssist(w, self, other));
    w.reactions[0x50] = 3; // neutral
    CHECK_FALSE(ow::ui::canAssist(w, self, other));
    w.reactions.clear();
    other.setField(uf::UNIT_FIELD_FLAGS, 0x8 | 0x02000000); // not selectable
    CHECK_FALSE(ow::ui::canAssist(w, self, other));
    other.setField(uf::UNIT_FIELD_FLAGS, 0x8 | 0x100); // immune to players
    CHECK_FALSE(ow::ui::canAssist(w, self, other));
    other.setField(uf::UNIT_FIELD_FLAGS, 0x8);

    // UNIT_FIELD_BYTES_2's second byte: free-for-all needs us free-for-all too; from a sanctuary, no PvP-flagged one.
    other.setField(uf::UNIT_FIELD_BYTES_2, 0x0400);
    CHECK_FALSE(ow::ui::canAssist(w, self, other));
    self.setField(uf::UNIT_FIELD_BYTES_2, 0x0400);
    CHECK(ow::ui::canAssist(w, self, other));
    self.setField(uf::UNIT_FIELD_BYTES_2, 0x0800);
    other.setField(uf::UNIT_FIELD_BYTES_2, 0x0100);
    CHECK_FALSE(ow::ui::canAssist(w, self, other));
    other.setField(uf::UNIT_FIELD_BYTES_2, 0x0900);
    CHECK(ow::ui::canAssist(w, self, other));
    self.setField(uf::UNIT_FIELD_BYTES_2, 0);
    other.setField(uf::UNIT_FIELD_BYTES_2, 0);

    // In a duel, only our side of it.
    other.setField(uf::PLAYER_DUEL_TEAM, 2);
    other.setField(uf::PLAYER_DUEL_ARBITER, 0x77);
    CHECK_FALSE(ow::ui::canAssist(w, self, other));
    self.setField(uf::PLAYER_DUEL_TEAM, 2);
    self.setField(uf::PLAYER_DUEL_ARBITER, 0x77);
    CHECK(ow::ui::canAssist(w, self, other));

    // An NPC that is not PvP-flagged: a player cannot assist it (without the creature type flags).
    auto& npc = w.add(0x51, ObjectTypeId::Unit, kOrigin, "Guard");
    CHECK_FALSE(ow::ui::canAssist(w, self, npc));
    npc.setField(uf::UNIT_FIELD_BYTES_2, 0x0100);
    CHECK(ow::ui::canAssist(w, self, npc));
}

// FrameXML's bindings: W runs MOVEFORWARD's MoveForwardStart on the press and MoveForwardStop on the release;
// Escape runs TOGGLEGAMEMENU, whose ToggleGameMenu clears the target first and opens the game menu after.
TEST_CASE("movement: W and Escape through FrameXML's bindings" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    auto created = ow::ui::Interface::create(
        fs, {.game = true, .screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200.0f});
    REQUIRE(created.has_value());
    ow::ui::Interface& ui = **created;
    MoveWorld world;
    world.targetGuid = 0x99;
    ui.script().environment().world = &world;
    ow::ui::LoadLog log;
    REQUIRE(ui.load("Interface\\FrameXML\\FrameXML.toc", log));
    REQUIRE(ui.loadBindings());
    ui.enterWorld();
    const auto errors = ui.vm().errorCount();
    const auto any = [](std::string_view) { return true; };
    const InputControl& input = ui.script().environment().input;

    CHECK(ui.bindings().resolve("SHIFT-W") == "W");
    CHECK(ui.runBinding("W", true, any));
    CHECK(input.flags() == InputControl::kForward);
    CHECK(ui.runBinding("W", false, any));
    CHECK(input.flags() == 0);
    CHECK(ui.runBinding("SPACE", true, any));
    CHECK(input.has(InputControl::kAscend));
    CHECK(ui.runBinding("SPACE", false, any));
    CHECK(input.flags() == 0);

    ow::ui::Frame* menu = ui.registry().findFrame("GameMenuFrame");
    REQUIRE(menu != nullptr);
    CHECK_FALSE(menu->visible());
    CHECK(ui.runBinding("ESCAPE", true, any)); // the target goes first
    CHECK(world.targetGuid == 0);
    CHECK_FALSE(menu->visible());
    CHECK(ui.runBinding("ESCAPE", true, any)); // then the menu opens
    CHECK(menu->visible());
    CHECK(ui.runBinding("ESCAPE", true, any)); // and closes again
    CHECK_FALSE(menu->visible());
    if (ui.vm().errorCount() != errors) {
        MESSAGE(ui.vm().errors().back());
    }
    CHECK(ui.vm().errorCount() == errors);
}
