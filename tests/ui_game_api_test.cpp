/// @file ui_game_api_test.cpp
/// The in-game Lua API (T-0325): the client's CVars at their defaults, case-insensitive, the answers the
/// functions give with no character data, and the pure ones. docs/re/ui.md "The in-game API".
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/core/cvar.hpp"
#include "ow/db/database.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/input.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/load_log.hpp"
#include "ow/ui/widget.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <array>
#include <map>
#include <optional>
#include <string>
#include <utility>

using ow::test::UiFixture;

namespace {

struct GameUi : UiFixture {
    ow::core::CVarRegistry cvars;
    GameUi() {
        script->registerGameApi();
        ow::core::registerClientCVars(cvars, "enUS");
        ow::core::registerWorldCVars(cvars, "enUS"); // the game UI exists only in the world
        script->environment().cvars = &cvars;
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

// orig: Script_SetCVar 0x00514C10 (T-0416).
TEST_CASE("game API: SetCVar takes any value, honours the flags and fires CVAR_UPDATE") {
    GameUi ui;
    using ow::core::CVarType;
    ui.cvars.add("owReadOnly", "", CVarType::String, 0x04).setRaw("a");
    ui.cvars.add("owReadOnly100", "", CVarType::String, 0x100).setRaw("a");
    ui.cvars.add("owProtected", "", CVarType::String, 0x08).setRaw("a");
    // A value that is neither string nor number sets "" (0x009E14A0); a number its text. No usage error.
    CHECK(ui.eval("SetCVar('chatStyle', nil) out = '[' .. GetCVar('chatStyle') .. ']'") == "[]");
    CHECK(ui.eval("SetCVar('chatStyle', true) out = '[' .. GetCVar('chatStyle') .. ']'") == "[]");
    CHECK(ui.eval("SetCVar('chatStyle', {}) out = '[' .. GetCVar('chatStyle') .. ']'") == "[]");
    CHECK(ui.eval("SetCVar('chatStyle', 2.5) out = GetCVar('chatStyle')") == "2.5");
    CHECK(ui.eval("out = select(2, pcall(SetCVar, nil, '1'))").find(R"(Usage: SetCVar("cvar", value)") !=
          std::string::npos);
    // Read-only: flags 0x04 or 0x100; hidden (0x40) is unknown.
    CHECK(ui.eval("out = select(2, pcall(SetCVar, 'owReadOnly', 'b'))").find("\"owReadOnly\" is read-only") !=
          std::string::npos);
    CHECK(ui.eval("out = select(2, pcall(SetCVar, 'owReadOnly100', 'b'))").find("\"owReadOnly100\" is read-only") !=
          std::string::npos);
    CHECK(ui.cvars.getString("owReadOnly") == "a");
    CHECK(ui.cvars.getString("owReadOnly100") == "a");
    CHECK(ui.eval("out = select(2, pcall(SetCVar, 'accountName', 'b'))").find("Couldn't find CVar named") !=
          std::string::npos);
    // Protected (0x08): refused only in combat lockdown, which openwow does not have.
    CHECK(ui.eval("SetCVar('owProtected', 'b') out = GetCVar('owProtected')") == "b");
    // A string (or number) argument 3 fires CVAR_UPDATE with it and the value given, after the change.
    ui.files["Empty.toc"] = "";
    (void)ui.load("Empty.toc"); // a loader, which CreateFrame needs
    CHECK(ui.eval("local f = CreateFrame('Frame') f:RegisterEvent('CVAR_UPDATE') out = 'none' "
                  "f:SetScript('OnEvent', function(_, e, a, b) out = e .. ' ' .. a .. ' ' .. b .. ' ' "
                  ".. GetCVar('chatStyle') end) SetCVar('chatStyle', 'classic', 'CHAT_STYLE')") ==
          "CVAR_UPDATE CHAT_STYLE classic classic");
    CHECK(ui.eval("out = 'none' SetCVar('chatStyle', 'im', 7) out = out") == "CVAR_UPDATE 7 im im");
    CHECK(ui.eval("out = 'none' SetCVar('chatStyle', 'im') out = out") == "none");
    CHECK(ui.eval("out = 'none' SetCVar('chatStyle', 'im', true) out = out") == "none");
}

// The client registers most CVars only once the world is entered (T-0416): the glue screens do not know them, and a
// Config.wtf line for one does not make it known; registering keeps the file's value and adds the default.
TEST_CASE("game API: CVars registered with the world") {
    ow::core::CVarRegistry cvars;
    ow::core::registerClientCVars(cvars, "enUS");
    CHECK(cvars.lookup("ffxDeath") != nullptr); // 0x007EA260, at start-up (the glue ghost)
    CHECK(cvars.lookup("farclip") != nullptr);
    CHECK(cvars.lookup("ffxSpecial") == nullptr); // 0x007EA5F0, with the world's effects
    CHECK(cvars.lookup("uiScale") == nullptr);    // 0x005238A0
    CHECK(cvars.lookup("converted") == nullptr);  // behind a test this install fails, never
    // gameTip from Config.wtf (as loadConfigFile registers a name it does not know): not findable by the scripts.
    cvars.add("gameTip", "", ow::core::CVarType::String).setFindable(false);
    REQUIRE(cvars.set("gameTip", "12"));
    CHECK(cvars.lookup("gameTip") == nullptr);

    ow::core::registerWorldCVars(cvars, "enUS");
    REQUIRE(cvars.lookup("gameTip") != nullptr); // Glue_EnterWorld 0x004D9BD0
    CHECK(cvars.lookup("gameTip")->value() == "12");
    CHECK(cvars.lookup("gameTip")->defaultValue() == "0");
    CHECK(cvars.lookup("ffxSpecial") != nullptr);
    CHECK(cvars.lookup("uiScale")->value() == "1.0");
    CHECK(cvars.lookup("timeMgrUseMilitaryTime")->value() == "0");
    CHECK(cvars.lookup("converted") == nullptr);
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

namespace {

namespace uf = ow::net::uf;

// The captured character (T-0509): no target, group, form or pet, a staff and a cloth chest equipped,
// outdoors, in the first talent spec. ItemClass/ItemSubClass names are the DBC rows 0x00517740 reads.
struct MacroWorld : ow::ui::GameWorld {
    static constexpr std::uint64_t kPlayer = 0x11, kStaff = 0x4000000000000101ull, kCloth = 0x4000000000000102ull;
    ow::object::ObjectManager manager;
    std::map<std::uint32_t, ow::net::ItemStats> cache;

    MacroWorld() {
        const auto add = [this](std::uint64_t guid, ow::net::ObjectTypeId type) {
            ow::net::UpdateBlock create;
            create.type = ow::net::UpdateType::CreateObject2;
            create.guid = guid;
            create.objectType = type;
            manager.apply(create);
        };
        const auto set = [this](std::uint64_t guid, std::uint16_t field, std::uint32_t value) {
            manager.find(guid)->setField(field, value);
        };
        const auto setGuid = [set](std::uint64_t guid, std::uint16_t field, std::uint64_t value) {
            set(guid, field, static_cast<std::uint32_t>(value));
            set(guid, static_cast<std::uint16_t>(field + 1), static_cast<std::uint32_t>(value >> 32));
        };
        add(kPlayer, ow::net::ObjectTypeId::Player);
        set(kPlayer, uf::UNIT_FIELD_HEALTH, 100);
        add(kStaff, ow::net::ObjectTypeId::Item);
        add(kCloth, ow::net::ObjectTypeId::Item);
        set(kStaff, uf::OBJECT_FIELD_ENTRY, 100);
        set(kCloth, uf::OBJECT_FIELD_ENTRY, 101);
        setGuid(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * 15)), kStaff);
        setGuid(kPlayer, static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * 4)), kCloth);
        const auto item = [this](std::uint32_t entry, std::uint32_t itemClass, std::uint32_t subClass,
                                 std::uint32_t inventoryType) {
            ow::net::ItemStats stats;
            stats.entry = entry;
            stats.found = true;
            stats.itemClass = itemClass;
            stats.subClass = subClass;
            stats.inventoryType = inventoryType;
            cache[entry] = stats;
        };
        item(100, 2, 10, 17); // a staff: weapon / staves / INVTYPE_2HWEAPON
        item(101, 4, 0, 5);   // a cloth chest: armor / cloth / INVTYPE_CHEST
    }
    [[nodiscard]] const ow::object::ObjectManager& objects() const override { return manager; }
    [[nodiscard]] std::uint64_t player() const override { return kPlayer; }
    [[nodiscard]] std::uint64_t target() const override { return 0; }
    [[nodiscard]] std::uint64_t focus() const override { return 0; }
    [[nodiscard]] std::uint64_t mouseover() const override { return 0; }
    [[nodiscard]] std::string_view name(const ow::object::Object&) const override { return {}; }
    [[nodiscard]] int reaction(const ow::object::Object&, const ow::object::Object&) const override { return 4; }
    [[nodiscard]] bool canAttack(const ow::object::Object&, const ow::object::Object&) const override { return false; }
    [[nodiscard]] const ow::net::CreatureName* creature(const ow::object::Object&) const override { return nullptr; }
    [[nodiscard]] int talentSpec() const override { return 0; } // "[spec:1]" passes
    [[nodiscard]] const ow::net::ItemStats* cachedItem(std::uint32_t entry) const override {
        const auto it = cache.find(entry);
        return it != cache.end() ? &it->second : nullptr;
    }
    [[nodiscard]] std::string_view itemClassName(std::uint32_t itemClass) const override {
        if (itemClass == 2) {
            return "Weapon";
        }
        if (itemClass == 4) {
            return "Armor";
        }
        return {};
    }
    [[nodiscard]] std::string_view itemSubClassName(std::uint32_t itemClass, std::uint32_t subClass) const override {
        if (itemClass == 2 && subClass == 10) {
            return "Staves";
        }
        if (itemClass == 4 && subClass == 0) {
            return "Cloth";
        }
        return {};
    }
};

} // namespace

