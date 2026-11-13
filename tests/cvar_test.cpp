#include "test_env.hpp"

#include "ow/core/cvar.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ow;
using core::CVarRegistry;
using core::CVarType;

namespace {

// Reads a whole file so a test can assert on the exact bytes we wrote.
std::string readAll(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::filesystem::path tempPath(const char* name) { return ow::test::tempDir("cvar") / name; }

// Non-empty lines of a WTF file, CR stripped. Read-only: nothing in the reference install is
// ever written.
std::vector<std::string> readLines(const std::filesystem::path& p) {
    std::vector<std::string> out;
    std::ifstream in(p, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            out.push_back(line);
        }
    }
    return out;
}

} // namespace

TEST_CASE("cvar: registration, lookup and defaults") {
    CVarRegistry reg;
    CHECK(reg.size() == 0);
    CHECK(reg.find("Sound_EnableAllSound") == nullptr);

    auto const& var = reg.add("Sound_EnableAllSound", "All sound", CVarType::Bool);
    CHECK(reg.size() == 1);
    CHECK(reg.contains("Sound_EnableAllSound"));
    CHECK(var.name() == "Sound_EnableAllSound");
    CHECK(var.description() == "All sound");
    // A fresh cvar has no value yet, so the typed accessors read as the type's zero.
    CHECK(var.value().empty());
    CHECK(var.getBool() == false);
    CHECK(var.registered());
}

TEST_CASE("cvar: typed access round trips") {
    CVarRegistry reg;
    reg.add("CombatDamage", "", CVarType::Int);
    reg.add("cameraDistanceMaxFactor", "", CVarType::Float);
    reg.add("locale", "", CVarType::String);
    reg.add("Sound_EnableAllSound", "", CVarType::Bool);

    CHECK(reg.setInt("CombatDamage", 2));
    CHECK(reg.getInt("CombatDamage") == 2);
    CHECK(*reg.getString("CombatDamage") == "2");

    CHECK(reg.setFloat("cameraDistanceMaxFactor", 1.5f));
    CHECK(reg.getFloat("cameraDistanceMaxFactor") == doctest::Approx(1.5f));

    // %g, so 1.5 stays "1.5" and a round trip through the file compares equal.
    CHECK(*reg.getString("cameraDistanceMaxFactor") == "1.5");

    CHECK(reg.setString("locale", "deDE"));
    CHECK(*reg.getString("locale") == "deDE");

    // Booleans use the client's 0/1 spelling, not "true"/"false".
    CHECK(reg.setBool("Sound_EnableAllSound", true));
    CHECK(*reg.getString("Sound_EnableAllSound") == "1");
    CHECK(reg.setBool("Sound_EnableAllSound", false));
    CHECK(*reg.getString("Sound_EnableAllSound") == "0");
    // The lenient parser also accepts the other spellings the client's console accepts.
    CHECK(reg.setString("Sound_EnableAllSound", "true"));
    CHECK(reg.getBool("Sound_EnableAllSound") == true);
}

TEST_CASE("cvar: unknown names are an error, not a silent default") {
    CVarRegistry reg;
    reg.add("known", "", CVarType::Int);
    CHECK(reg.getInt("known").has_value());
    CHECK_FALSE(reg.getInt("nope").has_value());
    CHECK(reg.getInt("nope").error().find("nope") != std::string::npos);
    CHECK(reg.set("nope", "1") == false);
}

TEST_CASE("cvar: flag word, as decoded from the original") {
    CVarRegistry reg;
    auto const& plain = reg.add("plain", "", CVarType::Int);
    auto const& ui = reg.add("showArenaEnemyFrames", "", CVarType::Int, 0x10);
    auto const& acct = reg.add("trackedQuests", "", CVarType::Int, 0x20);
    auto const& nosave = reg.add("noSave", "", CVarType::Int, core::kCVarNoSave);

    CHECK(plain.registered());
    CHECK(plain.saveGroup() == 0);
    CHECK(ui.saveGroup() == 1);
    CHECK(acct.saveGroup() == 2);
    CHECK(nosave.noSave());

    // The walker filter from ConsoleVar_WalkForSave @ 0x00767030.
    CHECK(plain.belongsInGroup(0));
    CHECK_FALSE(plain.belongsInGroup(1));
    CHECK(ui.belongsInGroup(1));
    CHECK_FALSE(ui.belongsInGroup(0));
    CHECK(acct.belongsInGroup(2));
    // bit 31 set means never written, whatever the group.
    CHECK_FALSE(nosave.belongsInGroup(0));
    // The exclusion mask is honoured.
    CHECK(plain.belongsInGroup(0, 0x10));
    CHECK_FALSE(plain.belongsInGroup(0, 0x01));
}

