#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/formats/m2.hpp"
#include "ow/ui/frame_xml.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/load_log.hpp"
#include "ow/ui/script_vm.hpp"
#include "ow/ui/toc.hpp"
#include "ow/ui/xml.hpp"
#include "ow/vfs/filesystem.hpp"

#include "ow_luacpp.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <format>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>

namespace {

using ow::test::UiFixture;

std::string names(const ow::ui::Frame& frame) {
    std::string out;
    for (const auto* child : frame.children()) {
        out += (out.empty() ? "" : " ") + child->name();
    }
    return out;
}

} // namespace

TEST_CASE("ui: TOC files, metadata and the client's line rules") {
    const auto toc = ow::ui::parseToc("\xEF\xBB\xBF## Interface: 30300\r\n"
                                      "## Title: Test addon\r\n"
                                      "#Commented.lua\r\n"
                                      "\r\n"
                                      "First.lua  \n"
                                      "Sub\\Second.xml\n"
                                      "## not metadata\n");
    CHECK(toc.files == std::vector<std::string>{"First.lua", "Sub\\Second.xml"});
    CHECK(toc.value("interface") == "30300");
    CHECK(toc.value("Title") == "Test addon");
    CHECK(toc.value("Missing").empty());
}

TEST_CASE("ui: XML tree with attributes, text and case-insensitive lookups") {
    const auto root = ow::ui::parseXml("<Ui>\n  <Script>print(1 &lt; 2)</Script>\n"
                                       "  <Frame name=\"A\" Virtual=\"TRUE\"><Frames/></Frame>\n</Ui>");
    REQUIRE(root.has_value());
    REQUIRE(root->children.size() == 2);
    CHECK(root->children[0].text == "print(1 < 2)");
    const auto& frame = root->children[1];
    CHECK(frame.is("frame"));
    CHECK(frame.line == 3);
    CHECK(ow::ui::xmlTrue(frame.attribute("virtual")));
    CHECK(frame.child("FRAMES") != nullptr);
    CHECK(frame.attribute("parent") == nullptr);

    const auto broken = ow::ui::parseXml("<Ui>\n<Frame>\n</Ui>");
    REQUIRE_FALSE(broken.has_value());
    CHECK(broken.error().line == 3);
}

TEST_CASE("ui: paths are collapsed and resolved like the client's") {
    CHECK(ow::ui::collapseDotDot("Interface\\GlueXML\\..\\FrameXML\\A.lua") == "Interface\\FrameXML\\A.lua");
    CHECK(ow::ui::collapseDotDot("A\\B\\..\\..\\C.xml") == "C.xml");
    CHECK(ow::ui::collapseDotDot("A\\B..\\C.xml") == "A\\B..\\C.xml"); // not a path component
    CHECK(ow::ui::siblingPath("Interface\\GlueXML\\GlueXML.toc", "A.xml") == "Interface\\GlueXML\\A.xml");
    CHECK(ow::ui::siblingPath("A.toc", "A.xml") == "A.xml");
}

TEST_CASE("ui: $parent takes the nearest named ancestor's name") {
    ow::ui::FrameRegistry registry;
    auto& named = registry.createFrame("Frame", "Outer", nullptr);
    const auto& unnamed = registry.createFrame("Frame", "", &named);
    CHECK(ow::ui::resolveParentName("$parentButton", &unnamed) == "OuterButton");
    CHECK(ow::ui::resolveParentName("$PARENTButton", &named) == "OuterButton");
    CHECK(ow::ui::resolveParentName("$parentButton", nullptr) == "Button");
    CHECK(ow::ui::resolveParentName("My$parent", &named) == "My$parent"); // prefix only
}