// orig: Script_IsDressableItem 0x00517530 reads the item record's +0x28 (inventory type).
TEST_CASE("game API: IsDressableItem answers from the item's inventory type") {
    GameUi ui;
    MacroWorld world;
    ui.script->environment().world = &world;
    CHECK(ui.eval(R"(out = tostring(IsDressableItem(100)) .. '|' .. tostring(IsDressableItem(101)) .. '|' ..
                         tostring(IsDressableItem(999)) .. '|' .. tostring(IsDressableItem('item:100')))") ==
          "1|1|nil|1");
}

// orig: Script_IsSwimming 0x006124A0 (movement flag 0x200000), Script_IsFalling 0x00612430 (0x1000
// unless rooted 0x800) and Script_GetPlayerFacing 0x0060A490 (the camera's unit facing).
TEST_CASE("game API: swimming, falling and the player's facing read the movement state") {
    GameUi ui;
    MacroWorld world;
    ui.script->environment().world = &world;
    ow::object::Object* player = world.manager.find(world.player());
    REQUIRE(player != nullptr);
    ow::net::MovementInfo movement;
    movement.flags = ow::net::movement_flag::Swimming | ow::net::movement_flag::Falling;
    movement.orientation = 1.25f;
    player->applyMovement(movement, 1000);
    CHECK(ui.eval(R"(out = tostring(IsSwimming()) .. '|' .. tostring(IsFalling()) .. '|' ..
                         string.format('%.4f', GetPlayerFacing()))") == "1|1|1.2500");
    movement.flags |= ow::net::movement_flag::Root; // rooted in the air: the client says not falling
    player->applyMovement(movement, 1000);
    CHECK(ui.eval(R"(out = tostring(IsSwimming()) .. '|' .. tostring(IsFalling()))") == "1|nil");
    movement.flags = 0;
    player->applyMovement(movement, 1000);
    CHECK(ui.eval(R"(out = tostring(IsSwimming()) .. '|' .. tostring(IsFalling()))") == "nil|nil");
}

// T-0509: the 35 answers the original client gave in .re-cache/T-0505/orig.txt. Each is the (value, unit)
// pair Script_SecureCmdOptionParse 0x00564AE0 pushes.
TEST_CASE("game API: SecureCmdOptionParse answers the client's captured conditions") {
    GameUi ui;
    MacroWorld world;
    ui.script->environment().world = &world;
    const std::array<std::pair<std::string_view, std::string_view>, 35> captured{
        {
            {"[combat]", "b nil"},
            {"[nocombat]", "a nil"},
            {"[mod:shift]", "b nil"},
            {"[target=player]", "a player"},
            {"[@player,dead]", "b nil"},
            {"[harm]", "b nil"},
            {"[help]", "b nil"},
            {"[exists]", "b nil"},
            {"[stance:0]", "a nil"},
            {"[mounted]", "b nil"},
            {"[swimming]", "b nil"},
            {"[flying]", "b nil"},
            {"[indoors]", "b nil"},
            {"[outdoors]", "a nil"},
            {"[group]", "b nil"},
            {"[pet]", "b nil"},
            {"[equipped:Staves]", "a nil"},
            {"[channeling]", "b nil"},
            {"[stealth]", "b nil"},
            {"[button:2]", "b nil"},
            {"[actionbar:1]", "a nil"},
            {"[bar:2]", "b nil"},
            {"[spec:1]", "a nil"},
            {"[unithasvehicleui]", "b nil"},
            {"[vehicleui]", "b nil"},
            {"[form:1]", "b nil"},
            {"[nomod]", "a nil"},
            {"[modifier]", "b nil"},
            {"[party]", "b nil"},
            {"[raid]", "b nil"},
            {"[dead]", "b nil"},
            {"[flyable]", "b nil"},
            {"[worn:Cloth]", "a nil"},
            {"[]", "a nil"},
            {"", "a nil"},
        },
    };
    for (const auto& [condition, expected] : captured) {
        CAPTURE(condition);
        const std::string code = "local a, b = SecureCmdOptionParse('" + std::string(condition) +
                                 " a; b') out = tostring(a) .. ' ' .. tostring(b)";
        CHECK(ui.eval(code) == expected);
    }
    // The keyboard and the last click are the only two facts the host feeds from its input (0x005EF040/0x005EF0D0).
    ui.script->environment().modifiers = {.shift = true};
    ui.script->environment().lastButton = ow::ui::MouseButton::Right;
    CHECK(ui.eval("local a, b = SecureCmdOptionParse('[mod:shift] a; b') out = tostring(a) .. ' ' .. tostring(b)") ==
          "a nil");
    CHECK(ui.eval("local a, b = SecureCmdOptionParse('[button:2] a; b') out = tostring(a) .. ' ' .. tostring(b)") ==
          "a nil");
    CHECK(ui.eval("local a, b = SecureCmdOptionParse('[mod:shift][button:2] a; b') out = tostring(a) .. ' ' "
                  ".. tostring(b)") == "a nil");
    // No option picks: the client's function returns no results, so both locals are nil.
    CHECK(ui.eval("local a, b = SecureCmdOptionParse('[exists] a; [help] b') out = tostring(a) .. ' ' "
                  ".. tostring(b)") == "nil nil");
    CHECK(ui.eval(R"(out = tostring(select(2, pcall(SecureCmdOptionParse, {}))))")
              .find(R"(Usage: SecureCmdOptionParse("options"))") != std::string::npos);
}

TEST_CASE("game API: GetText uses the client's suffix lookup order (orig 0x0081B720)") {
    GameUi ui;
    REQUIRE(ui.vm.run("KEY = 'bare' KEY_P1 = 'plural' KEY_FEMALE = 'female' KEY_P1_FEMALE = 'plural female'", "test"));
    REQUIRE(ui.vm.run("ONLY_FEMALE_FEMALE = 'female fallback' SINGULAR = 'one' SINGULAR_P1 = 'many'", "test"));
    CHECK(ui.eval("out = GetText('KEY')") == "plural");
    CHECK(ui.eval("out = GetText('KEY', 3)") == "plural female");
    CHECK(ui.eval("out = GetText('KEY', nil, 1)") == "bare");
    CHECK(ui.eval("out = GetText('SINGULAR')") == "many");
    CHECK(ui.eval("out = GetText('ONLY_FEMALE', 3)") == "female fallback");
    CHECK(ui.eval("out = GetText('NO_SUCH_KEY')") == "");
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
    ui.script->environment().character.name = "Owtest";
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

namespace {

struct MockLogoutWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    bool logoutRequested = false;
    bool quitRequested = false;
    bool cancelRequested = false;
    bool forceLogoutRequested = false;
    bool forceQuitRequested = false;

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return 1; }
    std::uint64_t target() const override { return 0; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& /*unit*/) const override { return {}; }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 4; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }

    void requestLogout(bool quit) override { (quit ? quitRequested : logoutRequested) = true; }
    void cancelLogout() override { cancelRequested = true; }
    void forceLogout() override { forceLogoutRequested = true; }
    void forceQuit() override { forceQuitRequested = true; }
};

} // namespace