TEST_CASE("cvar: re-registration only replaces the save group") {
    CVarRegistry reg;
    auto& var = reg.add("dup", "", CVarType::Int, 0x10 | core::kCVarNoSave);
    reg.setInt("dup", 7);

    // orig: flags = (flags & ~0x30) | arg3 on re-registration
    auto const& again = reg.add("dup", "", CVarType::Int, 0x20);
    CHECK(&again == &var);
    CHECK(reg.size() == 1);
    CHECK(again.saveGroup() == 2);
    CHECK(again.noSave());               // bit 31 survives
    CHECK(*reg.getString("dup") == "7"); // the value survives
}

TEST_CASE("cvar: a change callback can reject the change") {
    CVarRegistry reg;
    int calls = 0;
    const int payload = 42;

    // The callback captures what it needs; there is no separate void* context any more.
    reg.add("locked", "", CVarType::Int, 0, [&calls, &payload](core::CVar& v, std::string_view value) {
        ++calls;
        (void)v;
        CHECK(payload == 42);
        // Reject anything above 10.
        return value != "11" && value.size() < 2;
    });

    CHECK(reg.set("locked", "5"));
    CHECK(calls == 1);
    CHECK(*reg.getString("locked") == "5");

    // Rejected: the old value stays.
    CHECK_FALSE(reg.set("locked", "11"));
    CHECK(calls == 2);
    CHECK(*reg.getString("locked") == "5");

    // A rejected change must not mark the config dirty.
    CHECK(reg.dirty());
    reg.clearDirty();
    CHECK_FALSE(reg.set("locked", "12"));
    CHECK_FALSE(reg.dirty());
}

TEST_CASE("cvar: dirty flag tracks changes, not loads") {
    CVarRegistry reg;
    reg.add("a", "", CVarType::Int);
    reg.add("b", "", CVarType::Int);
    CHECK_FALSE(reg.dirty());

    reg.setInt("a", 1);
    CHECK(reg.dirty());
    reg.clearDirty();
    CHECK(reg.set("a", "1")); // setting the same value still counts
    CHECK(reg.dirty());
}

TEST_CASE("cvar: forEachInGroup visits only that group, in registration order") {
    CVarRegistry reg;
    reg.add("g0a", "", CVarType::Int);
    reg.add("g1a", "", CVarType::Int, 0x10);
    reg.add("g0b", "", CVarType::Int);
    reg.add("g2a", "", CVarType::Int, 0x20);
    reg.add("skipped", "", CVarType::Int, core::kCVarNoSave);

    std::string seen;
    reg.forEachInGroup(0, 0, [&](core::CVar& v) {
        seen += v.name();
        seen += " ";
    });
    CHECK(seen == "g0a g0b ");

    seen.clear();
    reg.forEachInGroup(1, 0, [&](core::CVar& v) { seen += v.name(); });
    CHECK(seen == "g1a");
}

TEST_CASE("cvar: writes exactly the original's SET syntax") {
    CVarRegistry reg;
    reg.add("CombatDamage", "", CVarType::Int);
    reg.add("locale", "", CVarType::String);
    reg.add("showArenaEnemyFrames", "", CVarType::Int, 0x10); // group 1: not in Config.wtf

    reg.setInt("CombatDamage", 3);
    reg.setString("locale", "frFR");

    const auto path = tempPath("cvar_syntax.wtf");
    auto const r = reg.saveGroupFile(path, core::kCVarGroupConfig);
    REQUIRE(r.has_value());
    // orig: sprintf(buf, "SET %s \"%s\"\n", name, value)
    CHECK(readAll(path) == "SET CombatDamage \"3\"\nSET locale \"frFR\"\n");
}

