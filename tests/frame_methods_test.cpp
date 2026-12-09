/// @file frame_methods_test.cpp
/// The Lua frame methods and VM globals no other test calls (T-0177): visibility, the frame's
/// children and regions, the check button and slider parts, the edit box focus, the glue CVar calls,
/// the base globals and IsObjectType. docs/re/lua-api.md lists the originals' addresses; where their
/// semantics are not written down these pin ours.

#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/core/cvar.hpp"
#include "ow/ui/frame_xml.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <string>
#include <utility>

using ow::test::UiFixture;

namespace {

// Loads one XML file at debug level 0.
void loadXml(UiFixture& ui, std::string xml) {
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = std::move(xml);
    ui.load("T.toc", 0);
}

std::string errors(const UiFixture& ui) {
    std::string out;
    for (const auto& e : ui.vm.errors()) {
        out += e + "\n";
    }
    return out;
}

} // namespace

TEST_CASE("frame methods: IsVisible walks the parent chain, and hides with it") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Tree">
    <Layers><Layer level="ARTWORK"><Texture name="$parentTex"/></Layer></Layers>
    <Frames><Frame name="$parentChild"/></Frames>
  </Frame>
  <Script>
    V0 = tostring(Tree:IsVisible()) .. tostring(TreeChild:IsVisible()) .. tostring(TreeTex:IsVisible())
    Tree:Hide()
    V1 = tostring(Tree:IsVisible()) .. tostring(TreeChild:IsVisible()) .. tostring(TreeTex:IsVisible())
    Tree:Show()
    TreeTex:Hide()
    V2 = tostring(Tree:IsVisible()) .. tostring(TreeChild:IsVisible()) .. tostring(TreeTex:IsVisible())
    TreeTex:Show()
    Tree:Hide()
    local made = Tree:CreateTexture()
    V3 = tostring(made:IsVisible())
    made:Show() -- its own flag cannot override the hidden parent
    V4 = tostring(made:IsVisible())
    Tree:Show()
    V5 = tostring(made:IsVisible())
  </Script>
</Ui>)");
    INFO(errors(ui));
    // orig: Script_IsVisible @ 0x0049FE30 pushes the number 1 or nil (T-0451), so tostring gives "1"/"nil".
    CHECK(ui.global("V0") == "111");
    CHECK(ui.global("V1") == "nilnilnil");
    CHECK(ui.global("V2") == "11nil");
    CHECK(ui.global("V3") == "nil");
    CHECK(ui.global("V4") == "nil");
    CHECK(ui.global("V5") == "1");
    CHECK(ui.vm.errors().empty());
}

// T-0451: the original's IsShown/IsVisible push 1 or nil (Script_IsShown 0x0049FE90,
// Script_IsVisible 0x0049FE30, and the Texture/FontString entries in docs/re/lua-api.md), never
// Lua booleans. Concatenation exposes the difference: tostring(true) is not tostring(1).
TEST_CASE("frame methods: IsShown and IsVisible answer 1 or nil") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Shown">
    <Layers><Layer level="ARTWORK"><Texture name="$parentTex"/></Layer></Layers>
    <Frames><Frame name="$parentKid"/></Frames>
  </Frame>
  <Script>
    local tex, kid = ShownTex, ShownKid
    A = tostring(Shown:IsShown()) .. tostring(kid:IsShown()) .. tostring(tex:IsShown())
    Shown:Hide()
    B = tostring(Shown:IsShown()) .. tostring(kid:IsShown()) .. tostring(tex:IsShown())
    tex:Show() -- a region's own flag can be set while its parent is hidden
    C = tostring(tex:IsShown()) .. ":" .. tostring(tex:IsVisible())
    Shown:Show()
    D = tostring(kid:IsVisible()) .. tostring(tex:IsVisible())
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("A") == "111");
    // IsShown reads its own flag; only IsVisible walks ancestors (the test above).
    CHECK(ui.global("B") == "nil11");
    CHECK(ui.global("C") == "1:nil");
    CHECK(ui.global("D") == "11");
    CHECK(ui.vm.errors().empty());
}