TEST_CASE("game API: logout and exit functions call world methods") {
    GameUi ui;
    MockLogoutWorld world;
    ui.script->environment().world = &world;

    CHECK(ui.eval("Logout() out = 'ok'") == "ok");
    CHECK(world.logoutRequested);

    CHECK(ui.eval("Quit() out = 'ok'") == "ok");
    CHECK(world.quitRequested);

    CHECK(ui.eval("CancelLogout() out = 'ok'") == "ok");
    CHECK(world.cancelRequested);

    CHECK(ui.eval("ForceLogout() out = 'ok'") == "ok");
    CHECK(world.forceLogoutRequested);

    CHECK(ui.eval("ForceQuit() out = 'ok'") == "ok");
    CHECK(world.forceQuitRequested);
}

// orig: Script_IsRaidLeader @ 0x00573A60 / Script_IsPartyLeader @ 0x0052CCD0: 1 when the leader guid is ours.
TEST_CASE("game API: IsRaidLeader follows the party leader guid like IsPartyLeader") {
    GameUi ui;
    MockLogoutWorld world;
    ui.script->environment().world = &world;
    CHECK(ui.eval("out = tostring(IsPartyLeader())") == "nil");
    CHECK(ui.eval("out = tostring(IsRaidLeader())") == "nil");

    struct LeaderWorld : MockLogoutWorld {
        std::uint64_t leader = 0;
        std::uint64_t partyLeader() const override { return leader; }
    } lw;
    ui.script->environment().world = &lw;
    lw.leader = 2; // not us
    CHECK(ui.eval("out = tostring(IsPartyLeader())") == "nil");
    CHECK(ui.eval("out = tostring(IsRaidLeader())") == "nil");
    lw.leader = 1; // us
    CHECK(ui.eval("out = tostring(IsPartyLeader())") == "1");
    CHECK(ui.eval("out = tostring(IsRaidLeader())") == "1");
}