// T-0362/T-0337: TutorialFrame.xml's `<Alpha name="$parentPulser">` is a global Alpha object in the
// original (GetObjectType "Alpha"), bound with its XML siblings and now playable.
TEST_CASE("ui: named animations bind as objects with playback methods") {
    UiFixture ui;
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = R"(<Ui><Frame name="CallOut">
  <Animations>
    <AnimationGroup looping="BOUNCE">
      <Alpha name="$parentPulser" change="-.7" duration=".75"/>
    </AnimationGroup>
    <AnimationGroup name="$parentGroup" parentKey="group">
      <Translation name="$parentShift" parentKey="shift"/>
    </AnimationGroup>
  </Animations>
</Frame></Ui>)";
    ui.load("T.toc", 0);
    CHECK(ui.log.problemCount() == 0);
    REQUIRE(ui.vm.run("OUT = CallOutPulser:GetObjectType()", "test"));
    CHECK(ui.global("OUT") == "Alpha");
    REQUIRE(ui.vm.run("CallOutPulser:Play() CallOutPulser:Stop() OUT = tostring(CallOutPulser:IsPlaying())", "test"));
    CHECK(ui.global("OUT") == "nil"); // 1 or nil, like the original's IsPlaying (0x004A7AA0)
    REQUIRE(ui.vm.run("OUT = type(CallOutGroup) .. type(CallOut.group) .. type(CallOut.group.shift)", "test"));
    CHECK(ui.global("OUT") == "tabletabletable");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("ui: an animation group plays, applies Alpha and fires OnFinished (T-0337)") {
    UiFixture ui;
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = R"(<Ui><Frame name="CallOut">
  <Animations>
    <AnimationGroup name="$parentFade">
      <Alpha name="$parentFadeAlpha" startDelay="0.1" change="-0.6" duration="0.4">
        <Scripts>
          <OnPlay>played = (played or 0) + 1</OnPlay>
          <OnFinished>alphaDone = (alphaDone or 0) + 1</OnFinished>
        </Scripts>
      </Alpha>
      <Scripts>
        <OnPlay>groupPlayed = true</OnPlay>
        <OnFinished>finished = tostring(requested)</OnFinished>
        <OnStop>stopped = tostring(requested) pendingStop = tostring(self:IsPendingFinish())</OnStop>
        <OnLoop>looped = true</OnLoop>
      </Scripts>
    </AnimationGroup>
  </Animations>
</Frame></Ui>)";
    ui.load("T.toc", 0);
    CHECK(ui.log.problemCount() == 0);
    // The XML handlers compiled with the client's argument formats: OnPlay(self), OnFinished(self, requested).
    REQUIRE(ui.vm.run("CallOutFade:Play() OUT = tostring(groupPlayed) .. '/' .. tostring(CallOutFade:IsPlaying())",
                      "test"));
    CHECK(ui.global("OUT") == "true/1");
    // The start delay holds the alpha back; the value then interpolates from the frame's alpha at Play.
    ui.script->update(0.1f);
    REQUIRE(ui.vm.run("OUT = string.format('%.2f', CallOut:GetAlpha())", "test"));
    CHECK(ui.global("OUT") == "1.00");
    ui.script->update(0.2f);
    REQUIRE(ui.vm.run("OUT = string.format('%.2f', CallOut:GetAlpha())", "test"));
    CHECK(ui.global("OUT") == "0.70");
    ui.script->update(0.2f); // 0.5 s total: duration reached
    REQUIRE(ui.vm.run("OUT = string.format('%.2f', CallOut:GetAlpha()) .. '/' .. tostring(alphaDone) .. '/' .. "
                      "tostring(finished) .. '/' .. tostring(CallOutFade:IsPlaying())",
                      "test"));
    CHECK(ui.global("OUT") == "0.40/1/false/nil");
    CHECK(ui.vm.errors().empty());

    // Stop and Finish pass `requested=true` to the group's handler (the client's 0x00497800 formats).
    REQUIRE(ui.vm.run("CallOutFade:Play() CallOutFade:Stop() OUT = stopped .. '/' .. tostring(finished) .. '/' .. "
                      "pendingStop",
                      "test"));
    CHECK(ui.global("OUT") == "true/false/1");
    REQUIRE(ui.vm.run("CallOutFade:Play() CallOutFade:Finish() OUT = finished .. '/' .. tostring(CallOutFade:IsDone())",
                      "test"));
    CHECK(ui.global("OUT") == "true/1");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("ui: CreateAnimationGroup, CreateAnimation and looping (T-0337)") {
    UiFixture ui;
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = R"(<Ui><Frame name="Holder"/></Ui>)";
    ui.load("T.toc", 0);
    REQUIRE(ui.vm.run("g = Holder:CreateAnimationGroup('Spin') a = g:CreateAnimation('Alpha', 'Fader') "
                      "a:SetDuration(0.2) a:SetChange(-0.5) g:SetLooping('REPEAT') "
                      "OUT = g:GetLooping() .. '/' .. tostring(select('#', g:GetAnimations())) .. '/' .. "
                      "tostring(g:HasScript('OnFinished')) .. '/' .. a:GetObjectType()",
                      "test"));
    CHECK(ui.global("OUT") == "REPEAT/1/1/Alpha");
    // SetOrder moves an animation within the group's run order (the client's 0x004A6B10 table).
    REQUIRE(ui.vm.run("first = g:CreateAnimation('Alpha', 'First') first:SetOrder(-1) "
                      "OUT = select(1, g:GetAnimations()):GetName() .. '/' .. a:GetOrder() .. '/' .. "
                      "tostring(g:GetMaxOrder() == 0)",
                      "test"));
    CHECK(ui.global("OUT") == "First/0/true");
    // The client's group Play starts only the first order's children (0x0049A8F0 -> 0x0049AD80):
    // the -1 order was added first by SetOrder, so `a` (order 0) waits for it (T-0534).
    REQUIRE(ui.vm.run("Holder:SetAlpha(1) g:SetLooping('NONE') g:Play() "
                      "OUT = tostring(first:IsPlaying()) .. '/' .. tostring(a:IsPlaying())",
                      "test"));
    CHECK(ui.global("OUT") == "1/nil");
    ui.script->update(0.25f);
    REQUIRE(ui.vm.run("OUT = string.format('%.2f', Holder:GetAlpha()) .. '/' .. tostring(a:IsDone()) .. '/' .. "
                      "tostring(first:IsPlaying()) .. '/' .. tostring(g:IsDone())",
                      "test"));
    CHECK(ui.global("OUT") == "0.50/1/1/1"); // IsPlaying stays true after a natural finish (client sample)
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("ui: animation orders run one after another, with the frame's leftover time (T-0534)") {
    UiFixture ui;
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = R"(<Ui><Frame name="Glow" alpha="1">
  <Scripts>
    <OnUpdate>samples[#samples + 1] = string.format('%.3f', self:GetAlpha())</OnUpdate>
  </Scripts>
  <Animations>
    <AnimationGroup name="$parentAnim">
      <Alpha change="-1" duration="0.2" order="1">
        <Scripts><OnFinished>firstDone = (firstDone or 0) + 1</OnFinished></Scripts>
      </Alpha>
      <Alpha change="1" duration="0.2" order="2">
        <Scripts>
          <OnPlay>secondPlayed = tostring(self:GetProgress())</OnPlay>
          <OnFinished>secondDone = (secondDone or 0) + 1</OnFinished>
        </Scripts>
      </Alpha>
      <Scripts><OnFinished>groupDone = (groupDone or 0) + 1</OnFinished></Scripts>
    </AnimationGroup>
  </Animations>
</Frame></Ui>)";
    ui.load("T.toc", 0);
    REQUIRE(ui.vm.run("samples = {} GlowAnim:Play() OUT = tostring(Glow:GetAlpha())", "test"));
    CHECK(ui.global("OUT") == "1");
    for (int i = 0; i < 14; ++i) {
        ui.script->update(0.033f); // the hooked original ran its frames at 0.032-0.034 s
    }
    REQUIRE(ui.vm.run("OUT = table.concat(samples, ',') .. '/' .. tostring(firstDone) .. '/' .. secondPlayed .. '/' .. "
                      "tostring(secondDone) .. '/' .. tostring(groupDone) .. '/' .. tostring(GlowAnim:IsDone())",
                      "test"));
    const auto out = ui.global("OUT");
    const auto sep = out.find('/');
    REQUIRE(sep != std::string::npos);
    const auto samples = out.substr(0, sep);
    CHECK(samples.starts_with("1.000,0.835,0.670,0.505,0.340")); // order 1 only
    // Order 2 starts with the ~0.002 s left over from order 1, not from 0 and not at group Play.
    CHECK(samples.find(",0.155,") != std::string::npos);
    CHECK(samples.ends_with("0.980,1.000"));
    CHECK(out.substr(sep + 1) == "1/0/1/1/1");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("ui: templates, inheritance order and the creation log") {
    UiFixture ui;
    ui.files["UI\\Test.toc"] = "Templates.xml\nFrames.xml\n";
    ui.files["UI\\Templates.xml"] = R"(<Ui>
  <Button name="BaseTemplate" virtual="true">
    <Frames><Frame name="$parentFromBase"/></Frames>
  </Button>
  <Button name="DerivedTemplate" inherits="BaseTemplate" virtual="true">
    <Frames><Frame name="$parentFromDerived"/></Frames>
  </Button>
  <ScrollFrame name="ScrollTemplate" virtual="true">
    <ScrollChild><Frame name="$parentChild"/></ScrollChild>
  </ScrollFrame>
</Ui>)";
    ui.files["UI\\Frames.xml"] = R"(<Ui>
  <Frame name="Top">
    <Frames>
      <Button name="$parentButton" inherits="DerivedTemplate">
        <Frames><Frame name="$parentOwn"/></Frames>
      </Button>
      <ScrollFrame name="$parentScroll" inherits="ScrollTemplate">
        <Frames><Slider name="$parentBar"/></Frames>
      </ScrollFrame>
      <Frame/>
    </Frames>
  </Frame>
</Ui>)";
    const std::string expected = "** Loading table of contents UI\\Test.toc\n"
                                 "++ Loading file UI\\Templates.xml\n"
                                 "-- Added virtual frame BaseTemplate\n"
                                 "-- Added virtual frame DerivedTemplate\n"
                                 "-- Added virtual frame ScrollTemplate\n"
                                 "++ Loading file UI\\Frames.xml\n"
                                 "-- Creating Frame named Top\n"
                                 "-- Creating Button named $parentButton\n"
                                 "-- Creating Frame named $parentFromBase\n"
                                 "-- Creating Frame named $parentFromDerived\n"
                                 "-- Creating Frame named $parentOwn\n"
                                 "-- Creating ScrollFrame named $parentScroll\n"
                                 "-- Creating Frame named $parentChild\n" // the scroll child comes first
                                 "-- Creating Slider named $parentBar\n"
                                 "-- Creating unnamed Frame\n";
    CHECK(ui.load("UI\\Test.toc") == expected);
    CHECK(ui.log.problemCount() == 0);

    const auto* top = ui.registry.findFrame("Top");
    REQUIRE(top != nullptr);
    CHECK(names(*top) == "TopButton TopScroll ");
    CHECK(names(*ui.registry.findFrame("TopButton")) == "TopButtonFromBase TopButtonFromDerived TopButtonOwn");
    CHECK(names(*ui.registry.findFrame("topscroll")) == "TopScrollChild TopScrollBar"); // names fold case
    CHECK(ui.registry.findFrame("TopScrollBar")->type() == "Slider");
}

