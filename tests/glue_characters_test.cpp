/// @file glue_characters_test.cpp
/// The character screen's functions (src/ui/src/glue_characters.cpp, T-0287) against what the client's do
/// (docs/re/ui.md "The character screen"): the list, the selection, the background, EnterWorld's checks.

#include "ui_fixture.hpp"

#include "ow/core/cvar.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using ow::test::UiFixture;
using ow::ui::FrameScript;

namespace {

void run(UiFixture& ui, std::string script) {
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = "<Ui><Script>" + std::move(script) + "</Script></Ui>";
    ui.load("T.toc", 0);
}

std::string errors(const UiFixture& ui) {
    std::string out;
    for (const auto& e : ui.vm.errors()) {
        out += e + "\n";
    }
    return out;
}

// Two races and classes as ChrRaces/ChrClasses have them (Human 1, Orc 2, Dwarf 3, Gnome 7; Warrior 1,
// Death Knight 6 from expansion 2), and an event log the test frame writes.
struct Screen {
    UiFixture ui;
    ow::core::CVarRegistry cvars;

    Screen() {
        cvars.add("lastCharacterIndex", "", ow::core::CVarType::Int);
        auto& env = ui.script->environment();
        env.cvars = &cvars;
        env.expansion = 2;
        for (const auto& [id, name] : {std::pair{1, "Human"}, {2, "Orc"}, {3, "Dwarf"}, {7, "Gnome"}}) {
            FrameScript::RaceInfo race;
            race.id = id;
            race.name = race.female = race.male = race.file = name;
            env.races.push_back(std::move(race));
        }
        FrameScript::ClassInfo cls;
        cls.id = 1;
        cls.name = "Warrior";
        cls.female = "Kriegerin";
        cls.male = "Krieger";
        cls.file = "WARRIOR";
        env.classes.push_back(cls);
        cls = {};
        cls.id = 6;
        cls.name = "Death Knight";
        cls.file = "DEATHKNIGHT";
        cls.expansion = 2;
        env.classes.push_back(cls);
        ui.script->registerGlueApi();
        run(ui, R"(
            EVENTS = ""
            local f = CreateFrame("Frame")
            f:RegisterEvent("UPDATE_SELECTED_CHARACTER")
            f:RegisterEvent("CHARACTER_LIST_UPDATE")
            f:RegisterEvent("OPEN_STATUS_DIALOG")
            f:RegisterEvent("FORCE_RENAME_CHARACTER")
            f:SetScript("OnEvent", function(self, event, ...)
                local args = {}
                for i = 1, select('#', ...) do args[i] = tostring((select(i, ...))) end
                EVENTS = EVENTS .. event .. "(" .. table.concat(args, ",") .. ") "
            end))");
    }
    void list(std::vector<FrameScript::GlueCharacter> characters) const {
        ui.script->setGlueCharacters(std::move(characters));
    }
    std::string events() {
        std::string out = ui.global("EVENTS");
        run(ui, "EVENTS = ''");
        return out;
    }
};

FrameScript::GlueCharacter warrior(std::string name, int sex = 0) {
    return {.name = std::move(name), .race = 1, .classId = 1, .sex = sex, .level = 12, .zone = "Elwynn Forest"};
}

} // namespace

