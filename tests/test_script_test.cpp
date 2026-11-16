// The Lua test script (T-0444): sleep, the actions each frame hands over, held keys, errors.

#include "ow/app/test_script.hpp"

#include <doctest/doctest.h>

#include <string>

using ow::app::TestScript;

namespace {

// The texts of one kind of call (say, key, ...), in order.
template <class Call> std::vector<std::string> texts(const TestScript::Actions& a) {
    std::vector<std::string> out;
    for (const auto& c : a.all<Call>()) {
        if constexpr (requires { c.text; }) {
            out.push_back(c.text);
        } else {
            out.push_back(c.name);
        }
    }
    return out;
}

} // namespace

TEST_CASE("test script: actions come on the frame they are called, sleep waits for the frame time") {
    auto script = TestScript::load(R"(
        say(".revive")
        cast(10)
        sleep(1.5)
        hover(0.5, 0.62)
        click(0.25, 0.75)
        key("SHIFT-2")
        sleep(0)
        screenshot("a.ppm")
        tab() tab()
        quit()
    )",
                                   "t1");
    REQUIRE(script);
    auto a = script->step(0.0f);
    CHECK(texts<TestScript::Say>(a) == std::vector<std::string>{".revive"});
    REQUIRE(a.all<TestScript::Cast>().size() == 1);
    CHECK(a.all<TestScript::Cast>()[0].spell == 10u);
    CHECK(a.all<TestScript::Hover>().empty());
    CHECK(script->step(1.4f).calls.empty()); // still asleep
    a = script->step(1.5f);
    REQUIRE(a.all<TestScript::Hover>().size() == 1);
    CHECK(a.all<TestScript::Hover>()[0].at.y == doctest::Approx(0.62f));
    REQUIRE(a.all<TestScript::Click>().size() == 1);
    CHECK(texts<TestScript::Key>(a) == std::vector<std::string>{"SHIFT-2"});
    CHECK(a.screenshots.empty()); // sleep(0): the next frame
    a = script->step(1.51f);
    CHECK(a.screenshots == std::vector<std::string>{"a.ppm"});
    CHECK(a.all<TestScript::Press>() == std::vector<TestScript::Press>{TestScript::Press::Tab, TestScript::Press::Tab});
    CHECK(a.quit);
    CHECK(script->finished());
    CHECK_FALSE(script->error());
    CHECK_FALSE(script->step(5.0f).quit); // nothing once it has ended
}

TEST_CASE("test script: a loop with sleep repeats, time() counts from the start") {
    auto script = TestScript::load("while time() < 3 do slot(2) sleep(1) end", "t2");
    REQUIRE(script);
    int presses = 0;
    for (int frame = 0; frame < 20; ++frame) { // 0.25 s apart
        presses += static_cast<int>(script->step(static_cast<float>(frame) * 0.25f).all<TestScript::Slot>().size());
    }
    CHECK(presses == 3); // at 0, 1, 2
    CHECK(script->finished());
}

TEST_CASE("test script: movement keys are held until unheld") {
    auto script = TestScript::load(R"(hold("forward") hold("jump") sleep(1) unhold("jump"))", "t3");
    REQUIRE(script);
    (void)script->step(0.0f);
    CHECK(script->held().contains("forward"));
    CHECK(script->held().contains("jump"));
    (void)script->step(1.0f);
    CHECK(script->held().contains("forward"));
    CHECK_FALSE(script->held().contains("jump"));
}

TEST_CASE("test script: mistakes end it with the message") {
    CHECK_FALSE(TestScript::load("sleep(", "syntax"));
    CHECK_FALSE(TestScript::loadFile("/nonexistent/openwow.lua"));

    auto bad = TestScript::load(R"(hold("fly"))", "badkey");
    REQUIRE(bad);
    (void)bad->step(0.0f);
    CHECK(bad->finished());
    REQUIRE(bad->error());
    CHECK(bad->error()->find("movement key") != std::string::npos);

    auto range = TestScript::load("slot(13)", "range");
    REQUIRE(range);
    (void)range->step(0.0f);
    REQUIRE(range->error());

    auto boom = TestScript::load("error('boom')", "boom");
    REQUIRE(boom);
    (void)boom->step(0.0f);
    REQUIRE(boom->error());
    CHECK(boom->error()->find("boom") != std::string::npos);

    auto spin = TestScript::load("while true do end", "spin"); // never sleeps: stopped, not hung
    REQUIRE(spin);
    (void)spin->step(0.0f);
    REQUIRE(spin->error());
    CHECK(spin->error()->find("without sleep") != std::string::npos);
}