// T-0451: each answer below was checked against its own decompile in docs/re/lua-api.md; methods
// the client pushes through lua_pushboolean (IsMouseOver 0x0049E100, HasFocus 0x00976490) keep
// boolean answers, and the Button's IsEnabled (0x00977170) pushes the number 0 when disabled.
TEST_CASE("frame methods: sibling predicates keep the client's 1/nil and boolean answers") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    local f = CreateFrame("Frame")
    local tex = f:CreateTexture()
    local e = CreateFrame("EditBox")
    local b = CreateFrame("Button")
    local out = {}
    local function add(value) table.insert(out, tostring(value)) end
    add(f:IsObjectType("Frame"))
    add(f:IsObjectType("Button"))
    add(f:HasScript("OnShow"))
    f:RegisterEvent("PLAYER_LOGIN")
    add(f:IsEventRegistered("player_login"))
    add(f:IsEventRegistered("PLAYER_LOGOUT"))
    f:EnableMouse(true) f:EnableKeyboard(true)
    add(tostring(f:IsMouseEnabled()) .. tostring(f:IsKeyboardEnabled()))
    f:SetToplevel(true) f:SetClampedToScreen(true) f:IgnoreDepth(true)
    add(tostring(f:IsToplevel()) .. tostring(f:IsClampedToScreen()) .. tostring(f:IsIgnoringDepth()))
    add(f:IsUserPlaced())
    add(select('#', f:IsProtected()) .. ":" .. tostring(f:IsProtected()))
    add(f:CanChangeProtectedState())
    e:SetNumeric(true) e:SetPassword(true) e:SetAutoFocus(false)
    add(tostring(e:IsNumeric()) .. tostring(e:IsPassword()) .. tostring(e:IsAutoFocus()))
    b:Disable()
    add(b:IsEnabled())
    b:Enable()
    add(b:IsEnabled())
    add(tex:SetTexture("x"))
    add(type(f:IsMouseOver()))
    ALL = table.concat(out, "|")
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("ALL") == "1|nil|1|1|nil|11|111|nil|2:nil|1|11nil|0|1|1|boolean");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: GetChildren and GetRegions answer the objects themselves, in order") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Root">
    <Frames><Frame name="$parentA"/><Frame name="$parentB"/></Frames>
    <Layers>
      <Layer level="BACKGROUND"><Texture name="$parentBg"/></Layer>
      <Layer level="ARTWORK"><FontString name="$parentLabel" text="x"/></Layer>
    </Layers>
  </Frame>
  <Script>
    KIDS = ""
    for _, f in ipairs({Root:GetChildren()}) do KIDS = KIDS .. f:GetName() .. " " end
    NKIDS = select('#', Root:GetChildren())
    REGIONS = ""
    for _, r in ipairs({Root:GetRegions()}) do
        REGIONS = REGIONS .. r:GetName() .. ":" .. r:GetObjectType() .. " "
    end
    NREGIONS = select('#', Root:GetRegions())
    local empty = CreateFrame("Frame")
    EMPTY = tostring(select('#', empty:GetChildren())) .. tostring(select('#', empty:GetRegions()))
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("KIDS") == "RootA RootB ");
    CHECK(ui.global("NKIDS") == "2");
    CHECK(ui.global("REGIONS") == "RootBg:Texture RootLabel:FontString ");
    CHECK(ui.global("NREGIONS") == "2");
    CHECK(ui.global("EMPTY") == "00");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: GetChecked is 1 when checked and nil when not") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    local box = CreateFrame("CheckButton")
    FRESH = tostring(box:GetChecked())
    box:SetChecked(true)
    ON = tostring(box:GetChecked())
    box:SetChecked(false)
    OFF = tostring(box:GetChecked())
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("FRESH") == "nil");
    CHECK(ui.global("ON") == "1");
    CHECK(ui.global("OFF") == "nil");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: the part getters answer the part's region, or nil without it") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <CheckButton name="Butt">
    <CheckedTexture name="$parentChecked"/>
    <DisabledCheckedTexture name="$parentDisabledChecked"/>
  </CheckButton>
  <Slider name="Sld">
    <ThumbTexture name="$parentThumb"/>
    <BarTexture name="$parentBar"/>
  </Slider>
  <Script>
    CHECKED = Butt:GetCheckedTexture():GetName()
    DISCHECKED = Butt:GetDisabledCheckedTexture():GetName()
    THUMB = Sld:GetThumbTexture():GetName()
    BAR = Sld:GetStatusBarTexture():GetName()
    NOCHECKED = tostring(CreateFrame("CheckButton"):GetCheckedTexture())
    NOTHUMB = tostring(CreateFrame("Slider"):GetThumbTexture())
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("CHECKED") == "ButtChecked");
    CHECK(ui.global("DISCHECKED") == "ButtDisabledChecked");
    CHECK(ui.global("THUMB") == "SldThumb");
    CHECK(ui.global("BAR") == "SldBar"); // GetStatusBarTexture answers the <BarTexture> part
    CHECK(ui.global("NOCHECKED") == "nil");
    CHECK(ui.global("NOTHUMB") == "nil");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: SetFocus and ClearFocus move the focus, firing the focus handlers") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    LOG = ""
    local function edit(tag)
        local e = CreateFrame("EditBox")
        e:SetScript("OnEditFocusGained", function() LOG = LOG .. tag .. "+ " end)
        e:SetScript("OnEditFocusLost", function() LOG = LOG .. tag .. "- " end)
        return e
    end
    local a, b = edit("a"), edit("b")
    LOG = LOG .. tostring(a:HasFocus()) .. " "
    a:SetFocus()
    LOG = LOG .. tostring(a:HasFocus()) .. tostring(b:HasFocus()) .. " "
    a:SetFocus() -- already focused: no handler runs twice
    b:SetFocus() -- takes it from a
    a:ClearFocus() -- not focused: nothing
    b:ClearFocus()
    b:ClearFocus() -- already cleared: nothing
    LOG = LOG .. tostring(a:HasFocus()) .. tostring(b:HasFocus()) .. " " -- "falsefalse"
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("LOG") == "false a+ truefalse a- b+ b- falsefalse ");
    CHECK(ui.vm.errors().empty());
}

// CSimpleEditBox::OnFrameHide (0x009655F0): the box that hides with the focus loses it, after OnHide; a box that
// hides without it, or one only shown, keeps the focus where it is (T-0361: the hidden glue login box kept the
// keys from CharacterSelect).
TEST_CASE("frame methods: a focused edit box that hides loses the focus") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    LOG = ""
    local parent = CreateFrame("Frame")
    local a = CreateFrame("EditBox", nil, parent)
    local b = CreateFrame("EditBox")
    a:SetScript("OnHide", function() LOG = LOG .. "hide " end)
    a:SetScript("OnEditFocusLost", function() LOG = LOG .. "a- " end)
    a:SetAutoFocus(false) -- shown again below: no autoFocus (that test is next)
    a:SetFocus()
    b:Hide() -- not the focused box: a keeps it
    LOG = LOG .. tostring(a:HasFocus()) .. " "
    parent:Hide() -- hides a through its parent
    LOG = LOG .. tostring(a:HasFocus()) .. " "
    parent:Show()
    LOG = LOG .. tostring(a:HasFocus())
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("LOG") == "true hide a- false false");
    CHECK(ui.vm.errors().empty());
}