// T-0362: the five calls FrameXML makes every frame at world entry. Without a world the client's own answers are
// three numbers from GetNetStats (0x00510AC0), three nils from GetRestState (0x0051B8B0), six nils from
// GetWeaponEnchantInfo (0x005EACA0) and no value from IsXPUserDisabled (0x00614140).
TEST_CASE("game API: the world-entry calls answer without a world") {
    GameUi ui;
    CHECK(ui.eval("local a, b, c = GetNetStats() out = tostring(a) .. tostring(b) .. tostring(c)") == "000");
    CHECK(ui.eval("local a, b, c = GetRestState() out = tostring(a) .. tostring(b) .. tostring(c)") == "nilnilnil");
    CHECK(ui.eval("local a, b, c, d, e, f = GetWeaponEnchantInfo() out = "
                  "tostring(a) .. tostring(b) .. tostring(c) .. tostring(d) .. tostring(e) .. tostring(f)") ==
          "nilnilnilnilnilnil");
    CHECK(ui.eval("local x = IsXPUserDisabled() out = tostring(x)") == "nil");
    CHECK(ui.eval("out = select('#', IsResting()) .. '|' .. tostring(IsResting())") == "1|nil");
    CHECK(ui.eval("out = '[' .. debuglocals(3) .. ']'") == "[]");
}

