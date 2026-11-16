// openwow's command line (T-0138): parseOptions lives in ow_app so it can be tested.

#include "ow/app/options.hpp"

#include <doctest/doctest.h>

#include <initializer_list>
#include <string>
#include <vector>

namespace {

// parseOptions over `args`, as if they followed the program name.
std::expected<ow::app::Options, std::string> parse(std::initializer_list<const char*> args) {
    std::vector<std::string> storage{"openwow"};
    storage.insert(storage.end(), args.begin(), args.end());
    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (auto& s : storage) {
        argv.push_back(s.data());
    }
    return ow::app::parseOptions(static_cast<int>(argv.size()), argv.data());
}

} // namespace

TEST_CASE("options: a bare openwow shows the GlueXML screens") {
    const auto o = parse({});
    REQUIRE(o);
    CHECK(o->glueScreens());
    CHECK_FALSE(o->online());
    // --server says where the glue login goes (T-0361).
    const auto server = parse({"--server", "example.org"});
    REQUIRE(server);
    CHECK(server->glueScreens());
    const auto map = parse({"--map", "Azeroth", "--pos", "0", "0", "0"});
    REQUIRE(map);
    CHECK_FALSE(map->glueScreens());
    // A script drives them (T-0448): its login() closes them; the flags that forced or typed into them are gone.
    CHECK(parse({"--script-string", "quit()"})->glueScreens());
    CHECK_FALSE(parse({"--glue"}));
    CHECK_FALSE(parse({"--glue-type", "owtest{TAB}"}));
    CHECK_FALSE(parse({"--bootstrap"}));
}

TEST_CASE("options: --server and --realm say where a login goes; the account is a test script's (T-0445)") {
    const auto o = parse({"--server", "example.org:8086", "--realm", "AzerothCore", "--script-string", "quit()"});
    REQUIRE(o);
    REQUIRE(o->login);
    CHECK(o->login->user.empty());
    CHECK(o->login->host == "example.org");
    CHECK(o->login->port == 8086);
    CHECK(o->login->realm == "AzerothCore");
    CHECK_FALSE(parse({"--login", "owtest:secret"})); // gone: login() in the script
    CHECK_FALSE(parse({"--char", "Owmage"}));
}

TEST_CASE("options: --frame-ms pins the frame clock for reproducible captures") {
    const auto o = parse({});
    REQUIRE(o);
    CHECK(o->frameMs == 0.0f); // 0: the wall clock
    const auto pinned = parse({"--frame-ms", "16.7"});
    REQUIRE(pinned);
    CHECK(pinned->frameMs == doctest::Approx(16.7f));
}

TEST_CASE("options: mistakes are reported, not thrown") {
    CHECK_FALSE(parse({"--frobnicate"}));
    CHECK_FALSE(parse({"--script", "a.lua", "--script-string", "quit()"})); // one or the other
    CHECK_FALSE(parse({"--server", "host:0"}));
}

TEST_CASE("options: the frame rate caps default to the original's, and --novsync lifts them") {
    const auto plain = parse({});
    REQUIRE(plain);
    CHECK(plain->maxFps == 200u);
    CHECK(plain->maxFpsBk == 30u);

    const auto fast = parse({"--novsync"});
    REQUIRE(fast);
    CHECK(fast->maxFps == 0u);
    CHECK(fast->maxFpsBk == 0u);

    const auto set = parse({"--max-fps-bk", "10", "--novsync", "--max-fps", "60"});
    REQUIRE(set);
    CHECK(set->maxFps == 60u);
    CHECK(set->maxFpsBk == 10u);
}

TEST_CASE("options: input, frames and screenshots are a test script's; their flags are gone (T-0446, T-0447)") {
    const auto plain = parse({});
    REQUIRE(plain);
    CHECK(plain->noInput == false); // a script starts without (test_script.hpp input())
    CHECK_FALSE(parse({"--input"}));
    CHECK_FALSE(parse({"--no-input"}));
    CHECK_FALSE(parse({"--frames", "60"})); // wait_frames(60) quit()
    CHECK_FALSE(parse({"--screenshot", "a.ppm"}));
    CHECK_FALSE(parse({"--shot-every", "5"}));
}

TEST_CASE("options: a test script is a file or a string, and runs unattended (T-0444)") {
    const auto file = parse({"--script", "t.lua"});
    REQUIRE(file);
    CHECK(file->scriptPath == "t.lua");
    CHECK(file->hasScript());
    CHECK(file->noInput == true);
    const auto code = parse({"--script-string", "quit()"});
    REQUIRE(code);
    CHECK(code->scriptCode == "quit()");
    CHECK_FALSE(parse({})->hasScript());
}