// CSimpleEditBox_OnFrameShow (0x009655C0): an autoFocus box (the default) that shows while nothing has the focus
// takes it, after its OnShow; not when another box has it, nor with autoFocus off.
TEST_CASE("frame methods: an autoFocus edit box that shows takes a free focus") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    LOG = ""
    local a = CreateFrame("EditBox")
    local b = CreateFrame("EditBox")
    local c = CreateFrame("EditBox")
    a:Hide() b:Hide() c:Hide()
    c:SetAutoFocus(false)
    a:SetScript("OnShow", function() LOG = LOG .. "show " end)
    a:SetScript("OnEditFocusGained", function() LOG = LOG .. "a+ " end)
    c:Show() -- autoFocus off
    LOG = LOG .. tostring(c:HasFocus()) .. " "
    a:Show() -- nothing has the focus: a takes it after OnShow
    b:Show() -- a has it: b does not
    LOG = LOG .. tostring(a:HasFocus()) .. tostring(b:HasFocus())
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("LOG") == "false show a+ truefalse");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: IsObjectType knows the type families") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    local box = CreateFrame("CheckButton")
    local tex = box:CreateTexture()
    FAM = tostring(box:IsObjectType("button")) .. tostring(box:IsObjectType("Frame")) ..
          tostring(box:IsObjectType("Model")) .. tostring(box:IsObjectType("Region"))
    REG = tostring(tex:IsObjectType("Region")) .. tostring(tex:IsObjectType("texture")) ..
          tostring(tex:IsObjectType("FontString"))
  </Script></Ui>)");
    INFO(errors(ui));
    // orig: Script_IsObjectType @ 0x0048BE30 pushes 1 or nil (T-0451).
    CHECK(ui.global("FAM") == "11nilnil");
    CHECK(ui.global("REG") == "11nil");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: IsObjectType's table, on the wording of frame_script.cpp") {
    using ow::ui::isObjectType;
    // the exact type, whatever the case
    CHECK(isObjectType("Frame", "FRAME"));
    // every object in this layer is a frame, whatever it is
    CHECK(isObjectType("MessageFrame", "Frame"));
    CHECK(isObjectType("ColorSelect", "frame"));
    CHECK_FALSE(isObjectType("Texture", "Frame"));
    // a Texture or a FontString is a region
    CHECK(isObjectType("Texture", "Region"));
    CHECK(isObjectType("FontString", "region"));
    CHECK_FALSE(isObjectType("Frame", "Region"));
    // a CheckButton is a button
    CHECK(isObjectType("CheckButton", "Button"));
    CHECK(isObjectType("CheckButton", "button"));
    CHECK_FALSE(isObjectType("Button", "CheckButton"));
    // the model types are models, and the dressing ones are player models
    CHECK(isObjectType("Model", "Model"));
    CHECK(isObjectType("ModelFFX", "Model"));
    CHECK(isObjectType("PlayerModel", "Model"));
    CHECK(isObjectType("DressUpModel", "Model"));
    CHECK(isObjectType("TabardModel", "Model"));
    CHECK(isObjectType("DressUpModel", "PlayerModel"));
    CHECK(isObjectType("TabardModel", "playermodel"));
    CHECK_FALSE(isObjectType("Model", "PlayerModel"));
    CHECK_FALSE(isObjectType("Frame", "Model"));
}

TEST_CASE("frame methods: GetCVarBool and SetCVar on the glue API") {
    UiFixture ui;
    ow::core::CVarRegistry cvars;
    cvars.add("Sound_EnableAllSound", "", ow::core::CVarType::Bool);
    cvars.add("owReadOnly", "", ow::core::CVarType::String, 0x04).setRaw("a");
    cvars.add("owHidden", "", ow::core::CVarType::String, 0x140).setRaw("a");     // the game's hidden and 0x100
    cvars.add("owConfigOnly", "", ow::core::CVarType::String).setFindable(false); // a Config.wtf line's
    ui.script->environment().cvars = &cvars;
    ui.script->registerGlueApi();
    loadXml(ui, R"(<Ui><Script>
    MISSING = tostring(GetCVarBool("Nope"))
    FRESH = tostring(GetCVarBool("Sound_EnableAllSound")) -- unset: false, so nil
    NRETURNS = select('#', SetCVar("Sound_EnableAllSound", "1")) -- nothing at all
    ON = tostring(GetCVarBool("Sound_EnableAllSound")) .. "@" .. GetCVar("Sound_EnableAllSound")
    SetCVar("Sound_EnableAllSound", "0")
    OFF = tostring(GetCVarBool("Sound_EnableAllSound"))
    UNKNOWN_GET = tostring(select(2, pcall(GetCVar, "Nope")))
    UNKNOWN_SET = tostring(select(2, pcall(SetCVar, "Nope", "1")))
    -- orig 0x004DCE70 (T-0416): any value ("" when not a string or number), only 0x04 read-only, argument 3 ignored
    SetCVar("Sound_EnableAllSound", nil, "x")
    NILVALUE = "[" .. GetCVar("Sound_EnableAllSound") .. "]"
    SetCVar("Sound_EnableAllSound", false)
    BOOLVALUE = "[" .. GetCVar("Sound_EnableAllSound") .. "]"
    SetCVar("Sound_EnableAllSound", 1)
    NUMVALUE = GetCVar("Sound_EnableAllSound")
    READONLY = tostring(select(2, pcall(SetCVar, "owReadOnly", "b"))) .. GetCVar("owReadOnly")
    SetCVar("owHidden", "b")
    HIDDEN = GetCVar("owHidden")
    CONFIGONLY = tostring(select(2, pcall(SetCVar, "owConfigOnly", "b")))
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("MISSING") == "nil");
    CHECK(ui.global("FRESH") == "nil");
    CHECK(ui.global("NRETURNS") == "0");
    CHECK(ui.global("ON") == "1@1");
    CHECK(ui.global("OFF") == "nil");
    CHECK(ui.global("UNKNOWN_GET").find("Couldn't find CVar named 'Nope'") != std::string::npos);
    CHECK(ui.global("UNKNOWN_SET").find("Couldn't find CVar named 'Nope'") != std::string::npos);
    CHECK(ui.global("NILVALUE") == "[]");
    CHECK(ui.global("BOOLVALUE") == "[]");
    CHECK(ui.global("NUMVALUE") == "1");
    CHECK(ui.global("READONLY").find("\"owReadOnly\" is read-only") != std::string::npos);
    CHECK(ui.global("READONLY").ends_with('a'));
    CHECK(ui.global("HIDDEN") == "b");
    CHECK(ui.global("CONFIGONLY").find("Couldn't find CVar named 'owConfigOnly'") != std::string::npos);
    CHECK(ui.vm.errors().empty());
}