namespace {

struct FakeWorld : ow::ui::GameWorld {
    static constexpr std::uint64_t kPlayer = 0x11;
    ow::object::ObjectManager manager;
    const ow::db::Database* db = nullptr;
    ow::ui::SpellCooldown petCooldown;
    mutable std::size_t petSlot = 99;
    std::optional<ow::ui::PetActionView> petInfo;
    mutable std::size_t petInfoSlot = 99;
    bool petUsable = false, petSlotUsable = false, petBar = false;
    std::string petNameValue;
    ow::ui::ZoneTexts texts;
    std::optional<std::pair<int, int>> clock;

    FakeWorld() {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = kPlayer;
        create.objectType = ow::net::ObjectTypeId::Player;
        manager.apply(create);
    }
    [[nodiscard]] const ow::object::ObjectManager& objects() const override { return manager; }
    [[nodiscard]] std::uint64_t player() const override { return kPlayer; }
    [[nodiscard]] std::uint64_t target() const override { return 0; }
    [[nodiscard]] std::uint64_t focus() const override { return 0; }
    [[nodiscard]] std::uint64_t mouseover() const override { return 0; }
    [[nodiscard]] const ow::db::Database* database() const override { return db; }
    [[nodiscard]] ow::ui::ZoneTexts zoneTexts() const override { return texts; }
    [[nodiscard]] std::optional<std::pair<int, int>> gameTime() const override { return clock; }
    [[nodiscard]] std::string_view name(const ow::object::Object&) const override { return {}; }
    [[nodiscard]] int reaction(const ow::object::Object&, const ow::object::Object&) const override { return 4; }
    [[nodiscard]] bool canAttack(const ow::object::Object&, const ow::object::Object&) const override { return false; }
    [[nodiscard]] const ow::net::CreatureName* creature(const ow::object::Object&) const override { return nullptr; }
    [[nodiscard]] ow::ui::SpellCooldown petActionCooldown(std::size_t index) const override {
        petSlot = index;
        return petCooldown;
    }
    [[nodiscard]] std::optional<ow::ui::PetActionView> petAction(std::size_t index) const override {
        petInfoSlot = index;
        return petInfo;
    }
    [[nodiscard]] bool petActionsUsable() const override { return petUsable; }
    [[nodiscard]] bool petActionSlotUsable(std::size_t) const override { return petSlotUsable; }
    [[nodiscard]] bool petHasActionBar() const override { return petBar; }
    [[nodiscard]] std::string_view petName() const override { return petNameValue; }
};

} // namespace