TEST_CASE("ui: a parent named by the frame or by a template") {
    UiFixture ui;
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = R"(<Ui>
  <Frame name="Holder"/>
  <Frame name="ParentedTemplate" parent="Holder" virtual="true"/>
  <Frame name="Explicit" parent="Holder"/>
  <Frame name="Inherited" inherits="Missing, ParentedTemplate"/>
  <Frame name="Orphan" parent="Nowhere"/>
</Ui>)";
    ui.load("T.toc");
    CHECK(names(*ui.registry.findFrame("Holder")) == "Explicit Inherited");
    CHECK(ui.registry.findFrame("Orphan")->parent() == nullptr);
    CHECK(ui.log.text().contains("Couldn't find frame parent: Nowhere\n"));
    CHECK(ui.log.text().contains("Couldn't find inherited node: Missing\n"));
}

TEST_CASE("ui: problems are logged, and only problem blocks appear without debug") {
    UiFixture ui;
    ui.files["T.toc"] = "Good.xml\nBad.xml\nMissing.xml\nBroken.xml\n";
    ui.files["Good.xml"] = R"(<Ui><Frame name="Fine"/></Ui>)";
    ui.files["Bad.xml"] = R"(<Ui>
  <Include/>
  <Frame virtual="true"/>
  <Frame name="Twice" virtual="true"/>
  <Frame name="Twice" virtual="true"/>
  <Widget name="Unknown"/>
  <Frame name="Loop" inherits="Loop"/>
</Ui>)";
    ui.files["Broken.xml"] = "<Ui><Frame></Ui>";
    CHECK(ui.load("T.toc", 0) == "** Loading table of contents T.toc\n"
                                 "++ Loading file Bad.xml\n"
                                 "Element 'Include' without file attribute\n"
                                 "Unnamed virtual node at top level\n"
                                 "Virtual object named Twice already exists\n"
                                 "Unknown frame type: Widget\n"
                                 "Couldn't find inherited node: Loop\n"
                                 "Couldn't open Missing.xml\n"
                                 "Couldn't parse XML in Broken.xml\n");
    CHECK(ui.log.problemCount() == 7);
    CHECK(ui.registry.findFrame("Fine") != nullptr);
}