// The calls the login screen makes on its way (T-0239), answered as the original answers them.
TEST_CASE("frame methods: the glue API the login screen calls") {
    UiFixture ui;
    ow::core::CVarRegistry cvars;
    cvars.add("realmName", "", ow::core::CVarType::String);
    REQUIRE(cvars.set("realmName", "Paradise"));
    ui.script->environment().cvars = &cvars;
    ui.script->registerGlueApi();
    loadXml(ui, R"(<Ui><Script>
    SetCurrentScreen("login")
    PlayGlueMusic("GS_LichKing")
    PlayGlueAmbience("GlueScreenIntro", 4.0)
    StopGlueAmbience()
    WARNINGS = tostring(ShowChangedOptionWarnings())
    AGREED = tostring(EULAAccepted()) .. tostring(TOSAccepted()) .. tostring(ScanningAccepted())
    SYSTEM = tostring(IsSystemSupported()) .. tostring(IsScanDLLFinished())
    SERVER = table.concat({tostring(GetServerName())}, ",")
    CAPS = select('#', GetVideoCaps()) .. ":" .. select(6, GetVideoCaps())
    MUSIC_USAGE = select(2, pcall(PlayGlueMusic))
    SCREEN_USAGE = select(2, pcall(SetCurrentScreen))
  </Script>
  <Slider name="Volume"/>
  <Script>Volume:Disable() SLIDER = tostring(Volume:IsEnabled()) Volume:Enable() SLIDER = SLIDER .. tostring(Volume:IsEnabled())</Script>
  </Ui>)");
    INFO(errors(ui));
    CHECK(ui.script->environment().currentScreen == "login");
    CHECK(ui.global("WARNINGS") == "nil");
    CHECK(ui.global("AGREED") == "11nil");
    CHECK(ui.global("SYSTEM") == "11");
    CHECK(ui.global("SERVER") == "Paradise");
    CHECK(ui.global("CAPS") == "7:16");
    CHECK(ui.global("MUSIC_USAGE") == "Usage: PlayGlueMusic(\"filename\")");
    CHECK(ui.global("SCREEN_USAGE") == "Usage: SetCurrentScreen(\"screen\")");
    // orig: Script_IsEnabled @ 0x00972050 (Slider) pushes 1 or nil (T-0451).
    CHECK(ui.global("SLIDER") == "nil1");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: setglobal and getglobal") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    setglobal("VIA_SET", "hello")
    SET = getglobal("VIA_SET")
    setglobal(42, "n") -- the number name is stringified
    NUMBER_KEY = tostring(getglobal(42))
    TABLE_KEY = tostring(getglobal({})) -- anything but a string or number is nil
    UNSET = tostring(getglobal("DefinitelyNotSet"))
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("SET") == "hello");
    CHECK(ui.global("NUMBER_KEY") == "n");
    CHECK(ui.global("TABLE_KEY") == "nil");
    CHECK(ui.global("UNSET") == "nil");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: debugprofilestop counts the milliseconds since debugprofilestart") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    debugprofilestart()
    T1 = debugprofilestop()
    local t = 0
    for _ = 1, 1000000 do t = t + 1 end -- some real time between the two reads
    T2 = debugprofilestop()
    POSITIVE = tostring(T1 >= 0 and T2 >= T1 and not (T2 - T1 >= 10000))
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("POSITIVE") == "true");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: scrub passes booleans, numbers and strings, nils the rest") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    local a, b, c, d, e, f, g = scrub(1, "two", true, {}, nil, print, false)
    OUT = tostring(a) .. "@" .. tostring(b) .. "@" .. tostring(c) .. "@" .. tostring(d) .. "@" ..
          tostring(e) .. "@" .. tostring(f) .. "@" .. tostring(g)
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("OUT") == "1@two@true@nil@nil@nil@false");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame methods: debugstack reports the caller's frames") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    local f = function() STACK = debugstack() end
    f()
    local function deep() DEEP = debugstack(2) end
    local function outer() deep() end
    outer()
  </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("STACK").contains("stack traceback"));
    CHECK(ui.global("STACK").contains("in function 'f'"));
    CHECK(ui.global("STACK").contains("in main chunk"));
    CHECK(ui.global("DEEP").contains("in function 'outer'"));
    CHECK_FALSE(ui.global("DEEP").contains("in function 'deep'")); // level 2 skips it
    CHECK(ui.vm.errors().empty());
}

// The login screen's Model frame (T-0242): AccountLogin's XML and OnLoad, with the login background's header
// box. Without a size of its own a model frame answers its model's box as a normalised size; the original
// answered 317399 x 316498 at 1920x1200 (16:10, the UI 1228.8 x 768 wide).
TEST_CASE("frame methods: a Model frame keeps its scene and answers its model's box for its size") {
    UiFixture ui;
    ui.script->environment().screenWidth = 1228.8f;
    ui.script->environment().screenHeight = 768.0f;
    ui.script->modelInfo = [](std::string_view path) -> std::optional<ow::ui::FrameScript::ModelInfo> {
        if (path != "Bg.m2") {
            return std::nullopt;
        }
        return ow::ui::FrameScript::ModelInfo{
            .box = {-106.89811f, -106.42409f, -90.39821f, 112.13981f, 111.99204f, 128.93030f},
            .cameras = 1,
            .sequences = {},
        };
    };
    loadXml(ui, R"(<Ui>
  <ModelFFX name="Login" setAllPoints="true" fogNear="-5" fogFar="1200" glow="0.08">
    <Scripts><OnLoad>
      self:SetCamera(0)
      self:SetSequence(0)
      V0 = self:GetWidth()
      self:SetModel("Bg.m2")
      V1 = string.format("%.0f %.0f", self:GetWidth(), self:GetHeight())
      V2 = self:GetModel()
      V3 = string.format("%.2f %.2f %.2f", self:GetFogColor())
      V4 = self:GetFogNear() .. " " .. self:GetFogFar()
    </OnLoad></Scripts>
    <FogColor r="0.25" g="0.06" b="0.015"/>
  </ModelFFX>
  <Script>
    V5 = tostring(pcall(Login.SetModel, Login, "Missing.m2"))
    V6 = tostring(pcall(Login.SetSequence, Login, 506)) .. tostring(pcall(Login.SetSequence, Login, 505))
  </Script>
</Ui>)");
    const auto* frame = ui.registry.findFrame("Login");
    REQUIRE(frame != nullptr);
    CHECK(ui.global("V0") == "1228.8000488281"); // no model yet: its rectangle
    CHECK(ui.global("V1") == "317399 316498");
    CHECK(ui.global("V2") == "Bg.m2");
    CHECK(ui.global("V3") == "0.25 0.06 0.02"); // a byte a channel: 0.015 is 4/255
    CHECK(ui.global("V4") == "0 1200");         // the XML's fogNear is at least 0
    CHECK(ui.global("V5") == "false");          // "Invalid model file: Missing.m2", and the model is gone
    CHECK(ui.global("V6") == "falsetrue");
    CHECK(frame->model.file.empty());
    CHECK(frame->model.camera == 0); // asked before the model came, kept: the model has a camera 0
    CHECK(frame->model.fog);
    CHECK(frame->model.glow == doctest::Approx(0.08f));
    CHECK(frame->model.sequence == 505);
}