// Script_GetZoneText/GetRealZoneText/GetSubZoneText/GetMinimapZoneText @ 0x00515570, 0x005155A0,
// 0x005155D0, 0x00515600 read four globals; Script_GetGameTime @ 0x00608230 pushes the hour then the minute.
TEST_CASE("game API: minimap zone text and game time") {
    GameUi ui;
    FakeWorld world;
    ui.script->environment().world = &world;
    const auto zone = [&](const char* fn) { return ui.eval(std::string("out = ") + fn + "()"); };

    CHECK(zone("GetZoneText") == "");
    CHECK(zone("GetRealZoneText") == "");
    CHECK(zone("GetSubZoneText") == "");
    CHECK(zone("GetMinimapZoneText") == "");
    CHECK(ui.eval("out = select('#', GetGameTime()) .. ':' .. GetGameTime()") == "2:0");

    world.texts = {
        .zone = "Elwynn Forest",
        .real = "Elwynn Forest",
        .sub = "Northshire Valley",
        .minimap = "Northshire Valley",
    };
    world.clock = std::pair{21, 23};
    CHECK(zone("GetZoneText") == "Elwynn Forest");
    CHECK(zone("GetRealZoneText") == "Elwynn Forest");
    CHECK(zone("GetSubZoneText") == "Northshire Valley");
    CHECK(zone("GetMinimapZoneText") == "Northshire Valley");
    CHECK(ui.eval("local h, m = GetGameTime() out = h .. ':' .. m") == "21:23");

    ui.script->environment().world = nullptr;
    CHECK(zone("GetMinimapZoneText") == "");
    CHECK(ui.eval("out = select('#', GetGameTime()) .. ':' .. GetGameTime()") == "2:0");
}

// The ids SMSG_INIT_WORLD_STATES sends for Owplain's start (capture 2026-11-24-212053): area 9's name is
// the subzone, its parent zone 12's name the real/zone text (AreaTable.dbc, name at byte offset 44).
TEST_CASE("game API: zone text resolves from AreaTable" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);

    const auto texts = ow::ui::resolveZoneTexts(db, 12, 9);
    CHECK(texts.zone == "Elwynn Forest");
    CHECK(texts.real == "Elwynn Forest");
    CHECK(texts.sub == "Northshire Valley");
    CHECK(texts.minimap == "Northshire Valley");

    const auto unknown = ow::ui::resolveZoneTexts(db, 0, 0);
    CHECK(unknown.zone.empty());
    CHECK(unknown.real.empty());
    CHECK(unknown.sub.empty());
    CHECK(unknown.minimap.empty());
}

// Gnomeregan's Train Depot (WMOAreaTable 12803: WMO 1220, nameSet 0, group 1078, AreaTable 721). The row's own
// name is the sub/minimap text; AreaTable 721 "Gnomeregan" is the zone (T-0514).
TEST_CASE("game API: indoor zone text resolves from WMOAreaTable" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);

    const auto texts = ow::ui::resolveZoneTexts(db, 0, 721, std::pair{1078U, 0U});
    CHECK(texts.zone == "Gnomeregan");
    CHECK(texts.real == "Gnomeregan");
    CHECK(texts.sub == "Train Depot");
    CHECK(texts.minimap == "Train Depot");

    // Without the WMO key, the same area id gives the outdoor answer.
    const auto outdoors = ow::ui::resolveZoneTexts(db, 0, 721);
    CHECK(outdoors.sub == "Gnomeregan");
}

// T-0542: the SoundFeed's tenth-frame area replaces the SMSG_INIT_WORLD_STATES area in HudWorld::zoneTexts (orig:
// 0x006D7BB0 -> 0x0078F020 -> 0x0077FA00). Walking out of Northshire into Goldshire (AreaTable 87, still under
// zone 12) must change the sub/minimap text; entering the Train Depot (Map 90's area 721) must keep its WMO name.
TEST_CASE("game API: zone text follows the area under the player" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);

    const auto start = ow::ui::resolveZoneTexts(db, 12, 9);
    CHECK(start.sub == "Northshire Valley");
    const auto walked = ow::ui::resolveZoneTexts(db, 12, 87);
    CHECK(walked.zone == "Elwynn Forest");
    CHECK(walked.real == "Elwynn Forest");
    CHECK(walked.sub == "Goldshire");
    CHECK(walked.minimap == "Goldshire");

    const auto depot = ow::ui::resolveZoneTexts(db, 0, 721, std::pair{1078U, 0U});
    CHECK(depot.zone == "Gnomeregan");
    CHECK(depot.sub == "Train Depot");
}