TEST_CASE("ui: Lua files and scripts run, with the client's compat globals") {
    UiFixture ui;
    ui.files["T.toc"] = "Strings.lua\nA.xml\nFails.lua\n";
    ui.files["Strings.lua"] = "GREETING = format('%s %d', 'hello', 3)";
    ui.files["Lib\\Helper.lua"] = "HELPER = strupper('x') .. tostring(floor(sin(90) + 0.5)) .. ('  y '):trim()";
    ui.files["A.xml"] = R"(<Ui>
  <Script file="Lib\..\Lib\Helper.lua"/>
  <Script>INLINE = getn({1, 2, 3}) .. mod(7, 4)</Script>
  <Script>error("inline errors go to the error handler, not the log")</Script>
</Ui>)";
    ui.files["Fails.lua"] = "local x = nil + 1";
    const auto text = ui.load("T.toc");
    CHECK(ui.global("GREETING") == "hello 3");
    CHECK(ui.global("HELPER") == "X1y");
    CHECK(ui.global("INLINE") == "33");
    CHECK(text.contains("Fails.lua:1: attempt to perform arithmetic on a nil value\n"));
    CHECK_FALSE(text.contains("inline errors"));
    REQUIRE(ui.vm.errors().size() == 2);
    CHECK(ui.vm.errors()[0].contains("inline errors go to the error handler"));
}

