// The client's CVars as one registry for both UIs, loaded from and saved to Config.wtf (ow::app::ClientConfig,
// T-0391).
#include "ow/app/client_config.hpp"
#include "ow/app/options.hpp"
#include "ow/ui/interface.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ow::app::ClientConfig;

std::filesystem::path freshDir(const char* name) {
    auto dir = ow::test::tempDir("config") / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

void write(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
}

std::string readAll(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// parseOptions over `args`, as if they followed the program name; default options when they do not parse.
ow::app::Options options(std::vector<std::string> args) {
    args.insert(args.begin(), "openwow");
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& a : args) {
        argv.push_back(a.data());
    }
    const auto parsed = ow::app::parseOptions(static_cast<int>(argv.size()), argv.data());
    REQUIRE(parsed.has_value());
    return parsed.value_or(ow::app::Options{});
}

} // namespace

// NOLINTBEGIN(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers the cases at start-up

TEST_CASE("config: what one run saves the next run loads") {
    const auto file = freshDir("round-trip") / "WTF" / "Config.wtf";
    {
        ClientConfig first(file, {});
        CHECK(first.cvars().getString("accountName") == "");
        CHECK(first.cvars().set("accountName", "owtest"));
        CHECK(first.cvars().setInt("lastCharacterIndex", 2));
        first.save();
    }
    REQUIRE(std::filesystem::exists(file));
    CHECK(readAll(file).contains("SET accountName \"owtest\"\n"));

    ClientConfig second(file, {});
    CHECK(second.cvars().getString("accountName") == "owtest");
    CHECK(second.cvars().getInt("lastCharacterIndex") == 2);
    CHECK_FALSE(second.cvars().dirty());                 // loading is no change
    CHECK(second.cvars().getString("locale") == "enUS"); // the mounted locale, not the registered "****"
}

TEST_CASE("config: nothing is written until a CVar changes, nor without a file") {
    const auto file = freshDir("unchanged") / "Config.wtf";
    ClientConfig config(file, {});
    config.save();
    CHECK_FALSE(std::filesystem::exists(file)); // orig: ConsoleVar_SaveConfig returns when nothing is dirty

    ClientConfig noFile({}, {});
    CHECK(noFile.cvars().set("accountName", "someone"));
    noFile.save(); // an automated run: nowhere to save, and no failure
    CHECK(noFile.file().empty());
}

TEST_CASE("config: a line for a CVar the client does not register survives the next save") {
    const auto file = freshDir("unknown") / "Config.wtf";
    write(file, "SET someAddOnSetting \"7\"\nSET accountName \"owtest\"\n");
    ClientConfig config(file, {});
    CHECK(config.cvars().setInt("lastCharacterIndex", 1));
    config.save();
    const std::string saved = readAll(file);
    CHECK(saved.contains("SET someAddOnSetting \"7\"\n"));
    CHECK(saved.contains("SET accountName \"owtest\"\n"));
    CHECK(saved.contains("SET lastCharacterIndex \"1\"\n"));
}

TEST_CASE("config: realmlist.wtf names the logon server, over Config.wtf's realmList") {
    const auto dir = freshDir("realmlist");
    const auto client = dir / "client";
    const auto file = dir / "Config.wtf";
    write(file, "SET realmList \"from-config\"\n");

    // No realmlist.wtf: Config.wtf's, on the grunt port.
    {
        ClientConfig config(file, client);
        CHECK(config.realmList() == std::pair<std::string, std::uint16_t>{"from-config", 3724});
    }
    // Data\<locale>\realmlist.wtf as the client's own is written: lowercase, the value bare.
    write(client / "Data" / "enUS" / "realmlist.wtf", "set realmlist localhost:3725\n");
    {
        ClientConfig config(file, client);
        CHECK(config.realmList() == std::pair<std::string, std::uint16_t>{"localhost", 3725});
        CHECK_FALSE(config.cvars().dirty());
    }
    // Without either file, the client's default.
    ClientConfig defaults({}, dir / "nowhere");
    CHECK(defaults.realmList() == std::pair<std::string, std::uint16_t>{"us.logon.worldofwarcraft.com", 3724});
}

TEST_CASE("config: the glue and game UIs share the host's registry") {
    const auto file = freshDir("shared") / "Config.wtf";
    ClientConfig config(file, {});
    const ow::vfs::FileSystem fs; // no data: the CVars need none
    ow::ui::InterfaceOptions options;
    options.cvars = &config.cvars();
    auto glue = ow::ui::Interface::create(fs, options);
    REQUIRE(glue.has_value());
    CHECK(&(*glue)->cvars() == &config.cvars());
    // Remember Account Name at the login screen (AccountLogin_Login -> SetSavedAccountName).
    REQUIRE((*glue)->vm().run("SetSavedAccountName('owtest')", "test"));
    CHECK(config.cvars().getString("accountName") == "owtest");
    // The Battle.net account's list beside it (orig: Script_SetSavedAccountList 0x004DBF80, the accountList CVar).
    REQUIRE((*glue)->vm().run("SetSavedAccountList('one|!two'); SetCVar('realmName', GetSavedAccountList())", "test"));
    CHECK(config.cvars().getString("accountList") == "one|!two");
    CHECK(config.cvars().getString("realmName") == "one|!two");

    options.game = true;
    auto game = ow::ui::Interface::create(fs, options);
    REQUIRE(game.has_value());
    // The game UI reads what the glue wrote (copied into another CVar to look at it from here; the game's
    // script reaches only the scripts' CVars, which accountName is not).
    REQUIRE((*glue)->vm().run("SetCVar('autoLootDefault', '1')", "test"));
    REQUIRE(config.cvars().getString("autoInteract") == "0");
    REQUIRE((*game)->vm().run("SetCVar('autoInteract', GetCVar('autoLootDefault'))", "test"));
    CHECK(config.cvars().getString("autoInteract") == "1");

    config.save();
    CHECK(readAll(file).contains("SET accountName \"owtest\"\n"));
}

TEST_CASE("config: a run a person drives keeps Config.wtf") {
    const auto file = [](std::vector<std::string> args) { return ow::app::configFileFor(options(std::move(args))); };
    CHECK(ow::app::defaultConfigFile().filename() == "Config.wtf");
    CHECK(file({}) == ow::app::defaultConfigFile());
    CHECK(file({"--server", "127.0.0.1"}) == ow::app::defaultConfigFile());
    CHECK(options({"--server", "127.0.0.1"}).serverGiven);
    CHECK_FALSE(options({}).serverGiven);
}

TEST_CASE("config: an automated run starts from the defaults and saves nothing") {
    for (const auto& args : {
             std::vector<std::string>{"--glue-type", "owtest{TAB}"},
             std::vector<std::string>{"--login", "a:b"},
             std::vector<std::string>{"--frames", "10"},
         }) {
        CHECK(ow::app::configFileFor(options(args)).empty());
    }
}

// NOLINTEND(bugprone-throwing-static-initialization,cert-err58-cpp)