// FrameXML's bag-push animation (MainMenuBarBagButtons.xml ItemAnimTemplate, ItemAnim_OnEvent): a Model with a file
// and no size of its own, anchored at one point. ReplaceIconTexture (orig: 0x00961120) keeps the icon for the model's
// texture type 14; SetSequenceTime (0x009608B0) starts the sequence at a truncated time; the frame's time advances
// while it is shown (0x00960280) and OnAnimFinished runs at the sequence's end (the end callback 0x0095F370). The box
// is ForcedBackpackItem.m2's header box; its sequence 0 lasts 1000 ms.
TEST_CASE("frame methods: a Model's icon texture, sequence time and OnAnimFinished") {
    UiFixture ui;
    ui.script->environment().screenWidth = 1228.8f;
    ui.script->environment().screenHeight = 768.0f;
    ui.script->modelInfo = [](std::string_view path) -> std::optional<ow::ui::FrameScript::ModelInfo> {
        if (path != "Interface\\ItemAnimations\\ForcedBackpackItem.mdx") {
            return std::nullopt;
        }
        return ow::ui::FrameScript::ModelInfo{
            .box = {-2.41835e-05f, 0.0135827f, 0.0f, 0.0331066f, 0.07367f, 0.0f},
            .cameras = 0,
            .sequences = {{0, 1000}},
        };
    };
    loadXml(ui, R"(<Ui>
  <Frame name="Bag"><Size x="30" y="30"/><Anchors><Anchor point="BOTTOMLEFT"/></Anchors>
    <Frames>
      <Model name="BagAnim" file="Interface\ItemAnimations\ForcedBackpackItem.mdx" hidden="true">
        <Anchors><Anchor point="BOTTOMRIGHT"><Offset><AbsDimension x="-10" y="0"/></Offset></Anchor></Anchors>
        <Scripts><OnAnimFinished>FINISHED = (FINISHED or 0) + 1; self:Hide()</OnAnimFinished></Scripts>
      </Model>
    </Frames>
  </Frame>
  <Model name="Empty"/>
  <Script>
    BagAnim:ReplaceIconTexture("Interface\\Icons\\INV_Misc_Bag_08")
    BagAnim:SetSequence(0)
    BagAnim:SetSequenceTime(0, 250.9)
    BagAnim:Show()
    U1 = tostring(pcall(BagAnim.ReplaceIconTexture, BagAnim))
    U2 = tostring(pcall(BagAnim.SetSequenceTime, BagAnim, 0))
    Empty:ReplaceIconTexture(7)
    Empty:SetSequenceTime(600, 5)
  </Script>
</Ui>)");
    auto* frame = ui.registry.findFrame("BagAnim");
    const auto* empty = ui.registry.findFrame("Empty");
    REQUIRE(frame != nullptr);
    REQUIRE(empty != nullptr);
    INFO(errors(ui));
    CHECK(ui.global("U1") == "false"); // Usage: BagAnim:ReplaceIconTexture("texture")
    CHECK(ui.global("U2") == "false"); // Usage: BagAnim:SetSequenceTime(sequence, time)
    CHECK(frame->model.iconTexture == "Interface\\Icons\\INV_Misc_Bag_08");
    CHECK(frame->model.timeMs == doctest::Approx(250.0)); // truncated
    CHECK(frame->model.sequenceSerial == 2);              // SetSequence and SetSequenceTime both start it over
    // Without a model neither keeps anything (a number would have done for the texture).
    CHECK(empty->model.iconTexture.empty());
    CHECK(empty->model.sequence == 0);
    CHECK(empty->model.sequenceSerial == 0);

    // Its size is the model's box (max - min) in normalised units, 768 * sqrt(1 + 1.6^2) UI units each: 48.0 x 87.1.
    const auto rect = ow::ui::layoutRect(*frame, ow::ui::Screen{.width = 1228.8f, .height = 768.0f});
    REQUIRE(rect.has_value());
    CHECK(rect->right == doctest::Approx(20.0f));
    CHECK(rect->bottom == doctest::Approx(0.0f));
    CHECK(rect->right - rect->left ==
          doctest::Approx((0.0331066f + 2.41835e-05f) * 768.0f * std::sqrt(1.0f + (1.6f * 1.6f))));
    CHECK(rect->top - rect->bottom == doctest::Approx((0.07367f - 0.0135827f) * 768.0f * std::sqrt(3.56f)));

    ui.script->update(0.5f);
    CHECK(frame->model.timeMs == doctest::Approx(750.0));
    CHECK(ui.global("FINISHED") == "<nil>");
    ui.script->update(0.3f); // past 1000 ms: the end, and the handler hides it
    CHECK(ui.global("FINISHED") == "1");
    CHECK_FALSE(frame->visible());
    CHECK(frame->model.timeMs == doctest::Approx(50.0));
    ui.script->update(2.0f); // hidden: the time stands
    CHECK(frame->model.timeMs == doctest::Approx(50.0));
    CHECK(ui.global("FINISHED") == "1");

    // A new model starts without the old one's icon.
    lua_State* L = ui.vm.state();
    REQUIRE(luaL_dostring(L, R"(BagAnim:SetModel("Interface\\ItemAnimations\\ForcedBackpackItem.mdx"))") == 0);
    CHECK(frame->model.iconTexture.empty());
}