TEST_CASE("test script: set_action packs the slot as CMSG_SET_ACTION_BUTTON carries it") {
    auto script = TestScript::load("set_action(5, 128, 6948) whisper('Owtwo', 'psst') face(90)", "t5");
    REQUIRE(script);
    const auto a = script->step(0.0f);
    const auto set = a.all<TestScript::SetAction>();
    REQUIRE(set.size() == 1);
    CHECK(set[0].slot == 5);
    CHECK(set[0].action == 0x80001B24u);
    REQUIRE(a.all<TestScript::Whisper>().size() == 1);
    CHECK(a.all<TestScript::Whisper>()[0].text == "psst");
    CHECK(a.face == 90.0f);
}

TEST_CASE("test script: login() asks once and waits for the world (T-0445)") {
    auto script = TestScript::load(R"(login("owtest", "owtest", "Owcastbar") say("hi") login("a", "b"))", "t6");
    REQUIRE(script);
    auto a = script->step(0.0f);
    REQUIRE(a.login);
    CHECK(a.login->user == "owtest");
    CHECK(a.login->character == "Owcastbar");
    CHECK(script->step(1.0f).calls.empty()); // still waiting for the world
    script->worldUp();
    a = script->step(2.0f);
    CHECK(texts<TestScript::Say>(a) == std::vector<std::string>{"hi"});
    REQUIRE(script->error()); // the second login()
    CHECK(script->error()->find("already logged in") != std::string::npos);

    auto refused = TestScript::load(R"(login("owtest", "wrong"))", "t7");
    REQUIRE(refused);
    REQUIRE(refused->step(0.0f).login);
    CHECK_FALSE(refused->step(0.0f).login); // nothing new while it waits
    refused->fail("login(): bad password");
    CHECK(refused->finished());
    CHECK(refused->error() == "login(): bad password");
}

TEST_CASE("test script: input() turns the keyboard and mouse on or off (T-0446)") {
    auto script = TestScript::load("input(true) sleep(1) input(false) input(true) input(false)", "t8");
    REQUIRE(script);
    CHECK(script->step(0.0f).input == true);
    CHECK(script->step(1.0f).input == false); // the last call of the frame
    auto bad = TestScript::load("input(1)", "t9");
    REQUIRE(bad);
    (void)bad->step(0.0f);
    CHECK(bad->error());
}

TEST_CASE("test script: wait_frames counts the run's frames, frame() reads them (T-0447)") {
    auto script = TestScript::load("wait_frames(3) screenshot('a.ppm') wait_frames(0) quit()", "t10");
    REQUIRE(script);
    CHECK(script->step(0.0f, 1).screenshots.empty());
    CHECK(script->step(0.1f, 2).screenshots.empty());
    CHECK(script->step(0.2f, 3).screenshots.empty());
    CHECK(script->step(0.3f, 4).screenshots == std::vector<std::string>{"a.ppm"}); // frame 1 + 3
    CHECK(script->step(0.4f, 5).quit);                                             // 0: the next frame

    auto shots = TestScript::load("while frame() < 10 do screenshot('f' .. frame()) wait_frames(5) end", "t11");
    REQUIRE(shots);
    std::vector<std::string> taken;
    for (std::uint64_t f = 0; f < 20; ++f) {
        for (const auto& s : shots->step(0.0f, f).screenshots) {
            taken.push_back(s);
        }
    }
    CHECK(taken == std::vector<std::string>{"f0", "f5"});
}

TEST_CASE("test script: a frame's calls keep the order they were made in (T-0448)") {
    auto script = TestScript::load("type('owtest') key('TAB') type('secret') key('ENTER')", "t12");
    REQUIRE(script);
    const auto a = script->step(0.0f);
    REQUIRE(a.calls.size() == 4);
    CHECK(std::get<TestScript::Type>(a.calls[0]).text == "owtest");
    CHECK(std::get<TestScript::Key>(a.calls[1]).name == "TAB");
    CHECK(std::get<TestScript::Type>(a.calls[2]).text == "secret");
    CHECK(std::get<TestScript::Key>(a.calls[3]).name == "ENTER");
}

TEST_CASE("test script: shot_every starts and stops a numbered series (T-0449)") {
    auto script = TestScript::load("shot_every(10, 'out.ppm') sleep(1) shot_every(0)", "t13");
    REQUIRE(script);
    const auto a = script->step(0.0f);
    REQUIRE(a.shotEvery);
    CHECK(a.shotEvery->first == 10u);
    CHECK(a.shotEvery->second == "out.ppm");
    const auto b = script->step(1.0f);
    REQUIRE(b.shotEvery);
    CHECK(b.shotEvery->first == 0u);
    auto bad = TestScript::load("shot_every(5)", "t14"); // a series needs a path
    REQUIRE(bad);
    (void)bad->step(0.0f);
    CHECK(bad->error());
}