TEST_CASE("glue characters: GetCharacterInfo answers ten values, and the client's for an index not listed") {
    Screen s;
    auto ghost = warrior("Two", 1);
    ghost.zone.reset();
    ghost.flags = 0x2000;
    ghost.customizeFlags = 0x1 | 0x10000;
    s.list({warrior("One"), ghost});
    run(s.ui, R"(
        local function all(...) local t = {} for i = 1, select('#', ...) do t[i] = tostring((select(i, ...))) end
            return select('#', ...) .. ":" .. table.concat(t, ",") end
        ONE = all(GetCharacterInfo(1))
        TWO = all(GetCharacterInfo(2.9)) -- truncated
        NONE = all(GetCharacterInfo(3))
        COUNT = GetNumCharacters()
        USAGE = select(2, pcall(GetCharacterInfo))
    )");
    INFO(errors(s.ui));
    CHECK(s.ui.global("ONE") == "10:One,Human,Krieger,12,Elwynn Forest,2,false,false,false,false");
    CHECK(s.ui.global("TWO") == "10:Two,Human,Kriegerin,12,nil,3,true,true,false,true");
    CHECK(s.ui.global("NONE") == "10:nil,nil,nil,0,0,nil,nil,nil,nil,nil");
    CHECK(s.ui.global("COUNT") == "2");
    CHECK(s.ui.global("USAGE") == "Usage: GetCharacterInfo(index)");
}

TEST_CASE("glue characters: the list selects lastCharacterIndex, SelectCharacter falls back to the first") {
    Screen s;
    REQUIRE(s.cvars.set("lastCharacterIndex", "1"));
    s.list({warrior("One"), warrior("Two")});
    CHECK(s.events() == "UPDATE_SELECTED_CHARACTER(2) CHARACTER_LIST_UPDATE() ");
    CHECK(s.ui.script->environment().glue.selected == 1);

    REQUIRE(s.cvars.set("lastCharacterIndex", "5")); // not listed: the first
    s.list({warrior("One"), warrior("Two")});
    CHECK(s.events() == "UPDATE_SELECTED_CHARACTER(1) CHARACTER_LIST_UPDATE() ");

    run(s.ui, "SelectCharacter(2) SelectCharacter(7) SelectCharacter(0)");
    CHECK(s.events() == "UPDATE_SELECTED_CHARACTER(2) UPDATE_SELECTED_CHARACTER(1) UPDATE_SELECTED_CHARACTER(1) ");

    s.list({}); // an empty list still says character 1
    CHECK(s.events() == "UPDATE_SELECTED_CHARACTER(1) CHARACTER_LIST_UPDATE() ");
}

TEST_CASE("glue characters: GetSelectBackgroundModel picks the race's scene, a death knight's own") {
    Screen s;
    auto gnome = warrior("Gnome");
    gnome.race = 7;
    auto dk = warrior("Dk");
    dk.classId = 6;
    auto troll = warrior("Troll");
    troll.race = 8;
    s.list({warrior("Human"), gnome, dk, troll});
    run(s.ui, R"(
        BG = GetSelectBackgroundModel(1) .. "," .. GetSelectBackgroundModel(2) .. "," .. GetSelectBackgroundModel(3)
            .. "," .. GetSelectBackgroundModel(4) .. "," .. GetSelectBackgroundModel(9)
    )");
    INFO(errors(s.ui));
    CHECK(s.ui.global("BG") == "Human,Dwarf,DEATHKNIGHT,Orc,Orc");
}

namespace {

// A connected screen listing an ordinary character, a locked one, one to rename and a death knight.
void enterWorldList(Screen& s) {
    auto locked = warrior("Locked");
    locked.flags = 0x4;
    auto rename = warrior("Rename");
    rename.flags = 0x4000;
    auto dk = warrior("Dk");
    dk.classId = 6;
    s.list({warrior("One"), locked, rename, dk});
    s.events();
    s.ui.script->environment().glue.connected = true;
}

} // namespace