// The ModelFFX light sets (orig: 0x004E6BE0..0x004E6E60, the parse 0x00960A10): RaceLights.HUMAN's lights as
// SetLighting adds them, a ghost index, a fifth light dropped, a disabled light still a light, ResetLights.
TEST_CASE("frame methods: a ModelFFX keeps the light sets GlueParent's SetLighting fills") {
    using SetId = ow::ui::Frame::ModelScene::LightSetId;
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <ModelFFX name="Scene" setAllPoints="true"/>
  <Script>
    Scene:AddCharacterLight(0, 1, 0, 0, 0, -1, 1.0, 0.27, 0.27, 0.27, 1.0, 0, 0, 0)
    Scene:AddCharacterLight(0, 1, 0, -0.64623469, 0.57582057, -0.50081086, 1.0, 0, 0, 0, 2.0, 0.52196085, 0.44, 0.29764709)
    Scene:AddLight(1, 1, 0, 0, 0, -1, 0.5, 2.0)
    Scene:AddLight(0, 0)
    for i = 1, 5 do Scene:AddPetLight(0, 1, 0, 0, 0, -1, 0) end
    BAD = tostring(pcall(Scene.AddLight, Scene, 0, 1, 0, 0))
  </Script>
</Ui>)");
    const auto* frame = ui.registry.findFrame("Scene");
    REQUIRE(frame != nullptr);
    const auto& character = frame->model.lightSet(SetId::Character);
    REQUIRE(character.count == 2);
    CHECK(character.added);
    CHECK(character.lights[0].enabled);
    CHECK(character.lights[0].ambient.r == doctest::Approx(69.0f / 255.0f)); // 0.27 kept as a byte
    CHECK(character.lights[0].diffuse.g == doctest::Approx(0.0f));
    CHECK(character.lights[1].direction.y == doctest::Approx(0.57582057f));
    CHECK(character.lights[1].diffuse.r == doctest::Approx(2.0f * 133.0f / 255.0f));
    CHECK(character.lights[1].diffuse.b == doctest::Approx(2.0f * 76.0f / 255.0f));
    // Ambient intensity 0.5 without its colour: white, and 2.0 is the diffuse intensity, white too.
    const auto& ghost = frame->model.lightSet(SetId::BackgroundGhost);
    REQUIRE(ghost.count == 1);
    CHECK(ghost.lights[0].ambient.g == doctest::Approx(0.5f));
    CHECK(ghost.lights[0].diffuse.b == doctest::Approx(2.0f));
    const auto& background = frame->model.lightSet(SetId::Background);
    REQUIRE(background.count == 1);
    CHECK_FALSE(background.lights[0].enabled);
    CHECK(background.added);
    CHECK(frame->model.lightSet(SetId::Pet).count == 4);
    CHECK(ui.global("BAD") == "false");
    CHECK(frame->model.lightSet(SetId::CharacterGhost).count == 0);

    loadXml(ui, "<Ui><Script>Scene:ResetLights()</Script></Ui>");
    for (const auto& set : frame->model.lights) {
        CHECK(set.count == 0);
        CHECK_FALSE(set.added);
    }
}

// SimpleHTML (T-0244): the text becomes one FontString per block, hung down the frame, as the client builds it
// (0x0096D890 and its helpers; checked against the original's TOS, EULA and credits in docs/re/ui.md).
TEST_CASE("frame methods: SimpleHTML lays its text out as blocks") {
    UiFixture ui;
    ui.script->environment().pixelHeight = 1200;
    ui.script->environment().screenHeight = 768.0f;
    ui.files["doc.html"] =
        "\xEF\xBB\xBF<html>\n<body>\n<p align = 'right'>Top</p>\n<br/>\n"
        "<h2 align='Center'>Title\n  of   it </h2>\n"
        "<p>one<br/> two <a href=\"x:1\">link</a> end</p>\n<img src=\"Pic\" width=\"10\" height=\"20\"/>\n"
        "<p>after</p></body></html>";
    loadXml(ui, R"(<Ui>
  <Font name="Body" font="Fonts\FRIZQT__.TTF" spacing="2"><FontHeight><AbsValue val="12"/></FontHeight></Font>
  <Font name="Head" font="Fonts\MORPHEUS.TTF"><FontHeight><AbsValue val="16"/></FontHeight></Font>
  <SimpleHTML name="Doc" file="doc.html" hyperlinkFormat="[%s|%s]">
    <Size><AbsDimension x="300" y="100"/></Size>
    <Anchors><Anchor point="TOPLEFT"/></Anchors>
    <FontString inherits="Body"/>
    <FontStringHeader2 inherits="Head"/>
  </SimpleHTML>
  <SimpleHTML name="Plain"><Size><AbsDimension x="100" y="10"/></Size></SimpleHTML>
</Ui>)");
    INFO(ui.log.text());
    const auto* doc = ui.registry.findFrame("Doc");
    REQUIRE(doc != nullptr);
    const auto& blocks = doc->html.content;
    REQUIRE(blocks.size() == 6);
    CHECK(blocks[0]->text == "Top");
    CHECK(blocks[0]->font.justifyH == "RIGHT");
    CHECK(blocks[1]->text == "\n");          // a <br/> between blocks is a block of its own
    CHECK(blocks[2]->text == "Title of it"); // white space collapsed, none at the ends
    CHECK(blocks[2]->font.justifyH == "CENTER");
    CHECK(blocks[2]->fontObject == "Head");
    // <br/> in a block is |n; the file's links take the default format: hyperlinkFormat= comes after file=.
    CHECK(blocks[3]->text == "one|ntwo |Hx:1|hlink|h end");
    CHECK(blocks[3]->fontObject == "Body");
    CHECK(blocks[4]->type() == "Texture");
    CHECK(blocks[4]->layout.height == 20.0f);
    CHECK(blocks[5]->text == "after");
    // Each block hangs from the last text block's bottom left, lowered by its spacing rounded up to whole pixels
    // (2 units = 3.125 px -> 4 px = 2.56); an image that is not floated lowers the next one by its height.
    const auto anchor = ow::test::requireValue(blocks[5]->point(ow::ui::FramePoint::TopLeft));
    CHECK(anchor.relativeTo == blocks[3]);
    CHECK(anchor.relativePoint == ow::ui::FramePoint::BottomLeft);
    CHECK(anchor.y == doctest::Approx(-2.56f - 20.0f));
    CHECK(blocks[5]->layout.width == 300.0f);
    CHECK(doc->html.hyperlinkFormat == "[%s|%s]");

    const auto* plain = ui.registry.findFrame("Plain");
    REQUIRE(plain != nullptr);
    ui.script->setHtml(*ui.registry.findFrame("Plain"), "not <b>html");
    REQUIRE(plain->html.content.size() == 1);
    CHECK(plain->html.content[0]->text == "not <b>html"); // not a document: as it is
    ui.script->setHtml(*ui.registry.findFrame("Plain"), "<html><body><p>a</p></body></html>");
    REQUIRE(plain->html.content.size() == 1); // the old content is gone
    CHECK(plain->html.content[0]->text == "a");
}

