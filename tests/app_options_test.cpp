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
    for (auto& s : storage) argv.push_back(s.data());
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
    CHECK(o->login->user == "owtest");      // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 34.
    CHECK(o->login->password == "secret");  // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 34.
    CHECK(o->login->host == "example.org"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 34.
    CHECK(o->login->port == 8086);          // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 34.
    CHECK(o->login->character == "Owmage"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 34.
    CHECK_FALSE(o->glueScreens());          // --login goes straight into the world
}

TEST_CASE("options: the unattended run's timings") {
    const auto o = parse({"--login", "a:b", "--tab-after", "2", "--attack-after", "3.5", "--cast-every", "4",
                          "--cast-slot", "20", "--say", "hello", "--whisper", "Owtwo", "psst"});
    REQUIRE(o);
    CHECK(o->tabs == std::vector<float>{2.0f});
    CHECK(o->attacks == std::vector<float>{3.5f});
    CHECK(o->castEvery == 4.0f);
    CHECK(o->castSlot == 12); // clamped to the bar
    CHECK(o->sayText == "hello");
    CHECK(o->whisperTo.first == "Owtwo");
    CHECK(o->whisperTo.second == "psst");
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
    CHECK_FALSE(parse({"--tab-after", "soon"}));
    CHECK_FALSE(parse({"--server", "host:0"}));
}

TEST_CASE("options: --keys replays key presses and releases in time order") {
    const auto o = parse({"--keys", "1.6+jump 1+forward  1.85-forward 1.6-jump"});
    REQUIRE(o);
    REQUIRE(o->keyScript.size() == 4);
    CHECK(o->keyScript[0].key == "forward");
    CHECK(o->keyScript[0].time == doctest::Approx(1.0f));
    CHECK(o->keyScript[1].key == "jump"); // equal times keep their order
    CHECK(o->keyScript[1].down);
    CHECK_FALSE(o->keyScript[2].down);
    CHECK(o->keyScript[3].key == "forward");
    CHECK_FALSE(o->keyScript[3].down);
    CHECK_FALSE(parse({"--keys", "1+fly"}));
    CHECK_FALSE(parse({"--keys", "x+jump"}));
    CHECK_FALSE(parse({"--keys", "jump"}));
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

TEST_CASE("options: the one-off scripted actions keep their time and their argument") {
    const auto o = parse(
        {"--cast-spell-after", "2", "688", "--pet-action-after", "20", "3", "--click-after", "1.5", "0.5", "0.6"});
    REQUIRE(o);
    const auto cast = o->castSpell.value_or(ow::app::Timed<std::uint32_t>{});
    CHECK(cast.after == doctest::Approx(2.0f));
    CHECK(cast.what == 688u);
    const auto pet = o->petAction.value_or(ow::app::Timed<int>{});
    CHECK(pet.after == doctest::Approx(20.0f));
    CHECK(pet.what == 3);
    REQUIRE(o->clicks.size() == 1);
    const auto click = o->clicks.front();
    CHECK(click.after == doctest::Approx(1.5f));
    CHECK(click.what.x == doctest::Approx(0.5f));
    CHECK(click.what.y == doctest::Approx(0.6f));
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
