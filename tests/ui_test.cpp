#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/ui/frame_xml.hpp"
#include "ow/ui/toc.hpp"
#include "ow/ui/xml.hpp"
#include "ow/vfs/filesystem.hpp"

#include "ow_luacpp.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>

namespace {

// A UI made of in-memory files, loaded with the glue frame types at debug level 1 unless told
// otherwise.
struct UiFixture {
    std::map<std::string, std::string> files;
    ow::ui::FrameRegistry registry{ow::ui::kGlueFrameTypes};
    ow::ui::ScriptVm vm = *ow::ui::ScriptVm::create();
    std::unique_ptr<ow::ui::FrameScript> script = ow::ui::FrameScript::create(vm, registry);
    ow::ui::LoadLog log;

    std::string load(std::string_view toc, int debugLevel = 1) {
        const auto reader = [this](std::string_view path) -> std::optional<std::string> {
            const auto it = files.find(std::string(path));
            return it == files.end() ? std::nullopt : std::optional(it->second);
        };
        ow::ui::FrameXmlLoader loader(reader, registry, *script, debugLevel);
        loader.loadToc(toc, log);
        return log.text();
    }

    std::string global(const char* name) {
        lua_getfield(vm.state(), LUA_GLOBALSINDEX, name);
        const char* value = lua_tostring(vm.state(), -1);
        std::string out = value != nullptr ? value : "<nil>";
        lua_pop(vm.state(), 1);
        return out;
    }
};

std::string names(const ow::ui::Frame& frame) {
    std::string out;
    for (const auto* child : frame.children()) out += (out.empty() ? "" : " ") + child->name();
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
    auto& unnamed = registry.createFrame("Frame", "", &named);
    CHECK(ow::ui::resolveParentName("$parentButton", &unnamed) == "OuterButton");
    CHECK(ow::ui::resolveParentName("$PARENTButton", &named) == "OuterButton");
    CHECK(ow::ui::resolveParentName("$parentButton", nullptr) == "Button");
    CHECK(ow::ui::resolveParentName("My$parent", &named) == "My$parent"); // prefix only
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

// (Frames are created at load: CreateFrame after the loader is gone is T-0153.)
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
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const auto reader = [&](std::string_view path) -> std::optional<std::string> {
        auto data = fs.read(path);
        if (!data) return std::nullopt;
        return std::string(ow::core::asChars(std::span<const std::uint8_t>(*data)));
    };
    const auto count = [](const std::string& text, std::string_view prefix) {
        std::size_t n = 0;
        for (std::size_t pos = 0; (pos = text.find(prefix, pos)) != std::string::npos; ++pos) ++n;
        return n;
    };

    {
        ow::ui::FrameRegistry registry(ow::ui::kGlueFrameTypes);
        auto vm = ow::ui::ScriptVm::create();
        REQUIRE(vm.has_value());
        ow::ui::LoadLog log;
        const auto script = ow::ui::FrameScript::create(*vm, registry);
        script->registerGlueApi();
        ow::ui::FrameXmlLoader(reader, registry, *script, 1).loadToc("Interface\\GlueXML\\GlueXML.toc", log);
        const auto text = log.text();
        CHECK(count(text, "\n") == 683);
        CHECK(count(text, "++ Loading file ") == 31);
        CHECK(registry.templateCount() == 71);
        CHECK(log.problemCount() == 0);
        CHECK(registry.findFrame("AccountLoginPasswordEdit") != nullptr);
        // Measured against the original at the login screen (T-0146): its GetNumFrames() answers
        // **1018**, ours 846, and comparing the *names* one by one shows our frames are a strict subset
        // of its list - we create nothing it does not. The 495 names we lack are its native option
        // widgets (264 `*FrameCategoryFrame*`, which its own C++ registers: the shipped Lua has two
        // call sites and its categoryList holds 1 and 2), 154 extra drop-down rows (our stubs answer
        // with one entry each; 874 while GetRefreshRates still offered eight, T-0154) and its 76 Font objects (T-0114).
        // `owtool ui load --list-frames` prints our names for that diff. 580 was the number before the handlers ran
        // (T-0041's XML-only count).
        CHECK(registry.frames().size() == 846);
        // A handler that ran twice would create its frames twice, and the count above hides that: the
        // only names that repeat are the two the XML leaves unnamed.
        std::set<std::string> names;
        for (const auto& frame : registry.frames()) names.insert(frame->name());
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
        // 4945 was the XML-only count; with the frame scripts running it is 4994 (T-0113, T-0146).
        CHECK(registry.frames().size() == 4994);
    }
}