TEST_CASE("cvar: saveConfigFile clears the dirty flag and skips when clean") {
    CVarRegistry reg;
    reg.add("a", "", CVarType::Int);
    const auto path = tempPath("cvar_dirty.wtf");

    // Nothing changed, so nothing is written - orig: FUN_00767100 returns early.
    std::error_code ec;
    std::filesystem::remove(path, ec);
    CHECK(reg.saveConfigFile(path).has_value());
    CHECK_FALSE(std::filesystem::exists(path));

    reg.setInt("a", 5);
    CHECK(reg.saveConfigFile(path).has_value());
    CHECK(std::filesystem::exists(path));
    CHECK_FALSE(reg.dirty());

    // Writing again with a clean flag leaves the file alone.
    reg.setInt("a", 9);
    CHECK(reg.dirty());
    reg.clearDirty();
    std::filesystem::remove(path, ec);
    CHECK(reg.saveConfigFile(path).has_value());
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("cvar: saves other groups for config-cache.wtf") {
    CVarRegistry reg;
    reg.add("g0", "", CVarType::Int);
    reg.add("trackedQuests", "", CVarType::Int, 0x20);
    reg.add("playerStatusText", "", CVarType::Int, 0x10);
    reg.setInt("trackedQuests", 1);
    reg.setInt("playerStatusText", 3);

    const auto path = tempPath("cvar_cache20.wtf");
    REQUIRE(reg.saveGroupFile(path, 2).has_value());
    CHECK(readAll(path) == "SET trackedQuests \"1\"\n");

    const auto path16 = tempPath("cvar_cache10.wtf");
    REQUIRE(reg.saveGroupFile(path16, 1).has_value());
    CHECK(readAll(path16) == "SET playerStatusText \"3\"\n");
}

TEST_CASE("cvar: parseLine accepts the client's syntax and rejects the rest") {
    using P = std::pair<std::string, std::string>;
    CHECK(*CVarRegistry::parseLine("SET locale \"deDE\"") == P("locale", "deDE"));
    CHECK(*CVarRegistry::parseLine("SET  name\t\"v\"") == P("name", "v"));
    // A quoted value may contain spaces, and an empty value is legal.
    CHECK(*CVarRegistry::parseLine("SET msg \"hello there\"") == P("msg", "hello there"));
    CHECK(*CVarRegistry::parseLine("SET empty \"\"") == P("empty", ""));

    // The client's console reads the line (its tokenizer, 0x0076F1E0): any case, a bare value up to the next
    // space, comma or semicolon, an unterminated quote to the end of the line. realmlist.wtf is written so.
    CHECK(*CVarRegistry::parseLine("set realmlist localhost") == P("realmlist", "localhost"));
    CHECK(*CVarRegistry::parseLine("SET name value trailing") == P("name", "value"));
    CHECK(*CVarRegistry::parseLine("SET name a,b") == P("name", "a"));
    CHECK(*CVarRegistry::parseLine("SET name \"unterminated") == P("name", "unterminated"));
    CHECK(*CVarRegistry::parseLine("SET name") == P("name", ""));
    // A name or a value too long for the client's buffers (64 and 2048 bytes with the terminator) is cut.
    CHECK(CVarRegistry::parseLine("SET " + std::string(80, 'n') + " v")->first == std::string(63, 'n'));
    CHECK(CVarRegistry::parseLine("SET n " + std::string(3000, 'v'))->second.size() == 2047);

    CHECK_FALSE(CVarRegistry::parseLine("SET").has_value());
    CHECK_FALSE(CVarRegistry::parseLine("SET ").has_value());            // no name
    CHECK_FALSE(CVarRegistry::parseLine(" SET name \"v\"").has_value()); // the prefix is the line's start
    CHECK_FALSE(CVarRegistry::parseLine("SET\tname \"v\"").has_value()); // "SET " with a space
    CHECK_FALSE(CVarRegistry::parseLine("ver\t1.13.0").has_value());     // a version header
}

TEST_CASE("cvar: load applies SET lines and skips everything else") {
    CVarRegistry reg;
    reg.add("CombatDamage", "", CVarType::Int);
    reg.add("locale", "", CVarType::String);
    reg.add("unused", "", CVarType::Int);

    const auto path = tempPath("cvar_load.wtf");
    {
        std::ofstream out(path, std::ios::binary);
        // A UTF-8 BOM, a CRLF line ending, a bare LF one, a version header, a comment-ish line
        // and a SET for a cvar we do not have.
        out << "\xEF\xBB\xBF"
            << "ver\t1.13.0\r\n"
            << "SET CombatDamage \"3\"\r\n"
            << "SET locale \"frFR\"\n"
            << "SET noSuchCVar \"1\"\n"
            << "some other line\n";
    }

    auto r = reg.loadConfigFile(path);
    REQUIRE(r.has_value());
    CHECK(*r == 3); // an unknown name is registered, as the client's 'set' command does
    CHECK(reg.getInt("CombatDamage") == 3);
    CHECK(*reg.getString("locale") == "frFR");
    REQUIRE(reg.find("noSuchCVar") != nullptr);
    CHECK(reg.find("noSuchCVar")->value() == "1");
    CHECK(reg.find("noSuchCVar")->belongsInGroup(core::kCVarGroupConfig)); // kept by the next save
    // ... but the scripts cannot find it (orig: ConsoleVar_Find 0x00767460 wants bit 31 or 7, which the 'set'
    // command's registration leaves clear) until something registers it, which keeps the value (T-0416).
    CHECK(reg.lookup("noSuchCVar") == nullptr);
    CHECK(reg.lookup("CombatDamage") != nullptr);
    reg.add("noSuchCVar", "", CVarType::String);
    REQUIRE(reg.lookup("noSuchCVar") != nullptr);
    CHECK(reg.lookup("noSuchCVar")->value() == "1");
    // Loading matches the file, so nothing is pending.
    CHECK_FALSE(reg.dirty());
}

TEST_CASE("cvar: load of a missing file is an error") {
    CVarRegistry reg;
    auto r = reg.loadConfigFile(tempPath("definitely_not_here.wtf"));
    CHECK_FALSE(r.has_value());
    CHECK(r.error().find("cannot open") != std::string::npos);
}

// The reference install's own WTF files are the authority on the syntax. These run only when
// OPENWOW_CLIENT_DIR is set; they never write there.
TEST_CASE("cvar: parses the client's own WTF files" * doctest::skip(!ow::test::clientDir())) {
    const auto client = ow::test::requireValue(ow::test::clientDir());
    const auto config = client / "WTF" / "Config.wtf";
    REQUIRE(std::filesystem::exists(config));

    // Every line must be one of ours, and every one must apply. The client leaves the values it
    // does not know about alone; here nothing is registered yet, so we only check the syntax.
    std::size_t lines = 0;
    for (const auto& raw : readLines(config)) {
        if (raw.empty()) {
            continue;
        }
        ++lines;
        auto const parsed = CVarRegistry::parseLine(raw);
        CHECK_MESSAGE(parsed.has_value(), "unparsed WTF line: " << raw);
    }
    CHECK(lines > 0);

    // A BOM is not used here, so the file must start with "SET" - if the client ever changes
    // that, this is where it shows up.
    const std::string all = readAll(config);
    CHECK(all.starts_with("SET "));
    // LF line endings, no CRLF: the writer is printf with \n.
    CHECK(all.find("\r") == std::string::npos);
    CHECK(all.ends_with("\n"));
}

TEST_CASE("cvar: the client's files round trip through our writer byte for byte" *
          doctest::skip(!ow::test::clientDir())) {
    const auto client = ow::test::requireValue(ow::test::clientDir());

    // Load the real Config.wtf into a registry that has no idea what is in it, then write it
    // back out. The bytes must be identical: same names, same order, same quoting, same LF.
    const auto config = client / "WTF" / "Config.wtf";
    CVarRegistry reg;
    for (const auto& line : readLines(config)) {
        if (auto p = CVarRegistry::parseLine(line)) {
            reg.add(p->first, "", CVarType::String, 0);
        }
    }
    CHECK(reg.size() > 0);
    REQUIRE(reg.loadConfigFile(config).has_value());

    const auto original = readAll(config);
    const auto path = tempPath("cvar_from_client.wtf");
    REQUIRE(reg.saveGroupFile(path).has_value());
    CHECK(readAll(path) == original);
}

TEST_CASE("cvar: save then load round trips every type") {
    CVarRegistry reg;
    reg.add("i", "", CVarType::Int);
    reg.add("f", "", CVarType::Float);
    reg.add("s", "", CVarType::String);
    reg.add("b", "", CVarType::Bool);
    reg.add("inGroup1", "", CVarType::Int, 0x10);

    reg.setInt("i", -42);
    reg.setFloat("f", 0.25f);
    reg.setString("s", "a value with spaces");
    reg.setBool("b", true);
    reg.setInt("inGroup1", 7);

    const auto path = tempPath("cvar_roundtrip.wtf");
    REQUIRE(reg.saveConfigFile(path).has_value());

    CVarRegistry reloaded;
    reloaded.add("i", "", CVarType::Int);
    reloaded.add("f", "", CVarType::Float);
    reloaded.add("s", "", CVarType::String);
    reloaded.add("b", "", CVarType::Bool);
    reloaded.add("inGroup1", "", CVarType::Int, 0x10);

    REQUIRE(reloaded.loadConfigFile(path).has_value());
    CHECK(*reloaded.getString("i") == "-42");
    CHECK(reloaded.getFloat("f") == doctest::Approx(0.25f));
    CHECK(*reloaded.getString("s") == "a value with spaces");
    CHECK(reloaded.getBool("b") == true);
    // Group 1 is not written to Config.wtf, so it comes back unset.
    CHECK(reloaded.getString("inGroup1").value().empty());
}