// Script_GetPetActionCooldown @ 0x005D5280 checks the 1-based Lua index before asking the world for pet list 1.
TEST_CASE("game API: GetPetActionCooldown asks for slots 1..9 on the pet's list") {
    GameUi ui;
    FakeWorld world;
    world.petCooldown = {.start = 1.5, .duration = 2.0, .enabled = false};
    ui.script->environment().world = &world;

    const auto ask = [&](int index) {
        return ui.eval("local a, b, c = GetPetActionCooldown(" + std::to_string(index) +
                       ") out = string.format('%.1f|%.1f|%d', a, b, c)");
    };
    CHECK(ask(3) == "1.5|2.0|0");
    CHECK(world.petSlot == 2); // the bar's zero-based slot
    CHECK(ask(9) == "1.5|2.0|0");
    CHECK(world.petSlot == 8);
    CHECK(ask(0) == "0.0|0.0|0"); // the client checks 1..9, not the bar's tenth slot
    CHECK(world.petSlot == 8);
    CHECK(ask(10) == "0.0|0.0|0");
    CHECK(world.petSlot == 8);
}

// Script_GetPetActionInfo @ 0x005D4EC0 pushes seven values; commands and modes are global-string keys and
// "on" is the number 1. GetPetActionsUsable @ 0x005D53C0, GetPetActionSlotUsable @ 0x005D5400 and
// PetHasActionBar @ 0x005D3720 use the client's 1/nil, but IsPetAttackAction @ 0x005D5A10 calls 0x0084E4D0
// (lua_pushboolean): a real true/false, pinned live on Owhunt's boar (T-0512).
TEST_CASE("game API: pet bar answers are Lua's 1 and nil") {
    GameUi ui;
    FakeWorld world;
    ui.script->environment().world = &world;
    const auto ask = [&](int index) {
        return ui.eval("local a, b, c, d, e, f, g = GetPetActionInfo(" + std::to_string(index) +
                       ") out = table.concat({tostring(a), tostring(b), tostring(c), tostring(d), "
                       "tostring(e), tostring(f), tostring(g)}, '|')");
    };
    const std::string nils = "nil|nil|nil|nil|nil|nil|nil";
    CHECK(ask(0) == nils);
    CHECK(ask(11) == nils);
    CHECK(world.petInfoSlot == 99); // bounds are checked before asking the world

    world.petInfo = {
        .name = "Growl",
        .subtext = "",
        .texture = "icon",
        .token = false,
        .active = true,
        .autoCastAllowed = true,
        .autoCastEnabled = false,
        .attack = false,
    };
    CHECK(ask(1) == "Growl|nil|icon|nil|1|1|nil");
    CHECK(world.petInfoSlot == 0);
    CHECK(ui.eval("out = tostring(IsPetAttackAction(1)) .. '|' .. tostring(IsPetAttackAction(11))") == "false|false");

    world.petInfo->name = "PET_ACTION_ATTACK";
    world.petInfo->texture = "PET_ATTACK_TEXTURE";
    world.petInfo->token = true;
    world.petInfo->autoCastAllowed = false;
    world.petInfo->attack = true;
    CHECK(ask(1) == "PET_ACTION_ATTACK|nil|PET_ATTACK_TEXTURE|1|1|nil|nil");
    CHECK(ui.eval("out = tostring(IsPetAttackAction(1))") == "true");

    CHECK(ui.eval("out = tostring(GetPetActionsUsable()) .. '|' .. tostring(GetPetActionSlotUsable(2)) .. '|' .. "
                  "tostring(PetHasActionBar())") == "nil|nil|nil");
    world.petUsable = world.petSlotUsable = world.petBar = true;
    CHECK(ui.eval("out = tostring(GetPetActionsUsable()) .. '|' .. tostring(GetPetActionSlotUsable(2)) .. '|' .. "
                  "tostring(PetHasActionBar())") == "1|1|1");

    world.petNameValue = "Boar";
    CHECK(ui.eval("local name, sub = UnitName('pet') out = tostring(name) .. '|' .. tostring(sub)") == "Boar|nil");
}

