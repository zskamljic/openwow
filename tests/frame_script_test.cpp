/// @file frame_script_test.cpp
/// The frame-script layer (FrameScript, the frame methods): handlers, their globals, events, and the
/// lifetime rules the T-0152 review broke under ASan.

#include "ui_fixture.hpp"

#include "ow/ui/frame_xml.hpp"

#include <doctest/doctest.h>

#include <array>
#include <memory>
#include <span>
#include <string>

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

TEST_CASE("frame script: frames made from one <Scripts> node own their handlers") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Tmpl" virtual="true"><Scripts><OnShow>SHOWN = (SHOWN or 0) + 1</OnShow></Scripts></Frame>
  <Frame name="FA" inherits="Tmpl"/>
  <Frame name="FB" inherits="Tmpl"/>
  <Script>
    FA:SetScript("OnShow", nil)
    for i = 1, 20 do local f = CreateFrame("Frame"); f:SetScript("OnShow", function() WRONG = "yes" end) end
    FB:Hide(); FB:Show()
    FA:Hide(); FA:Show()
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("WRONG") == "<nil>");
    CHECK(ui.global("SHOWN") == "1");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame script: a node's own handler replaces its template's") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Tmpl" virtual="true"><Scripts><OnLoad>WHO = "template"</OnLoad></Scripts></Frame>
  <Frame name="Own" inherits="Tmpl"><Scripts><OnLoad>WHO = "own"</OnLoad></Scripts></Frame>
  <Frame name="Cleared" inherits="Tmpl"><Scripts><OnLoad/></Scripts></Frame>
  <Script>CLEARED = tostring(Cleared:GetScript("OnLoad"))</Script>
</Ui>)");
    CHECK(ui.global("WHO") == "own");
    CHECK(ui.global("CLEARED") == "nil");
}

TEST_CASE("frame script: OnLoad runs after the children's, OnShow before the children's") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Outer">
    <Scripts><OnLoad>ORDER = (ORDER or "") .. "outer "</OnLoad></Scripts>
    <Frames>
      <Frame name="$parentA"><Scripts><OnLoad>ORDER = (ORDER or "") .. "a "</OnLoad></Scripts></Frame>
      <Frame name="$parentB"><Scripts><OnLoad>ORDER = (ORDER or "") .. "b "</OnLoad></Scripts></Frame>
    </Frames>
  </Frame>
  <Script>
    SHOWN = ""
    for _, f in ipairs({Outer, OuterA, OuterB}) do
      f:SetScript("OnShow", function(self) SHOWN = SHOWN .. self:GetName() .. " " end)
    end
    Outer:Hide(); Outer:Show()
  </Script>
</Ui>)");
    CHECK(ui.global("ORDER") == "a b outer ");
    CHECK(ui.global("SHOWN") == "Outer OuterA OuterB ");
}

TEST_CASE("frame script: an OnEvent handler may create frames") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    local f = CreateFrame("Frame")
    f:RegisterEvent("TEST")
    f:SetScript("OnEvent", function() for i = 1, 200 do CreateFrame("Frame"):RegisterEvent("TEST") end DONE = "1" end)
    CreateFrame("Frame"):RegisterEvent("OTHER")
</Script></Ui>)");
    ui.script->fireEvent("TEST");
    INFO(errors(ui));
    CHECK(ui.global("DONE") == "1");
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame script: an OnShow handler may add children to its parent") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    P = CreateFrame("Frame"); P:Hide()
    local c = CreateFrame("Frame", nil, P)
    c:SetScript("OnShow", function() for i = 1, 200 do CreateFrame("Frame", nil, P) end end)
    local late = CreateFrame("Frame", nil, P)
    late:SetScript("OnShow", function() LATE = "1" end)
    P:Show()
    COUNT = P:GetNumChildren()
</Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("COUNT") == "202");
    CHECK(ui.global("LATE") == "1"); // a child that was there before the handler ran still hears it
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame script: CreateFrame needs a live loader, and fails cleanly without one") {
    UiFixture ui;
    loadXml(ui, "<Ui/>");
    CHECK(ui.vm.run("RUNTIME = CreateFrame('Frame', 'Runtime') and 'made'", "t"));
    CHECK(ui.global("RUNTIME") == "made");
    ui.loader.reset();
    CHECK(ui.script->frameFactory() == nullptr);
    CHECK_FALSE(ui.vm.run("CreateFrame('Frame')", "t"));
    CHECK(ui.vm.errors().back().contains("CreateFrame: couldn't create a Frame"));
}

TEST_CASE("frame script: a second loader stays the factory when the first one goes") {
    UiFixture ui;
    auto first = std::make_unique<ow::ui::FrameXmlLoader>(nullptr, ui.registry, *ui.script);
    ow::ui::FrameXmlLoader const second(nullptr, ui.registry, *ui.script);
    first.reset();
    CHECK(ui.script->frameFactory() != nullptr);
    CHECK(ui.vm.run("assert(CreateFrame('Frame'))", "t"));
}

TEST_CASE("frame script: SetParent refuses a loop with the client's message") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    A = CreateFrame("Frame", "LoopA"); B = CreateFrame("Frame", "LoopB", A); C = CreateFrame("Frame", nil, B)
    OK1, ERR1 = pcall(A.SetParent, A, C)
    OK2, ERR2 = pcall(A.SetParent, A, A)
    B:SetParent(nil); A:SetParent(B)
    MOVED = A:GetParent() == B and B:GetParent() == nil and "yes" or "no"
</Script></Ui>)");
    CHECK(ui.global("OK1") == "<nil>"); // lua_tostring(false) is NULL
    CHECK(ui.global("ERR1").contains("LoopA:SetParent(): Would create a loop parenting to <unnamed>"));
    CHECK(ui.global("ERR2").contains("LoopA:SetParent(): Would create a loop parenting to LoopA"));
    CHECK(ui.global("MOVED") == "yes");
}

TEST_CASE("frame script: replacing a backdrop destroys its old regions and invalidates retained tables") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    F = CreateFrame("Frame", "BackdropFrame")
    F:SetBackdrop({bgFile = "background", edgeFile = "edge"})
    local old = {F:GetRegions()}
    F:SetBackdrop({bgFile = "background", edgeFile = "edge"})
    local ok, err = pcall(function() old[1]:GetTexture() end)
    DELETED = tostring(err)
    local other = F:CreateTexture()
    other:SetPoint("TOPLEFT", F:GetRegions(), "BOTTOMRIGHT")
    other:SetPoint("BOTTOMRIGHT", F, "BOTTOMRIGHT")
    for i = 1, 100 do F:SetBackdrop({bgFile = "background", edgeFile = "edge"}) end
    COUNT = F:GetNumRegions()
    POINTS = other:GetNumPoints()
</Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("DELETED").contains("Attempt to find 'this' in non-framescript object"));
    CHECK(ui.global("COUNT") == "10");
    CHECK(ui.registry.regions().size() == 10);
    CHECK(ui.global("POINTS") == "1"); // the anchor on a replaced piece went with it, the other stays
    CHECK(ui.vm.errors().empty());
}

TEST_CASE("frame script: HookScript runs the old handler, then the hook, with the same arguments") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    LOG = ""
    local f = CreateFrame("Frame")
    f:SetScript("OnEvent", function(self, event, a) LOG = LOG .. "old:" .. event .. a .. " " end)
    f:HookScript("OnEvent", function(self, event, a) LOG = LOG .. "hook:" .. event .. a .. " " end)
    f:RegisterEvent("E")
    local g = CreateFrame("Frame")
    g:HookScript("OnShow", function() LOG = LOG .. "alone " end) -- no handler yet: the hook is the handler
    g:Hide(); g:Show()
</Script></Ui>)");
    const std::string arg = "1";
    ui.script->fireEvent("E", std::span(&arg, 1));
    CHECK(ui.global("LOG") == "alone old:E1 hook:E1 ");
}

TEST_CASE("frame script: this, event and argN are globals during a handler and restored after it") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    this = "outer"; arg1 = "keep"
    local f = CreateFrame("Frame", "Hearer")
    f:SetScript("OnEvent", function() SEEN = this:GetName() .. " " .. event .. " " .. arg1 .. " " .. arg10 end)
    f:RegisterEvent("MANY")
