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
    // --server and --char without --login say where the glue login goes (T-0361).
    const auto server = parse({"--server", "example.org", "--char", "Owmage"});
    REQUIRE(server);
    CHECK(server->glueScreens());
    // In the world a server needs --login.
    CHECK_FALSE(parse({"--map", "Azeroth", "--pos", "0", "0", "0", "--server", "example.org"}));
    const auto bootstrap = parse({"--bootstrap"});
    REQUIRE(bootstrap);
    CHECK_FALSE(bootstrap->glueScreens());
}

TEST_CASE("options: --login, --server and --char fill in the login") {
    const auto o = parse({"--login", "owtest:secret", "--server", "example.org:8086", "--char", "Owmage"});
    REQUIRE(o);
    REQUIRE(o->login);
    CHECK(o->login->user == "owtest");
    CHECK(o->login->password == "secret");
    CHECK(o->login->host == "example.org");
    CHECK(o->login->port == 8086);
    CHECK(o->login->character == "Owmage");
    CHECK_FALSE(o->glueScreens()); // --login goes straight into the world
}

TEST_CASE("options: a screenshot implies 60 frames") {
    const auto o = parse({"--screenshot", "out.ppm"});
    REQUIRE(o);
    CHECK(o->maxFrames == 60u);
}

TEST_CASE("options: --frame-ms pins the frame clock for reproducible captures") {
    const auto o = parse({});
    REQUIRE(o);
    CHECK(o->frameMs == 0.0f); // 0: the wall clock
    const auto pinned = parse({"--frames", "90", "--frame-ms", "16.7"});
    REQUIRE(pinned);
    CHECK(pinned->frameMs == doctest::Approx(16.7f));
}

TEST_CASE("options: mistakes are reported, not thrown") {
    CHECK_FALSE(parse({"--frobnicate"}));
    CHECK_FALSE(parse({"--login", "nocolon"}));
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

TEST_CASE("options: a --frames run ignores the keyboard and mouse unless --input says otherwise (T-0272)") {
    const auto plain = parse({});
    REQUIRE(plain);
    CHECK(plain->noInput == false);
    const auto counted = parse({"--frames", "60"});
    REQUIRE(counted);
    CHECK(counted->noInput == true);
    const auto shot = parse({"--screenshot", "a.ppm"}); // --frames 60 implied
    REQUIRE(shot);
    CHECK(shot->noInput == true);
    const auto asked = parse({"--frames", "60", "--input"});
    REQUIRE(asked);
    CHECK(asked->noInput == false);
    const auto told = parse({"--no-input"});
    REQUIRE(told);
    CHECK(told->noInput == true);
}

TEST_CASE("options: a test script is a file or a string, and runs unattended (T-0444)") {
    const auto file = parse({"--script", "t.lua"});
    REQUIRE(file);
    CHECK(file->scriptPath == "t.lua");
    CHECK(file->hasScript());
    CHECK(file->noInput == true);
    const auto code = parse({"--script-string", "quit()", "--input"});
    REQUIRE(code);
    CHECK(code->scriptCode == "quit()");
    CHECK(code->noInput == false);
    CHECK_FALSE(parse({})->hasScript());
}