// Script_IsResting 0x0060DD40 reads PLAYER_FLAGS bit 5 of the active player and pushes exactly one value:
// the number 1 when resting, nil otherwise (FUN_0084E280 pushes nil, FUN_0084E2A0 pushes a number).
TEST_CASE("ui game API: IsResting returns the client's 1 or nil") {
    GameUi ui;
    FakeWorld world;
    ui.script->environment().world = &world;
    const auto ask = [&] { return ui.eval("out = select('#', IsResting()) .. '|' .. tostring(IsResting())"); };

    CHECK(ask() == "1|nil");
    world.manager.find(FakeWorld::kPlayer)->setField(ow::net::uf::PLAYER_FLAGS, 0x10U); // ghost, not resting
    CHECK(ask() == "1|nil");
    world.manager.find(FakeWorld::kPlayer)->setField(ow::net::uf::PLAYER_FLAGS, 0x20U);
    CHECK(ask() == "1|1");
    world.manager.find(FakeWorld::kPlayer)->setField(ow::net::uf::PLAYER_FLAGS, 0x80000020U);
    CHECK(ask() == "1|1"); // other bits, including XP disabled, do not matter
    world.manager.find(FakeWorld::kPlayer)->setField(ow::net::uf::PLAYER_FLAGS, 0U);
    CHECK(ask() == "1|nil");
    ui.script->environment().world = nullptr;
    CHECK(ask() == "1|nil");
}

// The rest state the original returned for a rested character (the hook, 2026-11-20): 1, "Rested", 2. The
// PLAYER_BYTES_2 byte and PLAYER_FLAGS bit are the ones Script_GetRestState 0x0051B8B0 and
// Script_IsXPUserDisabled 0x00614140 read.
TEST_CASE("game API: rest and the XP flag from the active player" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    GameUi ui;
    FakeWorld world;
    world.db = &db;
    ui.script->environment().world = &world;

    world.manager.find(FakeWorld::kPlayer)->setField(ow::net::uf::PLAYER_BYTES_2, 1U << 24U);
    CHECK(ui.eval("local a, b, c = GetRestState() out = a .. '|' .. b .. '|' .. c") == "1|Rested|2");
    world.manager.find(FakeWorld::kPlayer)->setField(ow::net::uf::PLAYER_BYTES_2, 2U << 24U);
    CHECK(ui.eval("local a, b, c = GetRestState() out = a .. '|' .. b .. '|' .. c") == "2|Normal|1");
    CHECK(ui.eval("out = tostring(IsXPUserDisabled())") == "false");
    world.manager.find(FakeWorld::kPlayer)->setField(ow::net::uf::PLAYER_FLAGS, 0x02000000U);
    CHECK(ui.eval("out = tostring(IsXPUserDisabled())") == "true");
}

// T-0347: GetCursorPosition (0x00510A10) answers the mouse in screen units, 768 high from the bottom left, not
// UIParent's: the original gives 614.4, 384 at the middle of a 1920x1200 window. 0, 0 before the mouse moved.
TEST_CASE("game API: GetCursorPosition follows the mouse in screen units") {
    GameUi ui;
    CHECK(ui.eval("out = table.concat({GetCursorPosition()}, ',')") == "0,0");
    ui.script->environment().mouseX = 614.4f;
    ui.script->environment().mouseY = 384.0f;
    CHECK(ui.eval("local x, y = GetCursorPosition() out = string.format('%.1f,%.1f', x, y)") == "614.4,384.0");
}

// SetPortraitTexture (orig: 0x006113E0, T-0343): a unit in the world gets a live portrait; a token naming
// no unit clears the texture and answers false, as the client does at 0x006115BA.
TEST_CASE("game API: SetPortraitTexture gives the region a unit or clears it") {
    GameUi ui;
    FakeWorld world;
    ui.script->environment().world = &world;
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = R"(<Ui><Frame name="PortraitFrame">
  <Layers><Layer><Texture name="Portrait"/></Layer></Layers>
</Frame></Ui>)";
    ui.load("T.toc", 0);
    const auto* frame = ui.registry.findFrame("PortraitFrame");
    REQUIRE(frame != nullptr);
    const auto* region = frame->regions().front();
    REQUIRE(region != nullptr);

    CHECK(ui.eval("out = tostring(SetPortraitTexture(Portrait, 'player'))") == "true");
    REQUIRE(region->portrait.has_value());
    CHECK(region->portrait->unit == FakeWorld::kPlayer);
    CHECK(region->portrait->serial > 0);
    const auto serial = region->portrait->serial;

    CHECK(ui.eval("out = tostring(SetPortraitTexture(Portrait, 'nosuchtoken'))") == "false");
    CHECK_FALSE(region->portrait.has_value());
    CHECK(region->texture.empty());

    CHECK(ui.eval("out = tostring(SetPortraitTexture(Portrait, 'player'))") == "true");
    REQUIRE(region->portrait.has_value());
    CHECK(region->portrait->serial > serial); // a new call copies the unit again
}