</Script></Ui>)");
    std::array<std::string, 10> args;
    for (std::size_t i = 0; i < args.size(); ++i) {
        args[i] = std::to_string(i + 1);
    }
    ui.script->fireEvent("MANY", args);
    CHECK(ui.global("SEEN") == "Hearer MANY 1 10");
    CHECK(ui.global("this") == "outer");
    CHECK(ui.global("arg1") == "keep");
    CHECK(ui.global("arg10") == "<nil>");
    CHECK(ui.global("event") == "<nil>");
}

TEST_CASE("frame script: SetAttribute runs OnAttributeChanged with the name and the value") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    local f = CreateFrame("Frame")
    f:SetScript("OnAttributeChanged", function(self, name, value) CHANGED = name .. "=" .. tostring(value) end)
    f:SetAttribute("type", "spell")
    GOT = f:GetAttribute("type")
    f:SetAttribute("type", nil)
    GONE = tostring(f:GetAttribute("type"))
</Script></Ui>)");
    CHECK(ui.global("GOT") == "spell");
    CHECK(ui.global("CHANGED") == "type=nil");
    CHECK(ui.global("GONE") == "nil");
}

TEST_CASE("frame script: Click runs PreClick, OnClick and PostClick on an enabled button") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Script>
    LOG = ""
    local b = CreateFrame("Button")
    for _, h in ipairs({"PostClick", "OnClick", "PreClick"}) do
      b:SetScript(h, function(self, button, down) LOG = LOG .. h .. ":" .. button .. ":" .. tostring(down) .. " " end)
    end
    b:Click("RightButton", true)
    b:Disable(); b:Click()
</Script></Ui>)");
    CHECK(ui.global("LOG") == "PreClick:RightButton:true OnClick:RightButton:true PostClick:RightButton:true ");
}

namespace {

// FIRE_INNER() from Lua: fires "INNER" from inside a handler, as the client does when a handler's API
// call raises an event of its own.
int fireInner(lua_State* L) {
    auto* script = static_cast<ow::ui::FrameScript*>(lua_touserdata(L, lua_upvalueindex(1)));
    script->fireEvent("INNER");
    return 0;
}

} // namespace

TEST_CASE("frame script: an event fired inside a handler stacks on the outer one, without allocating once warm") {
    UiFixture ui;
    lua_pushlightuserdata(ui.vm.state(), ui.script.get());
    lua_pushcclosure(ui.vm.state(), fireInner, 1);
    lua_setfield(ui.vm.state(), LUA_GLOBALSINDEX, "FIRE_INNER");
    loadXml(ui, R"(<Ui><Script>
    LOG = ""
    local function frame(tag, f)
        local frame = CreateFrame("Frame")
        frame:SetScript("OnEvent", function(self, event) LOG = LOG .. tag .. ":" .. event .. " "; if f then f() end end)
        return frame
    end
    LATE = frame("late")
    local a = frame("a", FIRE_INNER)
    local b = frame("b")
    local c = frame("c", function() LATE:RegisterEvent("OUTER") end)
    local d = frame("d")
    a:RegisterEvent("OUTER"); b:RegisterEvent("OUTER")
    c:RegisterEvent("INNER"); d:RegisterEvent("INNER")
</Script></Ui>)");
    ui.script->fireEvent("OUTER");
    // The inner event runs in full inside a's handler; LATE, registered during it, hears the next OUTER.
    CHECK(ui.global("LOG") == "a:OUTER c:INNER d:INNER b:OUTER ");
    CHECK(errors(ui).empty());

    ui.vm.run("LOG = ''", "t");
    ui.script->fireEvent("OUTER"); // warm: three outer frames (LATE now too) and the two inner ones
    CHECK(ui.global("LOG") == "a:OUTER c:INNER d:INNER b:OUTER late:OUTER ");
    const auto warm = ui.script->dispatchCapacity();
    CHECK(warm >= 5); // both slices at once
    for (int i = 0; i < 50; ++i) {
        ui.script->fireEvent("OUTER");
    }
    CHECK(ui.script->dispatchCapacity() == warm);
}