TEST_CASE("ui: the VM keeps only the last Lua errors and counts them all (T-0400)") {
    auto vm = ow::ui::ScriptVm::create();
    REQUIRE(vm);
    constexpr std::size_t kRuns = ow::ui::ScriptVm::kKeptErrors + 36;
    std::size_t failed = 0;
    for (std::size_t i = 0; i < kRuns; ++i) {
        failed += vm->run(std::format("error('failure {}', 0)", i), "=t") ? 0U : 1U;
    }
    CHECK(failed == kRuns);
    CHECK(vm->errorCount() == kRuns);
    REQUIRE(vm->errors().size() == ow::ui::ScriptVm::kKeptErrors);
    CHECK(vm->errors().front() == "failure 36");
    CHECK(vm->errors().back() == std::format("failure {}", kRuns - 1));
    CHECK(vm->run("X = 1", "=t"));
    CHECK(vm->errorCount() == kRuns);
}

TEST_CASE("ui: events reach the frames that registered them, in registration order") {
    UiFixture ui;
    ui.files["T.toc"] = "A.lua\n";
    ui.files["A.lua"] = R"(
LOG = ""
local function frame(tag)
    local f = CreateFrame("Frame")
    f:SetScript("OnEvent", function(self, event, a) LOG = LOG .. tag .. ":" .. event .. ":" .. (a or "-") .. " " end)
    return f
end
B = frame("b"); A = frame("a"); C = frame("c")
A:RegisterEvent("PING"); B:RegisterEvent("ping"); B:RegisterEvent("PING") -- once, whatever the case
C:RegisterEvent("PONG")
)";
    ui.load("T.toc", 0);
    const std::string arg = "x";
    ui.script->fireEvent("PING", std::span(&arg, 1));
    CHECK(ui.global("LOG") == "a:PING:x b:PING:x ");
    CHECK(ui.vm.run("assert(B:IsEventRegistered('PING')); B:UnregisterEvent('Ping'); C:UnregisterAllEvents()", "t"));
    ui.vm.run("LOG = ''", "t");
    ui.script->fireEvent("PING");
    ui.script->fireEvent("PONG");
    CHECK(ui.global("LOG") == "a:PING:- ");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("ui: a handler may register and unregister frames while an event is delivered") {
    UiFixture ui;
    ui.files["T.toc"] = "A.lua\n";
    ui.files["A.lua"] = R"(
COUNT = 0
local first = CreateFrame("Frame")
local second = CreateFrame("Frame")
local more = {}
for i = 1, 200 do more[i] = CreateFrame("Frame") end
first:RegisterEvent("GO")
second:RegisterEvent("GO")
first:SetScript("OnEvent", function()
    for i = 1, 200 do more[i]:RegisterEvent("GO") end -- they hear the next one
    second:UnregisterEvent("GO")                                  -- still hears this one
    COUNT = COUNT + 1
end)
second:SetScript("OnEvent", function() COUNT = COUNT + 10 end)
)";
    ui.load("T.toc", 0);
    ui.script->fireEvent("GO");
    CHECK(ui.global("COUNT") == "11");
    ui.script->fireEvent("GO"); // first again (+1), and the 200 without a handler
    CHECK(ui.global("COUNT") == "12");
    CHECK(ui.vm.errors().empty());
}