TEST_CASE("glue characters: EnterWorld refuses a locked character, one to rename and one past the expansion") {
    Screen s;
    std::optional<std::size_t> entered;
    s.ui.script->enterWorld = [&](std::size_t index) { entered = index; };
    enterWorldList(s);
    run(s.ui, "CHAR_LOGIN_LOCKED_FOR_TRANSFER = 'locked' SelectCharacter(2) EnterWorld()");
    CHECK(s.events() == "UPDATE_SELECTED_CHARACTER(2) OPEN_STATUS_DIALOG(OKAY,locked) ");
    run(s.ui, "SelectCharacter(3) EnterWorld()");
    CHECK(s.events() == "UPDATE_SELECTED_CHARACTER(3) FORCE_RENAME_CHARACTER(CHAR_RENAME_DESCRIPTION) ");
    s.ui.script->environment().expansion = 1; // the death knight needs Wrath
    run(s.ui, "CHAR_LOGIN_DISABLED = 'disabled' SelectCharacter(4) EnterWorld()");
    CHECK(s.events() == "UPDATE_SELECTED_CHARACTER(4) OPEN_STATUS_DIALOG(OKAY,disabled) ");
    CHECK_FALSE(entered.has_value());
}

TEST_CASE("glue characters: EnterWorld when connected remembers the character and asks the host") {
    Screen s;
    std::optional<std::size_t> entered;
    s.ui.script->enterWorld = [&](std::size_t index) { entered = index; };
    enterWorldList(s);
    s.ui.script->environment().glue.connected = false;
    run(s.ui, "SelectCharacter(4) EnterWorld()"); // not connected: nothing
    CHECK_FALSE(entered.has_value());
    s.ui.script->environment().glue.connected = true;
    run(s.ui, "EnterWorld()");
    INFO(errors(s.ui));
    CHECK(entered.value_or(99) == 3);
    CHECK(s.cvars.getInt("lastCharacterIndex").value_or(-1) == 3);
}

TEST_CASE("glue characters: the connection and the list request") {
    Screen s;
    int requests = 0;
    int disconnects = 0;
    s.ui.script->characterListUpdate = [&] { ++requests; };
    s.ui.script->disconnectFromServer = [&] { ++disconnects; };
    s.list({warrior("One")});
    s.events();
    s.ui.script->environment().glue.connected = true;
    run(s.ui, R"(
        CHAR_LIST_RETRIEVING = "Retrieving"
        CONNECTED = tostring(IsConnectedToServer())
        GetCharacterListUpdate()
        AFTER = GetNumCharacters()
        DisconnectFromServer()
        CONNECTED = CONNECTED .. tostring(IsConnectedToServer())
    )");
    INFO(errors(s.ui));
    CHECK(s.ui.global("CONNECTED") == "1nil");
    CHECK(s.ui.global("AFTER") == "0");
    CHECK(s.events() == "OPEN_STATUS_DIALOG(CANCEL,Retrieving) ");
    CHECK(requests == 1);
    CHECK(disconnects == 1);
}

TEST_CASE("glue characters: the facing is in degrees and kept only while a character is listed") {
    Screen s;
    run(s.ui, "SetCharacterSelectFacing(90) EMPTY = GetCharacterSelectFacing()");
    s.list({warrior("One")});
    run(s.ui, "SetCharacterSelectFacing(90) LISTED = GetCharacterSelectFacing()");
    INFO(errors(s.ui));
    CHECK(s.ui.global("EMPTY") == "0");
    CHECK(s.ui.global("LISTED") == "90");
}

// orig: 0x004E3CD0 (from SelectCharacter 0x004E4580 and the list's arrival 0x004E4610) builds the selection's model
// with the facing at 0.
TEST_CASE("glue characters: selecting or a new list turns the character back to facing 0") {
    Screen s;
    s.list({warrior("One"), warrior("Two")});
    run(s.ui, R"(
        SetCharacterSelectFacing(45) SelectCharacter(2) SELECTED = GetCharacterSelectFacing()
        SetCharacterSelectFacing(30) SelectCharacter(2) AGAIN = GetCharacterSelectFacing()
        SetCharacterSelectFacing(60)
    )");
    s.list({warrior("One")});
    run(s.ui, "LISTED = GetCharacterSelectFacing()");
    INFO(errors(s.ui));
    CHECK(s.ui.global("SELECTED") == "0");
    CHECK(s.ui.global("AGAIN") == "0");
    CHECK(s.ui.global("LISTED") == "0");
}