TEST_CASE("frame methods: SetParent moves a FontString or Texture to the new frame; nil is refused") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Old" hidden="true">
    <Layers><Layer level="ARTWORK"><FontString name="$parentText" text="x"/></Layer></Layers>
  </Frame>
  <Frame name="New"/>
  <Script>
    V0 = tostring(OldText:IsVisible())
    OldText:SetParent(New)
    V1 = tostring(OldText:IsVisible()) .. " " .. OldText:GetParent():GetName()
    V2 = select('#', Old:GetRegions()) .. select('#', New:GetRegions())
    local ok, err = pcall(OldText.SetParent, OldText, nil)
    V3 = tostring(err)
    New:Hide()
    V4 = tostring(OldText:IsVisible())
  </Script>
</Ui>)");
    INFO(errors(ui));
    // orig: Script_IsVisible @ 0x0048D240 (FontString) pushes 1 or nil (T-0451).
    CHECK(ui.global("V0") == "nil");
    CHECK(ui.global("V1") == "1 New");
    CHECK(ui.global("V2") == "01");
    // the original's message, measured (T-0473)
    CHECK(ui.global("V3").ends_with("OldText:SetParent(): Cannot set a 'nil' parent for fonts or textures"));
    CHECK(ui.global("V4") == "nil");
}

// SetText and SetFormattedText resolve |4 before storing the text; GetText reads what was stored (T-0507,
// orig: Script_SetText 0x0048D780 / Script_SetFormattedText 0x0048D800 -> 0x00483910 -> 0x00481FC0).
TEST_CASE("frame methods: GetText answers the client's plural form") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="P">
    <Layers><Layer level="ARTWORK"><FontString name="$parentText"/></Layer></Layers>
  </Frame>
</Ui>)");
    REQUIRE(ui.vm.run(R"(
PText:SetText(string.format('%d |4Second:Seconds;', 1))
A1 = PText:GetText()
PText:SetText(string.format('%d |4Second:Seconds;', 18))
A18 = PText:GetText()
PText:SetFormattedText('%d |4Second:Seconds;', 2)
A2 = PText:GetText()
)",
                      "test"));
    INFO(errors(ui));
    CHECK(ui.global("A1") == "1 Second");
    CHECK(ui.global("A18") == "18 Seconds");
    CHECK(ui.global("A2") == "2 Seconds");
}

// The answers measured on the original (T-0473): 1 until the string is drawn after SetText, then nil for negative
// values or a start past its glyphs (spaces count, line breaks and colour codes do not), 1 for a repeat.
TEST_CASE("frame methods: SetAlphaGradient answers as the original's text object does") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="G">
    <Layers><Layer level="ARTWORK"><FontString name="$parentText" text="Hello world"/></Layer></Layers>
  </Frame>
</Ui>)");
    ow::ui::Region* text = nullptr;
    for (ow::ui::Region* r : ui.registry.findFrame("G")->regions()) {
        text = r;
    }
    REQUIRE(text != nullptr);
    const auto answers = [&](const char* calls) {
        REQUIRE(ui.vm.run(std::string("local t = {} for _, a in ipairs({") + calls +
                              "}) do t[#t + 1] = tostring(GText:SetAlphaGradient(a[1], a[2])) end A = "
                              "table.concat(t, ' ')",
                          "test"));
        return ui.global("A");
    };
    CHECK(answers("{11, 30}, {-1, 5}") == "1 1"); // not drawn yet
    text->gradientText.built = true;              // as GlueRenderer::drawText does
    CHECK(answers("{0, 0}, {10, 30}, {11, 30}, {12, 30}, {-1, 5}, {3, -1}, {5, 5}, {5, 5}, {11, 30}, {11, 30}") ==
          "1 1 nil nil nil nil 1 1 nil 1");
    CHECK(text->gradientStart == 11);
    CHECK(text->gradientLength == 30);
    REQUIRE(ui.vm.run("GText:SetText('x\\ny')", "test"));
    CHECK(answers("{2, 1}") == "1"); // SetText dropped the text object
    text->gradientText.built = true;
    CHECK(answers("{2, 1}, {1, 1}") == "nil 1");
    REQUIRE(ui.vm.run("GText:SetText('|cffff0000ab|r')", "test"));
    text->gradientText.built = true;
    CHECK(answers("{2, 1}, {1, 1}") == "nil 1");
    REQUIRE(ui.vm.run("GText:SetText('')", "test"));
    text->gradientText.built = true;
    CHECK(answers("{50, 3}") == "1"); // no text, no text object
    CHECK_FALSE(ui.vm.run("GText:SetAlphaGradient(1)", "test"));
    INFO(errors(ui));
    CHECK(errors(ui).find("Usage: GText:SetAlphaGradient(start, length)") != std::string::npos);
}