// The whole glue UI and the whole in-game FrameXML, measured against the original client's own logs
// (Logs/GlueXML.log and FrameXML.log with FrameXML_Debug 1, docs/re/ui.md): the counts below are
// what those logs list. The logs themselves are not in the repository (Blizzard frame names).
TEST_CASE("ui: GlueXML and FrameXML load like the original" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto reader = [&](std::string_view path) -> std::optional<std::string> {
        auto data = fs.read(path);
        if (!data) {
            return std::nullopt;
        }
        return std::string(ow::core::asChars(std::span<const std::uint8_t>(*data)));
    };
    const auto count = [](const std::string& text, std::string_view prefix) {
        std::size_t n = 0;
        for (std::size_t pos = 0; (pos = text.find(prefix, pos)) != std::string::npos; ++pos) {
            ++n;
        }
        return n;
    };

    {
        ow::ui::FrameRegistry registry(ow::ui::kGlueFrameTypes);
        auto vm = ow::ui::ScriptVm::create();
        REQUIRE(vm.has_value());
        ow::ui::LoadLog log;
        const auto script = ow::ui::FrameScript::create(*vm, registry);
        script->registerGlueApi();
        // AccountLogin_OnLoad sets the login background's model, which the client loads (T-0242).
        script->modelInfo = [&](std::string_view path) -> std::optional<ow::ui::FrameScript::ModelInfo> {
            const auto data = fs.read(ow::formats::m2Path(path));
            const auto m2 = data ? ow::formats::parseM2(*data) : std::unexpected(std::string("missing"));
            if (!m2) {
                return std::nullopt;
            }
            return ow::ui::FrameScript::ModelInfo{.box = m2->bounds, .cameras = m2->cameras.size(), .sequences = {}};
        };
        ow::ui::FrameXmlLoader(reader, registry, *script, 1).loadToc("Interface\\GlueXML\\GlueXML.toc", log);
        const auto text = log.text();
        CHECK(count(text, "\n") == 683);
        CHECK(count(text, "++ Loading file ") == 31);
        CHECK(registry.templateCount() == 71);
        CHECK(log.problemCount() == 0);
        CHECK(registry.findFrame("AccountLoginPasswordEdit") != nullptr);
        // Measured against the original at the login screen (T-0146): its GetNumFrames() answers
        // **1018**, ours 934, and comparing the *names* one by one shows our frames are a strict subset
        // of its list - we create nothing it does not (checked again in T-0114). 846 before layout: the
        // option lists' OnLoad (OptionsList_OnLoad) fills its height with `*FrameCategoryFrameButton*`s,
        // which takes real heights (T-0114). Still missing: extra drop-down rows (our stubs answer with
        // one entry each; T-0154) and its 76 Font objects (T-0217). `owtool ui load --list-frames` prints
        // our names for that diff. 580 was the number before the handlers ran (T-0041's XML-only count).
        CHECK(registry.frames().size() == 934);
        // A handler that ran twice would create its frames twice, and the count above hides that: the
        // only names that repeat are the two the XML leaves unnamed.
        std::set<std::string> names;
        for (const auto& frame : registry.frames()) {
            names.insert(frame->name());
        }
        CHECK(names.size() + 1 == registry.frames().size()); // only the two unnamed frames repeat
    }
    {
        ow::ui::FrameRegistry registry(ow::ui::kGameFrameTypes);
        auto vm = ow::ui::ScriptVm::create();
        REQUIRE(vm.has_value());
        ow::ui::LoadLog log;
        const auto script = ow::ui::FrameScript::create(*vm, registry);
        ow::ui::FrameXmlLoader(reader, registry, *script, 1).loadToc("Interface\\FrameXML\\FrameXML.toc", log);
        CHECK(count(log.text(), "++ Loading file ") == 133);
        CHECK(registry.templateCount() == 311);
        // 4945 was the XML-only count; with the frame scripts running 4994 (T-0113, T-0146), and 5182 with
        // layout: the option, raid-info and title lists create as many buttons as their height holds (T-0114).
        CHECK(registry.frames().size() == 5182);
    }
}

