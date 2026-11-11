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
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions

using ow::test::UiFixture;
using ow::ui::InputControl;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x21;

struct MoveWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::uint64_t targetGuid = 0;
    std::vector<std::string> done;

    MoveWorld() {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = kPlayer;
        create.objectType = ow::net::ObjectTypeId::Player;
        manager.apply(create);
        set(uf::UNIT_FIELD_HEALTH, 100);
    }
    void set(std::uint16_t field, std::uint32_t value) { manager.find(kPlayer)->setField(field, value); }

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return targetGuid; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& /*unit*/) const override { return {}; }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 4; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    bool clearTarget() override {
        done.emplace_back("clear target");
        return std::exchange(targetGuid, 0) != 0;
    }
    void requestStandState(std::uint8_t state) override { done.push_back("stand " + std::to_string(state)); }
    void followUnit(std::string_view text, std::optional<std::uint64_t> token) override {
        done.push_back("follow " + std::string(text) + " " + (token ? std::to_string(*token) : "name"));
    }
};

struct MoveUi : UiFixture {
    MoveWorld world;
    MoveUi() : UiFixture(ow::ui::kGameFrameTypes) {
        script->registerGameApi();
        script->environment.world = &world;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
    bool run(const std::string& code) { return vm.run(code, "test"); }
    InputControl& input() { return script->environment.input; }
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

// FrameXML's bindings: W runs MOVEFORWARD's MoveForwardStart on the press and MoveForwardStop on the release;
// Escape runs TOGGLEGAMEMENU, whose ToggleGameMenu clears the target first and opens the game menu after.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("movement: W and Escape through FrameXML's bindings" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    auto created = ow::ui::Interface::create(
        fs, {.game = true, .screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200.0f});
    REQUIRE(created.has_value());
    ow::ui::Interface& ui = **created;
    MoveWorld world;
    world.targetGuid = 0x99;
    ui.script().environment.world = &world;
    ow::ui::LoadLog log;
    REQUIRE(ui.load("Interface\\FrameXML\\FrameXML.toc", log));
    REQUIRE(ui.loadBindings());
    ui.enterWorld();
    const auto errors = ui.vm().errors().size();
    const auto any = [](std::string_view) { return true; };
    const InputControl& input = ui.script().environment.input;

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
    for (auto i = errors; i < ui.vm().errors().size(); ++i) {
        MESSAGE(ui.vm().errors()[i]);
    }
    CHECK(ui.vm().errors().size() == errors);
}

// NOLINTEND(readability-function-cognitive-complexity)