// T-0480: orig Script_CreateTexture 0x004A2010 / Script_CreateFontString 0x004A2240. The layer is the
// third argument (FrameXML_ParseDrawLayer 0x00814F60, default ARTWORK); the fourth names either a Font
// object (FontStrings only, 0x00496F70) or a virtual region template (0x00812CE0). A plain Create* does not
// run PostLoadXML (0x004830E0/0x004836D0), but a templated one does.
TEST_CASE("frame methods: CreateTexture/CreateFontString take a layer, a font and a template") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Font name="T0480Font" virtual="true" font="ARIALN.TTF">
    <FontHeight><AbsValue val="23"/></FontHeight>
    <Color r="1" g="0" b="0"/>
  </Font>
  <FontString name="T0480StringTemplate" virtual="true" inherits="T0480Font"/>
  <Texture name="T0480TextureTemplate" virtual="true">
    <Color r="0" g="1" b="0"/>
  </Texture>
  <Frame name="T0480Host"/>
  <Script>
    local f = T0480Host
    local plain = f:CreateTexture()
    local overlay = f:CreateTexture(nil, "overlay")
    local unknownLayer = f:CreateTexture(nil, "NOPE")
    local templated = f:CreateTexture(nil, "BACKGROUND", "T0480TextureTemplate")
    local numericInherits = f:CreateTexture(nil, "HIGHLIGHT", 7)
    local fontName = f:CreateFontString(nil, nil, "T0480Font")
    local fontTemplate = f:CreateFontString(nil, "OVERLAY", "T0480StringTemplate")
    local plainString = f:CreateFontString()
    A = table.concat({plain:GetDrawLayer(), overlay:GetDrawLayer(), unknownLayer:GetDrawLayer(),
                      templated:GetDrawLayer(), numericInherits:GetDrawLayer(),
                      fontName:GetDrawLayer(), fontTemplate:GetDrawLayer(), plainString:GetDrawLayer()}, ",")
    B1 = templated:GetTexture() or "nil"
    B2 = fontName:GetFontObject():GetName()
    B3 = fontTemplate:GetFontObject():GetName()
    B4 = select(2, fontName:GetFont())
    B5 = select(2, fontTemplate:GetFont())
    local noFontObject = plainString:GetFontObject()
    B6 = noFontObject and "set" or "nil"
    C = table.concat({tostring(plain:GetNumPoints()), tostring(templated:GetNumPoints()),
                      tostring(fontName:GetNumPoints()), tostring(fontTemplate:GetNumPoints())}, ",")
  </Script>
</Ui>)");
    INFO(errors(ui));
    // Case-insensitive layer names; an unknown name leaves the client's default, and a non-string 4th
    // argument is ignored (the client tests lua_type == LUA_TSTRING, not lua_isstring).
    CHECK(ui.global("A") == "ARTWORK,OVERLAY,ARTWORK,BACKGROUND,HIGHLIGHT,ARTWORK,OVERLAY,ARTWORK");
    CHECK(ui.global("B1") == "SolidTexture");
    CHECK(ui.global("B2") == "T0480Font");
    CHECK(ui.global("B3") == "T0480Font");
    CHECK(ui.global("B4") == "23");
    CHECK(ui.global("B5") == "23");
    CHECK(ui.global("B6") == "nil");
    // PostLoadXML anchors a templated region without points: SetAllPoints sets TOPLEFT + BOTTOMRIGHT
    // (0x0048A3E0), a FontString one point; the plain Lua regions keep 0.
    CHECK(ui.global("C") == "0,2,0,1");
    CHECK(ui.vm.errors().empty());
}

// T-0480: the client's two errors from FrameXML_AcquireTemplate (0x00812CE0), prefixed with the frame's
// name (its self object's vfunc +4, 0x004A81B0, falling back to "<unnamed>").
TEST_CASE("frame methods: CreateFontString/CreateTexture reject missing and recursive templates") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <FontString name="T0480Loop" virtual="true"/>
  <Frame name="T0480Errors"/>
  <Script>
    local f = T0480Errors
    local ok, err = pcall(function() f:CreateFontString(nil, nil, "NoSuchTemplate") end)
    A = tostring(ok) .. "|" .. tostring(err)
    local ok2, err2 = pcall(function() f:CreateTexture(nil, nil, "NoSuchTemplate") end)
    B = tostring(ok2) .. "|" .. tostring(err2)
    local ok3, err3 = pcall(function() f:CreateFontString(nil, nil, "") end)
    C = tostring(ok3) .. "|" .. tostring(err3)
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("A").contains("T0480Errors:CreateFontString(): Couldn't find inherited node \"NoSuchTemplate\""));
    CHECK(ui.global("B").contains("T0480Errors:CreateTexture(): Couldn't find inherited node \"NoSuchTemplate\""));
    CHECK(ui.global("C").contains("T0480Errors:CreateFontString(): Couldn't find inherited node \"\""));
    CHECK(ui.vm.errors().empty()); // pcall caught them

    // The recursion guard belongs to the template's lookup entry (inUse at +0x20).
    ow::ui::Template* loop = ui.registry.findTemplate("T0480Loop");
    REQUIRE(loop != nullptr);
    loop->inUse = true;
    REQUIRE(ui.vm.run(R"(
local f = T0480Errors
local ok, err = pcall(function() f:CreateFontString(nil, nil, "T0480Loop") end)
D = tostring(ok) .. "|" .. tostring(err)
local ok2, err2 = pcall(function() f:CreateTexture(nil, nil, "T0480Loop") end)
E = tostring(ok2) .. "|" .. tostring(err2)
)",
                      "test"));
    loop->inUse = false;
    CHECK(ui.global("D").contains("T0480Errors:CreateFontString(): Recursively inherited node \"T0480Loop\""));
    CHECK(ui.global("E").contains("T0480Errors:CreateTexture(): Recursively inherited node \"T0480Loop\""));
    CHECK(ui.vm.errors().empty());
}

// orig: Script_IsProtected 0x0049CAD0, Script_IsMovable 0x004A0850 and Script_IsResizable
// 0x004A09D0; the flags come from the XML attributes read by 0x004932C0 and the Set* methods.
TEST_CASE("frame methods: protected, movable and resizable flags") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="SecureTemplate" protected="true" virtual="true"/>
  <Frame name="P" inherits="SecureTemplate" movable="true" resizable="true"/>
  <Frame name="Q"/>
  <Script>
    A = select('#', P:IsProtected()) .. ':' .. tostring(P:IsProtected()) .. '|' ..
        tostring(P:IsMovable()) .. '|' .. tostring(P:IsResizable())
    B = select('#', Q:IsProtected()) .. ':' .. tostring(Q:IsProtected()) .. '|' ..
        tostring(Q:IsMovable()) .. '|' .. tostring(Q:IsResizable())
    Q:SetMovable(true) Q:SetResizable(true)
    C = tostring(Q:IsMovable()) .. '|' .. tostring(Q:IsResizable())
    P:SetMovable(false) P:SetResizable(false)
    D = tostring(P:IsMovable()) .. '|' .. tostring(P:IsResizable())
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.vm.errors().empty());
    CHECK(ui.global("A") == "2:1|1|1");
    CHECK(ui.global("B") == "2:nil|nil|nil");
    CHECK(ui.global("C") == "1|1");
    CHECK(ui.global("D") == "nil|nil");
}