// A Lua error is echoed once by the client's error handler; T-0515's second error came from
// UIPanelTemplates.lua:365, where a scrolling edit box's cursorOffset was still nil because our edit box
// never fired OnCursorChanged. The same error twice makes ScriptErrorsFrame_Update take its SetText-less
// branch, which is where the scroll template reads the offset.
TEST_CASE("ui: the error handler's scrolling edit box has a cursor offset (T-0515)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto created = ow::ui::Interface::create(
        fs, {.game = true, .screenWidth = 1280.0f, .screenHeight = 800.0f, .pixelHeight = 800.0f});
    REQUIRE(created.has_value());
    ow::ui::Interface& ui = **created;
    ow::ui::LoadLog log;
    REQUIRE(ui.load("Interface\\FrameXML\\FrameXML.toc", log));
    CHECK(ui.vm().run("error('T-0515 probe', 0)", "test") == false);
    CHECK(ui.vm().run("error('T-0515 probe', 0)", "test") == false);
    REQUIRE(ui.vm().errors().size() >= 2);
    CHECK(std::ranges::any_of(ui.vm().errors(),
                              [](const std::string& message) { return message.contains("T-0515 probe"); }));
    for (const auto& message : ui.vm().errors()) {
        INFO(message);
        CHECK(message.find("error handler:") == std::string::npos);
    }
}
