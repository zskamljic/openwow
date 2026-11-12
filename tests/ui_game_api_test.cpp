/// @file ui_game_api_test.cpp
/// The in-game Lua API (T-0325): the client's CVars at their defaults, case-insensitive, the answers the
/// functions give with no character data, and the pure ones. docs/re/ui.md "The in-game API".
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/core/cvar.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/load_log.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <string>

using ow::test::UiFixture;

namespace {

struct GameUi : UiFixture {
    ow::core::CVarRegistry cvars;
    GameUi() {
        script->registerGameApi();
        ow::core::registerClientCVars(cvars, "enUS");
        script->environment.cvars = &cvars;
    }
    // Runs `code` and returns what it set the global `out` to ("<nil>" for nil), or the Lua error.
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

} // namespace

TEST_CASE("game API: the client's CVars answer with their defaults, whatever the case") {
    GameUi ui;
    CHECK(ui.eval("out = GetCVar('uiScale')") == "1.0");
    CHECK(ui.eval("out = GetCVar('UISCALE')") == "1.0");              // FrameXML asks for "uiscale"
    CHECK(ui.eval("out = GetCVar('chatStyle')") == "im");             // 0x0051D9B0
    CHECK(ui.eval("out = GetCVar('timeMgrUseMilitaryTime')") == "0"); // enUS
    CHECK(ui.eval("out = GetCVar('noSuchCVar')") == "<nil>");
    // accountName is registered with 0x40, which hides it from scripts.
    CHECK(ui.eval("out = GetCVar('accountName')") == "<nil>");
    CHECK(ui.eval("SetCVar('chatStyle', 'classic') out = GetCVar('chatStyle') .. GetCVarDefault('chatStyle')") ==
          "classicim");
    CHECK(ui.eval("out = GetCVarDefault('noSuchCVar')").find("Couldn't find CVar named 'noSuchCVar'") !=
          std::string::npos);
    CHECK(ui.eval("out = tostring(GetCVarBool('scriptErrors'))") == "nil");
}

TEST_CASE("game API: the pure functions") {
    GameUi ui;
    // GetItemQualityColor: the tables at 0x00AD2D84/0x00AD2A84; past 7 is white.
    CHECK(ui.eval("local r, g, b, hex = GetItemQualityColor(4) out = string.format('%d %d %d %s', r*255+0.5, "
                  "g*255+0.5, b*255+0.5, hex)") == "163 53 238 |cffa335ee");
    CHECK(ui.eval("local _, _, _, hex = GetItemQualityColor(9) out = hex") == "|cffffffff");
    // CombatLog_Object_IsA: a group left empty by the mask is nil, unless a high bit is left.
    CHECK(ui.eval("out = tostring(CombatLog_Object_IsA(0x0511, 0x0511))") == "1");
    CHECK(ui.eval("out = tostring(CombatLog_Object_IsA(0x0511, 0x000F))") == "nil");
    CHECK(ui.eval("out = tostring(CombatLog_Object_IsA(0x80000000, 0x80000000))") == "1");
    CHECK(ui.eval("local t = {} RegisterStaticConstants(t) out = t.STATIC_CONSTANTS .. t.Spell") == "06");
    // string.format takes the client's positional arguments (orig 0x00853C50): after %1$ the counter goes on
    // from 1, and %F is %f.
    CHECK(ui.eval(R"(out = string.format("%2$s-%1$s %s|%5.2F|%d", "a", "b", 3.14159, 7))") == "b-a b| 3.14|7");
    CHECK(ui.eval(R"(out = format("%1$d%%", 42))") == "42%");
}

TEST_CASE("game API: no character data answers as the client does without it") {
    GameUi ui;
    CHECK(ui.eval("local a, b = UnitName('player') out = a .. tostring(b)") == "nil");
    CHECK(ui.eval("local a, b = UnitName('target') out = tostring(a) .. tostring(b)") == "nilnil");
    CHECK(ui.eval("out = GetMoney() .. GetActionBarPage() .. GetMultiCastBarOffset()") == "016");
    CHECK(ui.eval("local a, b = GetHonorCurrency() out = a .. ' ' .. b") == "0 75000");
    CHECK(ui.eval("local s, _, a, b, c, d, r = GetBattlefieldStatus(1) out = s .. a .. b .. c .. d .. tostring(r)") ==
          "none0000nil");
    CHECK(ui.eval("local a, b = IsInInstance() out = tostring(a) .. b") == "nilnone");
    CHECK(ui.eval("out = GetTotemInfo(5)").find("Totem slot must be in range of 1 to 4") != std::string::npos);
    CHECK(ui.eval("local a, b = LoadAddOn('Blizzard_Nothing') out = tostring(a) .. b") == "nilMISSING");
    ui.script->environment.character.name = "Owtest";
    CHECK(ui.eval("out = UnitName('player')") == "Owtest");
}

// orig: 0x005240E0 / 0x0051FB80 (constants 0.64 at 0x009FF0AC, 0.9 at 0x00A02A34, 768 at 0x00A02A38). The
// original at 1920x1200 with useUiScale 0: UIParent:GetScale() 0.9, GetScreenWidth() 1365.33 (T-0326).
TEST_CASE("game UI scale: the client's rule for UIParent") {
    using ow::ui::gameUiScale;
    constexpr float kWide = 1.6f; // 1920x1200
    CHECK(gameUiScale(false, 1.0f, kWide, 1200.0f).scale == doctest::Approx(0.9f));
    CHECK_FALSE(gameUiScale(false, 1.0f, kWide, 1200.0f).fromCVar);
    CHECK(gameUiScale(false, 1.0f, kWide, 768.0f).scale == doctest::Approx(1.0f));  // up to 768 pixels: 1
    CHECK(gameUiScale(false, 1.0f, kWide, 800.0f).scale == doctest::Approx(0.96f)); // 768 / 800
    // Narrower than 4:3: at most aspect * 3/4, still never below 0.9 on the automatic path.
    CHECK(gameUiScale(false, 1.0f, 1.0f, 700.0f).scale == doctest::Approx(0.9f));
    // useUiScale: the CVar when it is at least 0.64, else the automatic scale.
    CHECK(gameUiScale(true, 0.7f, kWide, 1200.0f).scale == doctest::Approx(0.7f));
    CHECK(gameUiScale(true, 0.7f, kWide, 1200.0f).fromCVar);
    CHECK(gameUiScale(true, 0.5f, kWide, 1200.0f).scale == doctest::Approx(0.9f));
    CHECK(gameUiScale(true, 1.0f, 1.2f, 1200.0f).scale == doctest::Approx(0.9f)); // narrowed to 1.2 * 0.75
}

// A resized window (orig: CSimpleTop's resize handler 0x004955E0 -> CGGameUI_UpdateUiScale 0x005240E0): UIParent's
// scale follows the new pixel height, UPDATE_FLOATING_CHAT_WINDOWS and DISPLAY_SIZE_CHANGED fire again, and the
// main menu bar stays at the bottom, centred (T-0342).
// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions
// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("game UI scale: a resized window" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    auto created = ow::ui::Interface::create(
        fs, {.game = true, .screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200.0f}); // 1920x1200
    REQUIRE(created.has_value());
    ow::ui::Interface& ui = **created;
    ow::ui::LoadLog log;
    REQUIRE(ui.load("Interface\\FrameXML\\FrameXML.toc", log));
    ui.enterWorld();
    lua_State* L = ui.vm().state();
    const auto number = [&](const char* code) {
        REQUIRE(ui.vm().run(std::string("out = ") + code, "test"));
        lua_getglobal(L, "out");
        const double value = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return value;
    };
    REQUIRE(ui.vm().run("sized, floated = 0, 0 "
                        "local f = CreateFrame('Frame') "
                        "f:RegisterEvent('DISPLAY_SIZE_CHANGED') f:RegisterEvent('UPDATE_FLOATING_CHAT_WINDOWS') "
                        "f:SetScript('OnEvent', function(_, e) "
                        "  if e == 'DISPLAY_SIZE_CHANGED' then sized = sized + 1 else floated = floated + 1 end end)",
                        "test"));
    CHECK(number("UIParent:GetScale()") == doctest::Approx(0.9));
    CHECK(number("GetScreenWidth()") == doctest::Approx(1365.33).epsilon(0.001));

    ui.resize(1024.0f, 768.0f); // 1024x768
    CHECK(ui.pixelsPerUnit() == doctest::Approx(1.0f));
    CHECK(number("UIParent:GetScale()") == doctest::Approx(1.0));
    CHECK(number("GetScreenWidth()") == doctest::Approx(1024.0));
    CHECK(number("GetScreenHeight()") == doctest::Approx(768.0));
    CHECK(number("sized") == 1);
    CHECK(number("floated") == 1);
    CHECK(number("MainMenuBar:GetBottom()") == doctest::Approx(0.0));
    CHECK(number("select(1, MainMenuBar:GetCenter())") == doctest::Approx(512.0));
}
// NOLINTEND(readability-function-cognitive-complexity)
