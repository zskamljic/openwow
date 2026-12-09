/// @file ui_input_test.cpp
/// The mouse and the keyboard into the frames (T-0243): the frame under the mouse, clicks, edit boxes and
/// keyboard frames (docs/re/ui.md "Input"), then the real login screen typed into and submitted.
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/ui/input.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/widget.hpp"
#include "ow/ui/xml.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <array>
#include <string>
#include <utility>
#include <vector>

using ow::test::UiFixture;
namespace ui = ow::ui;

namespace {

constexpr ui::Screen kScreen{.width = 1024.0f, .height = 768.0f};

std::string loadXml(UiFixture& ui, std::string xml) {
    ui.files["T.toc"] = "A.xml\n";
    ui.files["A.xml"] = std::move(xml);
    return ui.load("T.toc", 0);
}

std::string errors(const UiFixture& ui) {
    std::string out;
    for (const auto& e : ui.vm.errors()) {
        out += e + "\n";
    }
    return out;
}

ui::Frame& frame(const UiFixture& ui, const char* name) {
    ui::Frame* found = ui.registry.findFrame(name);
    REQUIRE(found != nullptr);
    return *found;
}

// A click at (x, y): over, press, release.
void clickAt(ui::InputRouter& input, float x, float y, ui::MouseButton button = ui::MouseButton::Left) {
    input.mouseMove(x, y);
    input.mouseDown(button);
    input.mouseUp(button);
}

// Every frame below is anchored at the screen's bottom left, so its rectangle is its offset and size.
constexpr const char* kBox =
    R"(<Anchors><Anchor point="BOTTOMLEFT" relativeTo="UIParent"><Offset x="%X" y="%Y"/></Anchor></Anchors>)";

std::string box(float x, float y) {
    std::string out = kBox;
    out.replace(out.find("%X"), 2, std::to_string(x));
    out.replace(out.find("%Y"), 2, std::to_string(y));
    return out;
}

} // namespace

TEST_CASE("ui input: the frame under the mouse is the top mouse frame, inside its hit rect insets") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <Frame name="Low" enableMouse="true"><Size x="100" y="100"/>)" +
                    box(0, 0) + R"(
    <Scripts>
      <OnEnter>LOG = (LOG or "") .. "+low" .. tostring(motion) .. ","</OnEnter>
      <OnLeave>LOG = (LOG or "") .. "-low" .. tostring(motion) .. ","</OnLeave>
    </Scripts>
  </Frame>
  <Frame name="High" enableMouse="true" frameStrata="HIGH"><Size x="50" y="50"/>)" +
                    box(40, 40) + R"(
    <HitRectInsets><AbsInset left="10" right="0" top="0" bottom="0"/></HitRectInsets>
    <Scripts>
      <OnEnter>LOG = (LOG or "") .. "+high,"</OnEnter>
      <OnLeave>LOG = (LOG or "") .. "-high,"</OnLeave>
    </Scripts>
  </Frame>
  <Frame name="Deaf"><Size x="1000" y="1000"/>)" +
                    box(0, 0) + R"(</Frame>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    CHECK(input.frameAt(10, 10) == &frame(ui, "Low"));
    CHECK(input.frameAt(60, 60) == &frame(ui, "High"));
    CHECK(input.frameAt(45, 60) == &frame(ui, "Low")); // inside High's rectangle, outside its insets
    CHECK(input.frameAt(500, 500) == nullptr);         // Deaf does not take the mouse
    input.mouseMove(10, 10);
    input.mouseMove(60, 60);
    input.mouseMove(500, 500);
    CHECK(ui.global("LOG") == "+lowtrue,-lowtrue,+high,-high,");
    CHECK(input.hovered() == nullptr);

    // A frame hidden under a still mouse is left when the input next updates, not by motion.
    input.mouseMove(10, 10);
    frame(ui, "Low").setShownAndLink(false);
    input.update(0.0f);
    CHECK(ui.global("LOG") == "+lowtrue,-lowtrue,+high,-high,+lowtrue,-lowfalse,");
    CHECK(errors(ui).empty());
}

TEST_CASE("ui input: a button clicks on the release over it, for the clicks it registered") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <Button name="B"><Size x="100" y="20"/>)" +
                    box(0, 0) + R"(
    <Scripts>
      <OnMouseDown>LOG = (LOG or "") .. "down " .. button .. " " .. self:GetButtonState() .. ","</OnMouseDown>
      <PreClick>LOG = (LOG or "") .. "pre,"</PreClick>
      <OnClick>LOG = (LOG or "") .. "click " .. button .. " " .. tostring(down) .. ","</OnClick>
      <PostClick>LOG = (LOG or "") .. "post,"</PostClick>
    </Scripts>
  </Button>
  <CheckButton name="C"><Size x="20" y="20"/>)" +
                    box(200, 0) + R"(
    <Scripts><OnClick>CHECKED = tostring(self:GetChecked())</OnClick></Scripts>
  </CheckButton>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    const ui::Frame& b = frame(ui, "B");
    CHECK(b.mouseEnabled); // buttons take the mouse without enableMouse

    input.mouseMove(10, 10);
    input.mouseDown(ui::MouseButton::Left);
    CHECK(b.pushed);
    input.mouseUp(ui::MouseButton::Left);
    CHECK_FALSE(b.pushed);
    CHECK(ui.global("LOG") == "down LeftButton NORMAL,pre,click LeftButton false,post,");

    // Released away from it: no click.
    ui.vm.run("LOG = ''", "t");
    input.mouseDown(ui::MouseButton::Left);
    input.mouseMove(500, 500);
    input.mouseUp(ui::MouseButton::Left);
    CHECK(ui.global("LOG") == "down LeftButton NORMAL,");
    // The right button is not registered by default; AnyUp registers it.
    ui.vm.run("LOG = ''", "t");
    clickAt(input, 10, 10, ui::MouseButton::Right);
    CHECK(ui.global("LOG") == "down RightButton NORMAL,");
    ui.vm.run("LOG = '' B:RegisterForClicks('AnyUp')", "t");
    clickAt(input, 10, 10, ui::MouseButton::Right);
    CHECK(ui.global("LOG") == "down RightButton NORMAL,pre,click RightButton false,post,");
    // Disabled: pressed but never clicked.
    ui.vm.run("LOG = '' B:Disable()", "t");
    clickAt(input, 10, 10);
    CHECK(ui.global("LOG") == "down LeftButton DISABLED,");

    // A check button flips before its OnClick runs.
    clickAt(input, 210, 10);
    CHECK(ui.global("CHECKED") == "1");
    clickAt(input, 210, 10);
    CHECK(ui.global("CHECKED") == "nil");
    CHECK(errors(ui).empty());
}

TEST_CASE("ui input: the frame pressed first holds the mouse until every button is up") {
    // orig: CSimpleTop's mouse down 0x00495470 and up 0x004947A0, CSimpleButton's 0x0096FA80 and 0x0096FB60.
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <Button name="B"><Size x="100" y="20"/>)" +
                    box(0, 0) + R"(
    <Scripts>
      <OnLoad>self:RegisterForClicks("AnyUp")</OnLoad>
      <OnMouseDown>LOG = (LOG or "") .. "down " .. button .. " " .. self:GetButtonState() .. ","</OnMouseDown>
      <OnMouseUp>LOG = (LOG or "") .. "up " .. button .. ","</OnMouseUp>
      <OnClick>LOG = (LOG or "") .. "click " .. button .. ","</OnClick>
    </Scripts>
  </Button>
  <Frame name="F" enableMouse="true"><Size x="100" y="20"/>)" +
                    box(300, 0) + R"(
    <Scripts>
      <OnMouseDown>LOG = (LOG or "") .. "F down " .. button .. ","</OnMouseDown>
      <OnMouseUp>LOG = (LOG or "") .. "F up " .. button .. ","</OnMouseUp>
    </Scripts>
  </Frame>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    const ui::Frame& b = frame(ui, "B");
    const auto left = ui::MouseButton::Left;
    const auto right = ui::MouseButton::Right;

    // The second button's release clicks and lets the button go NORMAL; the first one's then is no click.
    input.mouseMove(10, 10);
    CHECK(input.mouseDown(left));
    CHECK(input.mouseDown(right));
    CHECK(b.pushed);
    input.mouseUp(right);
    CHECK_FALSE(b.pushed);
    input.mouseUp(left);
    CHECK(ui.global("LOG") == "down LeftButton NORMAL,down RightButton PUSHED,up RightButton,click RightButton,"
                              "up LeftButton,");

    // Released in the order pressed: the first release clicks.
    ui.vm.run("LOG = ''", "t");
    input.mouseDown(left);
    input.mouseDown(right);
    input.mouseUp(left);
    input.mouseUp(right);
    CHECK(ui.global("LOG") == "down LeftButton NORMAL,down RightButton PUSHED,up LeftButton,click LeftButton,"
                              "up RightButton,");

    // Moved onto F while held: the next press and both releases still go to B, which is no longer under the
    // mouse, so nothing clicks and F hears nothing.
    ui.vm.run("LOG = ''", "t");
    input.mouseDown(left);
    input.mouseMove(310, 10);
    CHECK(input.mouseDown(right));
    CHECK(input.mouseUp(left));
    CHECK(input.mouseUp(right));
    CHECK_FALSE(b.pushed);
    CHECK(ui.global("LOG") == "down LeftButton NORMAL,down RightButton PUSHED,up LeftButton,up RightButton,");

    // Every button up: the next press goes to the frame under the mouse again.
    ui.vm.run("LOG = ''", "t");
    clickAt(input, 310, 10, right);
    CHECK(ui.global("LOG") == "F down RightButton,F up RightButton,");

    // A press over nothing is not the UI's, and holds nothing for a later press over a frame.
    ui.vm.run("LOG = ''", "t");
    input.mouseMove(600, 600);
    CHECK_FALSE(input.mouseDown(left));
    input.mouseMove(310, 10);
    CHECK(input.mouseDown(right));
    CHECK(input.mouseUp(left)); // F holds the mouse now: the world's release goes to it too
    CHECK(input.mouseUp(right));
    CHECK(ui.global("LOG") == "F down RightButton,F up LeftButton,F up RightButton,");
    CHECK(errors(ui).empty());
}

TEST_CASE("ui input: an edit box takes the focus, the typed text and its keys") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <EditBox name="Name" letters="5"><Size x="100" y="20"/>)" +
                    box(0, 0) + R"(
    <Scripts>
      <OnEditFocusGained>LOG = (LOG or "") .. "gained,"</OnEditFocusGained>
      <OnEditFocusLost>LOG = (LOG or "") .. "lost,"</OnEditFocusLost>
      <OnTextChanged>CHANGED = self:GetText() .. ":" .. tostring(userInput)</OnTextChanged>
      <OnTabPressed>Pass:SetFocus()</OnTabPressed>
      <OnEnterPressed>LOG = (LOG or "") .. "enter,"</OnEnterPressed>
    </Scripts>
    <FontString/>
    <TextInsets><AbsInset left="12" right="5" top="0" bottom="5"/></TextInsets>
  </EditBox>
  <EditBox name="Pass" password="1"><Size x="100" y="20"/>)" +
                    box(0, 100) + R"(
    <Scripts><OnEditFocusGained>LOG = (LOG or "") .. "pass,"</OnEditFocusGained></Scripts>
  </EditBox>
  <EditBox name="Digits" numeric="true"><Size x="100" y="20"/>)" +
                    box(0, 200) + R"(</EditBox>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& name = frame(ui, "Name");
    clickAt(input, 50, 10);
    CHECK(ui.script->focus() == &name);
    CHECK(input.text("héllo!!")); // five letters at most: "!!" do not fit
    CHECK(name.text() == "héllo");
    CHECK(ui.global("CHANGED") == "héllo:true");
    input.keyDown("BACKSPACE");
    input.keyDown("LEFT");
    input.keyDown("LEFT");
    input.text("X"); // two characters back from the end: "hé|ll"
    CHECK(name.text() == "héXll");
    input.keyDown("HOME");
    input.keyDown("DELETE");
    CHECK(name.text() == "éXll");
    CHECK(ui.global("CHANGED") == "éXll:true");
    input.keyDown("BACKSPACE"); // nothing before the cursor
    input.keyDown("DELETE");    // a whole two-byte character
    CHECK(name.text() == "Xll");

    // Its FontString shows the text, inside the insets, from the left.
    const ui::Region* shown = name.part("FontString");
    REQUIRE(shown != nullptr);
    CHECK(shown->text == "Xll");
    CHECK(shown->font.justifyH == "LEFT");
    const auto rect = ui::layoutRect(*shown, kScreen);
    REQUIRE(rect.has_value());
    const ui::UiRect placed = rect.value_or(ui::UiRect{});
    CHECK(placed.left == doctest::Approx(12));
    CHECK(placed.bottom == doctest::Approx(5));
    CHECK(placed.right == doctest::Approx(95));
    // The cursor shows while it has the focus, then blinks.
    const ui::Region* cursor = name.part("EditCursor");
    REQUIRE(cursor != nullptr);
    CHECK(cursor->shown());
    input.update(0.6f);
    CHECK_FALSE(cursor->shown());

    // Tab and Enter run their handlers; the password box shows a star a character.
    input.keyDown("ENTER");
    input.keyDown("TAB");
    ui::Frame& pass = frame(ui, "Pass");
    CHECK(ui.script->focus() == &pass);
    CHECK_FALSE(cursor->shown());
    input.text("pä55");
    CHECK(pass.text() == "pä55");
    CHECK(pass.part("FontString")->text == "****");
    CHECK(ui.global("LOG") == "gained,enter,lost,pass,");

    // SetText from Lua: OnTextChanged with userInput false, the cursor at the end.
    ui.vm.run("Name:SetText('ab')", "t");
    CHECK(ui.global("CHANGED") == "ab:false");
    CHECK(name.edit.cursor == 2);

    // numeric= takes digits only.
    clickAt(input, 50, 210);
    input.text("a1b2");
    CHECK(frame(ui, "Digits").text() == "12");
    CHECK(errors(ui).empty());
}

// T-0515: the client fires OnCursorChanged from its caret layer update (0x009627E0), giving FrameXML's
// scrolling edit boxes the y and height its ScrollingEdit_OnUpdate reads. Our boxes run it as the caret moves.
TEST_CASE("ui input: OnCursorChanged reports the caret's place") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <EditBox name="E"><Size x="100" y="20"/>)" +
                    box(0, 0) + R"(
    <Scripts>
      <OnCursorChanged>CURSOR_COUNT = (CURSOR_COUNT or 0) + 1 CURSOR_OK = tostring(y == 0 and w == 4 and h &gt; 0)</OnCursorChanged>
    </Scripts>
    <FontString/>
  </EditBox>
</Ui>)");
    REQUIRE(ui.vm.run("E:SetText('abc')", "t"));
    REQUIRE(ui.vm.run("E:SetCursorPosition(1)", "t"));
    CHECK(ui.global("CURSOR_COUNT") == "2"); // SetText and SetCursorPosition both move the caret
    CHECK(ui.global("CURSOR_OK") == "true"); // one line, the cursor texture's four units, a positive height
    CHECK(errors(ui).empty());
}

// T-0623: SetText (0x00975E80 -> 0x00966580) runs nothing for the text the box has; anything but a string or a number
// is the usage error. A focus change runs OnCursorChanged.
TEST_CASE("ui input: SetText with the same text runs no OnTextChanged") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <EditBox name="E"><Size x="100" y="20"/>)" +
                    box(0, 0) + R"(
    <Scripts>
      <OnTextChanged>CHANGED = (CHANGED or 0) + 1</OnTextChanged>
      <OnCursorChanged>MOVED = (MOVED or 0) + 1</OnCursorChanged>
    </Scripts>
    <FontString/>
  </EditBox>
</Ui>)");
    REQUIRE(ui.vm.run("E:SetText('')", "t"));
    CHECK(ui.global("CHANGED") == "<nil>");
    CHECK(ui.global("MOVED") == "<nil>");
    REQUIRE(ui.vm.run("E:SetText('abc') E:SetText('abc')", "t"));
    CHECK(ui.global("CHANGED") == "1");
    CHECK(ui.global("MOVED") == "1");
    REQUIRE(ui.vm.run("E:SetText('')", "t"));
    CHECK(ui.global("CHANGED") == "2");
    CHECK(ui.global("MOVED") == "2");
    // Taking and losing the focus moves the caret too (0x00965120, 0x009651F0: +0x2A4 |= 4).
    REQUIRE(ui.vm.run("E:SetFocus()", "t"));
    CHECK(ui.global("MOVED") == "3");
    REQUIRE(ui.vm.run("E:ClearFocus()", "t"));
    CHECK(ui.global("MOVED") == "4");
    REQUIRE(ui.vm.run("E:SetText(12)", "t"));
    CHECK(frame(ui, "E").text() == "12");
    CHECK_FALSE(ui.vm.run("E:SetText(nil)", "t"));
    CHECK(ui.vm.errors().back().find("Usage: E:SetText(\"text\")") != std::string::npos);
}

// T-0518: the login screen's cursor region is 4 x 16 units in the original (GetWidth/GetHeight on
// AccountLoginAccountEdit); ours was one unit wide. The handler above reads the same width.
TEST_CASE("ui input: the edit caret has the client's four-unit width") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><EditBox name="E"><Size x="100" y="20"/>)" + box(0, 0) +
                    R"(
    <FontString/>
  </EditBox>
</Ui>)");
    REQUIRE(ui.vm.run("E:SetText('abc') E:SetFocus()", "t"));
    const ui::Region* cursor = frame(ui, "E").part("EditCursor");
    REQUIRE(cursor != nullptr);
    CHECK(cursor->layout.width == doctest::Approx(4.0f));
    CHECK(cursor->layout.height > 0.0f);
}

// T-0504: 0x00964550 moves a multi-line caret between visual lines, keeping its column; Shift keeps the
// text between the old and new carets selected. A single-line box's Up is still its history.
TEST_CASE("ui input: a multi-line edit box's Up and Down move between lines") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <EditBox name="E" multiLine="true" historyLines="1"><Size x="100" y="60"/>)" +
                    box(0, 0) + R"(
    <Scripts>
      <OnCursorChanged>X = tostring(x) Y = tostring(y) W = tostring(w) H = tostring(h)</OnCursorChanged>
    </Scripts>
    <FontString inherits="GameFontNormal"/>
  </EditBox>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& edit = frame(ui, "E");
    REQUIRE(ui.vm.run("E:SetText('ab\\ncd\\nejkl') E:AddHistoryLine('old') E:SetCursorPosition(10) E:SetFocus()", "t"));
    CHECK(edit.edit.cursor == 10);
    CHECK(ui.global("Y") == "-2"); // two line breaks below the first line, one font height each

    CHECK(input.keyDown("UP"));
    CHECK(edit.edit.cursor == 5); // line 1 has two letters, so column 4 lands before its newline
    CHECK(edit.text() == "ab\ncd\nejkl");
    CHECK(ui.global("Y") == "-1");
    CHECK(input.keyDown("UP"));
    CHECK(edit.edit.cursor == 2);
    CHECK(input.keyDown("UP"));
    CHECK(edit.edit.cursor == 2); // already on the first line
    CHECK(input.keyDown("DOWN"));
    CHECK(edit.edit.cursor == 5);

    // Shift-Up extends the selection from the caret to the line above (0x00964550's selection branch).
    REQUIRE(ui.vm.run("E:SetCursorPosition(7)", "t"));
    const ui::KeyModifiers shift{.shift = true};
    CHECK(input.keyDown("UP", shift));
    CHECK(edit.edit.cursor == 4);
    CHECK(input.keyDown("UP", shift));
    CHECK(edit.edit.cursor == 1);
    CHECK(edit.edit.selStart == 1);
    CHECK(edit.edit.selEnd == 7);
    const ui::Region* first = edit.part("EditHighlight");
    const ui::Region* third = edit.part("EditHighlight3");
    REQUIRE(first != nullptr);
    REQUIRE(third != nullptr);
    CHECK(first->shown());
    CHECK(third->shown());
    CHECK(edit.part("EditHighlight2")->shown()); // the whole middle line

    // Without multiLine the same key walks the history instead.
    REQUIRE(ui.vm.run("E:SetMultiLine(false) E:SetText('')", "t"));
    CHECK(input.keyDown("UP"));
    CHECK(edit.text() == "old");
    CHECK(errors(ui).empty());
}

// T-0504: a laid-out box's selection reaches the end of each line's text, not the next line's left edge. A
// regression for the live three-line capture, where the first two highlight textures had zero width.
TEST_CASE("ui input: a laid-out multi-line selection fills its first and middle lines") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <EditBox name="E" multiLine="true"><Size x="100" y="60"/>)" +
                    box(0, 0) + R"(
    <FontString inherits="GameFontNormal"/>
  </EditBox>
</Ui>)");
    ui.script->textLayout = [](const ui::FontSpec&, std::string_view, float, float, ui::TextLayout& out) {
        out.glyphs.clear();
        out.lines.clear();
        std::size_t byte = 0;
        for (int line = 0; line < 3; ++line) {
            ui::TextLayout::Line laid;
            laid.width = 60;
            laid.first = out.glyphs.size();
            laid.firstByte = byte;
            for (int column = 0; column < 6; ++column) {
                ui::TextLayout::Glyph glyph;
                glyph.codepoint = U'a';
                glyph.x = column * 10;
                glyph.byte = byte++;
                out.glyphs.push_back(glyph);
            }
            laid.count = out.glyphs.size() - laid.first;
            laid.endByte = byte++; // the newline after this line (the last line's byte is text.size())
            out.lines.push_back(laid);
        }
        return true;
    };
    REQUIRE(ui.vm.run("E:SetText('abcdef\\nghijkl\\nmnopqr') E:HighlightText(2, 16)", "t"));
    const ui::Frame& edit = frame(ui, "E");
    const std::array highlights{edit.part("EditHighlight"), edit.part("EditHighlight2"), edit.part("EditHighlight3")};
    REQUIRE(highlights[0] != nullptr);
    REQUIRE(highlights[1] != nullptr);
    REQUIRE(highlights[2] != nullptr);
    CHECK(highlights[0]->layout.width == doctest::Approx(40.0f));
    CHECK(highlights[1]->layout.width == doctest::Approx(60.0f));
    CHECK(highlights[2]->layout.width == doctest::Approx(20.0f));
    CHECK(errors(ui).empty());
}

// T-0504: 0x0048FC30 arms a drag on a press whose button is in RegisterForDrag's mask (+0x118), 0x0048F950
// starts it after a squared movement of 0x00AC1264, and 0x0048FCE0 ends it with OnDragStop. Only the
// OnDragStart handler's StartMoving (0x004A0A40) captures the frame for FUN_00493CE0/0x0048ABD0 to move it.
TEST_CASE("ui input: a registered drag starts on motion, moves its frame and stops on release") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <Frame name="F" enableMouse="true" movable="true"><Size x="100" y="50"/>)" +
                    box(10, 10) + R"(
    <Scripts>
      <OnDragStart>LOG = (LOG or "") .. "start " .. button .. " " .. tostring(self:IsDragging()) .. ","
                   self:StartMoving()</OnDragStart>
      <OnDragStop>LOG = (LOG or "") .. "stop " .. tostring(self:IsDragging()) .. ","
                  self:StopMovingOrSizing()</OnDragStop>
    </Scripts>
  </Frame>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& f = frame(ui, "F");
    REQUIRE(ui.vm.run("F:RegisterForDrag('LeftButton')", "t"));
    CHECK_FALSE(f.dragArmed);
    CHECK_FALSE(f.dragging);

    input.mouseMove(20.0f, 20.0f);
    CHECK(input.mouseDown(ui::MouseButton::Left));
    CHECK(f.dragArmed);
    CHECK_FALSE(f.dragging);
    input.mouseMove(20.005f, 20.0f); // below the client's squared 0.0001 threshold
    CHECK_FALSE(f.dragging);
    CHECK(ui.script->moving() == nullptr);
    input.mouseMove(20.2f, 20.2f);
    CHECK(f.dragging);
    CHECK(ui.global("LOG") == "start LeftButton 1,");
    CHECK(ui.script->moving() == &f);

    input.mouseMove(50.2f, 60.2f);
    const auto rect = ui::layoutRect(f, kScreen);
    REQUIRE(rect.has_value());
    // StartMoving captures at the threshold position (0x004883C0): the 0.2 offset from the press
    // is part of the anchor, not moved twice.
    CHECK(rect->left == doctest::Approx(40.0f));
    CHECK(rect->bottom == doctest::Approx(50.0f));
    CHECK(rect->right == doctest::Approx(140.0f));
    CHECK(rect->top == doctest::Approx(100.0f));

    CHECK(input.mouseUp(ui::MouseButton::Left));
    CHECK_FALSE(f.dragging);
    CHECK_FALSE(f.dragArmed);
    CHECK(ui.script->moving() == nullptr);
    CHECK(ui.global("LOG") == "start LeftButton 1,stop nil,");
    CHECK(errors(ui).empty());
}

// 0x0048ABD0's case 3 clamps the moved left/bottom edges against the top's clamp rect; the frame's
// SetClampRectInsets (0x004A0310) widen that rect by how far the frame may hang past each screen edge.
TEST_CASE("ui input: a clamped frame stops at the screen with its clamp rect insets") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <Frame name="G" enableMouse="true" movable="true" clampedToScreen="true"><Size x="100" y="50"/>)" +
                    box(900, 700) + R"(
    <Scripts><OnDragStart>self:StartMoving()</OnDragStart><OnDragStop>self:StopMovingOrSizing()</OnDragStop></Scripts>
  </Frame>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    const ui::Frame& g = frame(ui, "G");
    REQUIRE(ui.vm.run("G:RegisterForDrag('RightButton')", "t"));
    input.mouseMove(910.0f, 710.0f);
    CHECK(input.mouseDown(ui::MouseButton::Right));
    input.mouseMove(911.0f, 711.0f);
    CHECK(g.dragging); // right-button drags are independent of the left button's masks
    input.mouseMove(1300.0f, 1300.0f);
    const auto rect = ui::layoutRect(g, kScreen);
    REQUIRE(rect.has_value());
    CHECK(rect->left == doctest::Approx(924.0f));
    CHECK(rect->bottom == doctest::Approx(718.0f));
    CHECK(rect->right == doctest::Approx(1024.0f));
    CHECK(rect->top == doctest::Approx(768.0f));

    CHECK(input.mouseUp(ui::MouseButton::Right));
    CHECK(errors(ui).empty());
}

// 0x00495470 only hands the press to the mouse frame or the frame holding the mouse: it never clears
// CSimpleTop's keyboard focus (+0x78). Clicking a frame without an edit box leaves the box with the focus.
TEST_CASE("ui input: clicking another frame does not clear an edit box's focus") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <EditBox name="E"><Size x="100" y="20"/>)" +
                    box(0, 0) + R"(</EditBox>
  <Frame name="Other" enableMouse="true"><Size x="100" y="20"/>)" +
                    box(200, 0) + R"(</Frame>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    clickAt(input, 10.0f, 10.0f);
    CHECK(ui.script->focus() == &frame(ui, "E"));
    clickAt(input, 210.0f, 10.0f);
    CHECK(ui.script->focus() == &frame(ui, "E"));
    CHECK(errors(ui).empty());
}

TEST_CASE("ui input: without an edit box's focus, keys go to the top keyboard frame") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Back" enableKeyboard="true">
    <Scripts><OnKeyDown>LOG = (LOG or "") .. "back " .. key .. ","</OnKeyDown></Scripts>
  </Frame>
  <Frame name="Front" enableKeyboard="true" frameStrata="DIALOG">
    <Scripts>
      <OnKeyDown>LOG = (LOG or "") .. "front " .. key .. ","</OnKeyDown>
      <OnKeyUp>LOG = (LOG or "") .. "up " .. key .. ","</OnKeyUp>
    </Scripts>
  </Frame>
  <EditBox name="E"/>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    CHECK(input.keyDown("ESCAPE"));
    CHECK(input.keyUp("ESCAPE"));
    ui.vm.run("Front:Hide()", "t");
    input.keyDown("ENTER");
    ui.vm.run("Back:EnableKeyboard(false)", "t");
    CHECK_FALSE(input.keyDown("ENTER"));
    CHECK(ui.global("LOG") == "front ESCAPE,up ESCAPE,back ENTER,");
    // An edit box with the focus keeps every key.
    ui.vm.run("Back:EnableKeyboard(true) E:SetFocus()", "t");
    CHECK(input.keyDown("A"));
    CHECK(ui.global("LOG") == "front ESCAPE,up ESCAPE,back ENTER,");
    CHECK(errors(ui).empty());
}

TEST_CASE("ui input: DefaultServerLogin hands the account and password to the host") {
    UiFixture ui;
    ui.script->registerGlueApi();
    std::vector<std::pair<std::string, std::string>> logins;
    ui.script->serverLogin = [&](std::string account, std::string password) {
        logins.emplace_back(std::move(account), std::move(password));
    };
    ui.vm.run("DefaultServerLogin('owtest', 'secret')", "t");
    REQUIRE(logins.size() == 1);
    CHECK(logins[0] == std::pair<std::string, std::string>{"owtest", "secret"});
    ui.vm.run("DefaultServerLogin('owtest')", "t");
    REQUIRE(ui.vm.errors().size() == 1);
    CHECK(ui.vm.errors()[0].find("Usage: DefaultServerLogin(\"accountName\", \"password\")") != std::string::npos);
    CHECK(logins.size() == 1);
}

// The shipped login screen: the account box has the focus when the screen shows, Tab goes to the password,
// and both Enter and the Login button log in with what was typed.
TEST_CASE("ui input: typing into the GlueXML login screen logs in" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    auto created = ui::Interface::create(fs, {.screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200.0f});
    REQUIRE(created.has_value());
    ui::Interface& glue = **created;
    ui::LoadLog log;
    REQUIRE(glue.load("Interface\\GlueXML\\GlueXML.toc", log));
    std::vector<std::pair<std::string, std::string>> logins;
    glue.script().serverLogin = [&](std::string account, std::string password) {
        logins.emplace_back(std::move(account), std::move(password));
    };
    glue.startGlue("login");
    const ui::Screen screen = glue.screen();
    ui::InputRouter input(glue.script(), screen);

    const ui::Frame* account = glue.registry().findFrame("AccountLoginAccountEdit");
    REQUIRE(account != nullptr);
    CHECK(glue.script().focus() == account);
    input.text("owtest");
    input.keyDown("TAB");
    input.text("secret");
    input.keyDown("ENTER");
    REQUIRE(logins.size() == 1);
    CHECK(logins[0] == std::pair<std::string, std::string>{"owtest", "secret"});
    // AccountLogin_Login empties the password box; type it again and press the Login button.
    CHECK(glue.registry().findFrame("AccountLoginPasswordEdit")->text().empty());
    input.text("again");
    const ui::Frame* login = glue.registry().findFrame("AccountLoginLoginButton");
    REQUIRE(login != nullptr);
    const auto rect = ui::layoutRect(*login, screen);
    REQUIRE(rect.has_value());
    const ui::UiRect button = rect.value_or(ui::UiRect{});
    const float x = (button.left + button.right) / 2;
    const float y = (button.bottom + button.top) / 2;
    CHECK(input.frameAt(x, y) == login);
    clickAt(input, x, y);
    REQUIRE(logins.size() == 2);
    CHECK(logins[1] == std::pair<std::string, std::string>{"owtest", "again"});
    for (const auto& error : glue.vm().errors()) {
        MESSAGE(error);
    }
    CHECK(glue.vm().errors().empty());
}

TEST_CASE("ui: OnUpdate runs once a frame on the visible frames") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Shown"><Scripts><OnUpdate>SHOWN = (SHOWN or 0) + elapsed</OnUpdate></Scripts></Frame>
  <Frame name="Parent" hidden="true">
    <Frames><Frame name="Child"><Scripts><OnUpdate>CHILD = 1</OnUpdate></Scripts></Frame></Frames>
  </Frame>
</Ui>)");
    ui.script->update(0.25f);
    ui.script->update(0.5f);
    CHECK(ui.global("SHOWN") == "0.75");
    CHECK(ui.global("CHILD") == "<nil>"); // shown, but its parent is not
    CHECK(errors(ui).empty());
}

// T-0399: only the frames with a handler are visited, and a handler that sets, clears or creates handlers
// mid-update sees a stable list. Here every frame joined its level in creation order (T-0401), so that is
// also the walk order.
TEST_CASE("ui: OnUpdate order is the order frames were made, whoever sets a handler when") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="A"/>
  <Frame name="B"><Scripts><OnUpdate>
    ORDER = ORDER .. "B"
    if not DONE then
      DONE = true
      A:SetScript("OnUpdate", function() ORDER = ORDER .. "A" end) -- made before B: from the next frame on
      D:SetScript("OnUpdate", function() ORDER = ORDER .. "D" end) -- made after B: this frame already
      C:SetScript("OnUpdate", nil)                                    -- cleared before its turn: skipped
      local e = CreateFrame("Frame", "E")                             -- made now: from the next frame on
      e:SetScript("OnUpdate", function() ORDER = ORDER .. "E" end)
    end
  </OnUpdate></Scripts></Frame>
  <Frame name="C"><Scripts><OnUpdate>ORDER = ORDER .. "C"</OnUpdate></Scripts></Frame>
  <Frame name="D"/>
</Ui>)");
    REQUIRE(ui.vm.run("ORDER = ''", "test"));
    ui.script->update(0.1f);
    CHECK(ui.global("ORDER") == "BD");
    REQUIRE(ui.vm.run("ORDER = ''", "test"));
    ui.script->update(0.1f);
    CHECK(ui.global("ORDER") == "ABDE");
    REQUIRE(ui.vm.run("B:SetScript('OnUpdate', nil) ORDER = ''", "test"));
    ui.script->update(0.1f);
    CHECK(ui.global("ORDER") == "ADE");
    CHECK(ui.script->registry().updating().size() == 3);
    CHECK(errors(ui).empty());
}

// T-0401: the client's CSimpleTop_OnLayerUpdate (0x00495320) visits the 9 strata bottom up, each level from
// 0 up, and each level's frames in the order they joined it (0x00494A10). A frame shown while a level's walk
// runs is appended to a side list and spliced on afterwards (0x00495DE0, list at level+0xC): a join to this
// level waits for the next update, while a join to a level not reached yet is visited this update.
TEST_CASE("ui: OnUpdate walks strata, levels and join order, including mid-walk joins") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="A" frameStrata="MEDIUM" frameLevel="0"><Scripts><OnUpdate>
    ORDER = ORDER .. "A"
    if not ONCE then
      ONCE = true
      Same:Show()
      NextLevel:Show()
      NextStrata:Show()
    end
  </OnUpdate></Scripts></Frame>
  <Frame name="Mid" frameStrata="MEDIUM" frameLevel="1"><Scripts><OnUpdate>ORDER = ORDER .. "M"</OnUpdate></Scripts></Frame>
  <Frame name="Same" hidden="true"><Scripts><OnUpdate>ORDER = ORDER .. "S"</OnUpdate></Scripts></Frame>
  <Frame name="NextLevel" hidden="true" frameLevel="1"><Scripts><OnUpdate>ORDER = ORDER .. "L"</OnUpdate></Scripts></Frame>
  <Frame name="NextStrata" hidden="true" frameStrata="HIGH"><Scripts><OnUpdate>ORDER = ORDER .. "H"</OnUpdate></Scripts></Frame>
</Ui>)");
    REQUIRE(ui.vm.run("ORDER = ''", "test"));
    ui.script->update(0.1f);
    CHECK(ui.global("ORDER") == "AMLH"); // Same joined the walked level's side list: next frame
    REQUIRE(ui.vm.run("ORDER = ''", "test"));
    ui.script->update(0.1f);
    CHECK(ui.global("ORDER") == "ASMLH"); // Same now at the tail of Medium/0
    CHECK(errors(ui).empty());
}

// T-0401: hide unlinks from the level's list and Show re-adds at its tail (orig: 0x00491830 -> 0x00493F30,
// 0x004918F0 -> 0x004960D0 -> 0x00495DE0). The frame still in the current walk is called from the saved
// next link (level+0x18), but the re-linked one is not visited twice until the next update.
TEST_CASE("ui: OnUpdate re-links a hidden frame at the level's tail") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="A"><Scripts><OnUpdate>
    ORDER = ORDER .. "A"
    if not ONCE then ONCE = true; B:Hide(); B:Show() end
  </OnUpdate></Scripts></Frame>
  <Frame name="B"><Scripts><OnUpdate>ORDER = ORDER .. "B"</OnUpdate></Scripts></Frame>
  <Frame name="C"><Scripts><OnUpdate>ORDER = ORDER .. "C"</OnUpdate></Scripts></Frame>
</Ui>)");
    REQUIRE(ui.vm.run("ORDER = ''", "test"));
    ui.script->update(0.1f);
    CHECK(ui.global("ORDER") == "AC"); // B's old node was unlinked: the saved next skips it this walk
    REQUIRE(ui.vm.run("ORDER = ''", "test"));
    ui.script->update(0.1f);
    CHECK(ui.global("ORDER") == "ACB");
    CHECK(errors(ui).empty());
}

// T-0401: a frame that joined its level earlier but had no handler gains one mid-walk. Its serial sorts
// before frames not yet visited, so the snapshot and its parallel serial array must both insert there.
TEST_CASE("ui: OnUpdate handler added mid-walk keeps the later frames in the walk") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="A"><Scripts><OnUpdate>
    ORDER = ORDER .. "A"
    if not ONCE then
      ONCE = true
      D:SetScript("OnUpdate", function() ORDER = ORDER .. "D" end)
    end
  </OnUpdate></Scripts></Frame>
  <Frame name="D"/>
  <Frame name="B"><Scripts><OnUpdate>ORDER = ORDER .. "B"</OnUpdate></Scripts></Frame>
  <Frame name="C"><Scripts><OnUpdate>ORDER = ORDER .. "C"</OnUpdate></Scripts></Frame>
</Ui>)");
    REQUIRE(ui.vm.run("ORDER = ''", "test"));
    ui.script->update(0.1f);
    CHECK(ui.global("ORDER") == "ADBC");
    CHECK(errors(ui).empty());
}

// orig: 0x00815400: the first letter decides, then "on"/"enabled".
TEST_CASE("ui: XML booleans read as the client reads them") {
    const auto read = [](const char* text) {
        const std::string value = text;
        return ui::xmlTrue(&value);
    };
    for (const char* yes : {"true", "TRUE", "1", "9", "yes", "Y", "t", "on", "Enabled"}) {
        CHECK_MESSAGE(read(yes), yes);
    }
    for (const char* no : {"false", "0", "no", "N", "f", "off", "disabled", "", "maybe"}) {
        CHECK_MESSAGE(!read(no), no);
    }
    CHECK_FALSE(ui::xmlTrue(nullptr));
}

// ChatFrameEditBoxTemplate's box: historyLines="32" ignoreArrows="true" (orig: CSimpleEditBox_LoadXML 0x00967290;
// the key handler 0x00967760 hands a plain arrow on, Alt-Up/Down recall lines, 0x00966670/0x00966600).
TEST_CASE("ui input: a chat edit box's history comes back with Alt-Up and Alt-Down") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <EditBox name="Chat" historyLines="32" ignoreArrows="true"><Size x="100" y="20"/>)" +
                    box(0, 0) + R"(
    <Scripts><OnTextChanged>CHANGED = self:GetText() .. ":" .. tostring(userInput)</OnTextChanged></Scripts>
    <FontString/>
  </EditBox>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& chat = frame(ui, "Chat");
    REQUIRE(ui.vm.run("N = Chat:GetHistoryLines() A = Chat:GetAltArrowKeyMode() M = tostring(Chat:IsMultiLine())"
                      " Chat:AddHistoryLine('one') Chat:AddHistoryLine('two')",
                      "t"));
    CHECK(ui.global("N") == "32");
    CHECK(ui.global("A") == "1");
    CHECK(ui.global("M") == "nil");
    clickAt(input, 50, 10);
    REQUIRE(ui.script->focus() == &chat);
    input.text("draft");

    // Without Alt the arrows are the bindings' (the character turns); the text stays.
    CHECK_FALSE(input.keyDown("UP"));
    CHECK_FALSE(input.keyDown("LEFT"));
    CHECK(chat.text() == "draft");

    const ui::KeyModifiers alt{.alt = true};
    CHECK(input.keyDown("UP", alt));
    CHECK(chat.text() == "two");
    CHECK(chat.edit.cursor == 3);
    CHECK(ui.global("CHANGED") == "two:true");
    CHECK(input.keyDown("UP", alt));
    CHECK(chat.text() == "one");
    CHECK(input.keyDown("UP", alt)); // round to the last again
    CHECK(chat.text() == "two");
    CHECK(input.keyDown("DOWN", alt));
    CHECK(chat.text() == "one");
    CHECK(input.keyDown("LEFT", alt)); // Alt-Left moves the cursor
    CHECK(chat.edit.cursor == 2);

    // Without ignoreArrows the plain arrows are the box's.
    REQUIRE(ui.vm.run("Chat:SetAltArrowKeyMode(false) A = tostring(Chat:GetAltArrowKeyMode())", "t"));
    CHECK(ui.global("A") == "nil");
    CHECK(input.keyDown("DOWN"));
    CHECK(chat.text() == "two");
    // A multi-line box's Up and Down are its lines', not the history's.
    REQUIRE(ui.vm.run("Chat:SetMultiLine(true) Chat:ClearHistory()", "t"));
    CHECK(input.keyDown("UP"));
    CHECK(chat.text() == "two");
    CHECK_FALSE(ui.vm.run("Chat:SetHistoryLines(0)", "t")); // a usage error, as in the client
    CHECK_FALSE(ui.vm.run("Chat:AddHistoryLine()", "t"));
}

TEST_CASE("ui input: edit cursor stays on UTF-8 codepoint boundaries") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <EditBox name="E"><Size x="100" y="20"/>)" +
                    box(0, 0) + R"(<FontString/></EditBox>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& e = frame(ui, "E");
    clickAt(input, 50, 10);
    REQUIRE(ui.script->focus() == &e);

    // SetCursorPosition inside a 2-byte codepoint ("é" = C3 A9) moves to its start; Backspace/Delete
    // remove whole codepoints and leave valid UTF-8. Cursor unit not checked against the client (T-0294).
    REQUIRE(ui.vm.run("E:SetText('aéz')", "t")); // bytes: a, C3,A9, z
    CHECK(e.text() == "a\xC3\xA9z");
    REQUIRE(ui.vm.run("E:SetCursorPosition(2)", "t")); // inside 'é'
    CHECK(e.edit.cursor == 1);
    input.keyDown("DELETE");
    CHECK(e.text() == "az");
    REQUIRE(ui.vm.run("E:SetText('aéz') E:SetCursorPosition(2)", "t"));
    CHECK(e.edit.cursor == 1);
    input.keyDown("BACKSPACE");
    CHECK(e.text() == "\xC3\xA9z");

    // 3-byte codepoint ("€" = E2 82 AC).
    REQUIRE(ui.vm.run("E:SetText('a€z')", "t"));
    CHECK(e.text() == "a\xE2\x82\xACz");
    REQUIRE(ui.vm.run("E:SetCursorPosition(2)", "t"));
    CHECK(e.edit.cursor == 1);
    REQUIRE(ui.vm.run("E:SetCursorPosition(3)", "t"));
    CHECK(e.edit.cursor == 1);
    input.keyDown("DELETE");
    CHECK(e.text() == "az");
    REQUIRE(ui.vm.run("E:SetText('a€z') E:SetCursorPosition(3)", "t"));
    CHECK(e.edit.cursor == 1);
    input.keyDown("BACKSPACE");
    CHECK(e.text() == "\xE2\x82\xACz");

    // 4-byte codepoint ("😀" = F0 9F 98 80).
    REQUIRE(ui.vm.run("E:SetText('a😀z')", "t"));
    CHECK(e.text() == "a\xF0\x9F\x98\x80z");
    for (const int inside : {2, 3, 4}) {
        const std::string set = "E:SetCursorPosition(" + std::to_string(inside) + ")";
        REQUIRE(ui.vm.run(set, "t"));
        CHECK(e.edit.cursor == 1);
    }
    input.keyDown("DELETE");
    CHECK(e.text() == "az");
    REQUIRE(ui.vm.run("E:SetText('a😀z') E:SetCursorPosition(4)", "t"));
    CHECK(e.edit.cursor == 1);
    input.keyDown("BACKSPACE");
    CHECK(e.text() == "\xF0\x9F\x98\x80z");
    CHECK(errors(ui).empty());
}

// T-0395: the selection, the Ctrl keys and the clipboard of CSimpleEditBox::OnKeyDown (0x00967760) and HighlightText
// (0x00963140). Positions are bytes.
TEST_CASE("ui input: an edit box selects with Shift, Ctrl-A and HighlightText; copies, cuts and pastes") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <EditBox name="E" historyLines="4"><Size x="200" y="20"/>)" +
                    box(0, 0) + R"(<FontString/></EditBox>
</Ui>)");
    std::string clipboard;
    ui.script->environment().clipboardText = [&] { return clipboard; };
    ui.script->environment().setClipboardText = [&](std::string_view text) { clipboard = text; };
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& e = frame(ui, "E");
    clickAt(input, 50, 10);
    REQUIRE(ui.script->focus() == &e);
    const ui::KeyModifiers shift{.shift = true};
    const ui::KeyModifiers ctrl{.ctrl = true};
    const ui::KeyModifiers ctrlShift{.shift = true, .ctrl = true};
    const auto selection = [&] { return std::pair{e.edit.selStart, e.edit.selEnd}; };

    input.text("hello world");
    CHECK(e.edit.cursor == 11);
    // Shift-Left twice selects the last two letters; Shift-Right gives one back (0x009631A0 moves the end the
    // cursor is at); a plain move clears the selection and moves from where the cursor is.
    input.keyDown("LEFT", shift);
    input.keyDown("LEFT", shift);
    CHECK(selection() == std::pair<std::size_t, std::size_t>{9, 11});
    input.keyDown("RIGHT", shift);
    CHECK(selection() == std::pair<std::size_t, std::size_t>{10, 11});
    input.keyDown("LEFT");
    CHECK(selection() == std::pair<std::size_t, std::size_t>{0, 0});
    CHECK(e.edit.cursor == 9);
    // Ctrl-Shift-Left selects back to the word's start; crossing the anchor flips which end moves.
    input.keyDown("END");
    input.keyDown("LEFT", ctrlShift);
    CHECK(selection() == std::pair<std::size_t, std::size_t>{6, 11});
    CHECK(e.edit.cursor == 6);
    // Ctrl-C copies, typing replaces the selection.
    input.keyDown("C", ctrl);
    CHECK(clipboard == "world");
    input.text("there");
    CHECK(e.text() == "hello there");
    CHECK(selection() == std::pair<std::size_t, std::size_t>{0, 0});
    // Ctrl-A, Ctrl-X: all of it to the clipboard and gone.
    input.keyDown("A", ctrl);
    CHECK(selection() == std::pair<std::size_t, std::size_t>{0, 11});
    input.keyDown("X", ctrl);
    CHECK(clipboard == "hello there");
    CHECK(e.text().empty());
    // Ctrl-V pastes: a tab is four spaces, '|' doubles, a line break is dropped from a single-line box.
    clipboard = "a\tb|c\nd";
    input.keyDown("V", ctrl);
    CHECK(e.text() == "a    b||cd");
    // Shift-Insert pastes, Shift-Delete cuts, Ctrl-Insert copies.
    REQUIRE(ui.vm.run("E:SetText('one two three') E:HighlightText(4, 7)", "t"));
    CHECK(selection() == std::pair<std::size_t, std::size_t>{4, 7});
    input.keyDown("INSERT", ctrl);
    CHECK(clipboard == "two");
    input.keyDown("DELETE", shift);
    CHECK(e.text() == "one  three");
    CHECK(e.edit.cursor == 4);
    input.keyDown("INSERT", shift);
    CHECK(e.text() == "one two three");
}

// 0x00962CC0 builds the per-byte unit table with Text_Utf8EscapeScanner and 0x00962D50 groups it: the key
// handlers (param_4 = 1) step a colour code with its first glyph, a closer with the glyph before it and a whole
// link as one unit. Backspace/Delete use the same unit, so they cannot leave half an escape behind (T-0504).
TEST_CASE("ui input: edit moves and deletes step over whole escape codes") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <EditBox name="E"><Size x="200" y="20"/>)" +
                    box(0, 0) + R"(<FontString/></EditBox>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& e = frame(ui, "E");
    clickAt(input, 50, 10);
    REQUIRE(ui.script->focus() == &e);
    const auto cursor = [&] { return e.edit.cursor; };

    REQUIRE(ui.vm.run("E:SetText('|cFFFF0000AB|rC') E:SetCursorPosition(0)", "t"));
    input.keyDown("RIGHT");
    CHECK(cursor() == 11); // |cFFFF0000 and 'A' are one unit
    input.keyDown("RIGHT");
    CHECK(cursor() == 14); // 'B' and the |r after it are one forward unit
    input.keyDown("LEFT");
    CHECK(cursor() == 11); // going back, |r joins the 'B' before it
    const ui::KeyModifiers shift{.shift = true};
    input.keyDown("LEFT", shift);
    CHECK(cursor() == 0);
    CHECK(e.edit.selStart == 0);
    CHECK(e.edit.selEnd == 11);
    input.keyDown("DELETE");
    CHECK(e.text() == "B|rC");
    REQUIRE(ui.vm.run("E:SetCursorPosition(3)", "t")); // before 'C'
    input.keyDown("BACKSPACE");
    CHECK(e.text() == "C");

    REQUIRE(ui.vm.run("E:SetText('a|Hurl|hLINK|hz') E:SetCursorPosition(1)", "t"));
    input.keyDown("RIGHT");
    CHECK(cursor() == 14); // the whole |H...|hLINK|h is one unit
    input.keyDown("LEFT");
    CHECK(cursor() == 1);
    input.keyDown("DELETE");
    CHECK(e.text() == "az");

    REQUIRE(ui.vm.run("E:SetText('a|Ttex|tB') E:SetCursorPosition(1)", "t"));
    input.keyDown("RIGHT");
    CHECK(cursor() == 9); // a texture steps with the glyph after its |t, as a link opener does
    input.keyDown("BACKSPACE");
    CHECK(e.text() == "a");
    CHECK(errors(ui).empty());
}

// CSimpleEditBox_CopySelection (0x009632D0) calls 0x006BDC50 with flags 0x1500: the flag table at 0x00AD99C8
// drops colour, link and texture codes, keeps a literal || as '|', and folds |n/CR/LF/CRLF into one LF (T-0504).
TEST_CASE("ui input: copying from an edit box strips only the client's 0x1500 escape codes") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <EditBox name="E"><Size x="300" y="20"/>)" +
                    box(0, 0) + R"(<FontString/></EditBox>
</Ui>)");
    std::string clipboard;
    ui.script->environment().clipboardText = [&] { return clipboard; };
    ui.script->environment().setClipboardText = [&](std::string_view text) { clipboard = text; };
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& e = frame(ui, "E");
    clickAt(input, 50, 10);
    REQUIRE(ui.script->focus() == &e);
    const ui::KeyModifiers ctrl{.ctrl = true};

    REQUIRE(ui.vm.run("E:SetText('|cFFFF0000red|r |Hurl|hlink|h |Ttex|t || |n next')", "t"));
    input.keyDown("A", ctrl);
    input.keyDown("C", ctrl);
    CHECK(clipboard == "red link  | \n next");
    CHECK(e.text() == "|cFFFF0000red|r |Hurl|hlink|h |Ttex|t || |n next");

    REQUIRE(ui.vm.run("E:SetText('a' .. string.char(13, 10) .. 'b' .. string.char(10) .. 'c')", "t"));
    input.keyDown("A", ctrl);
    input.keyDown("C", ctrl);
    CHECK(clipboard == "a\nb\nc");
    CHECK(errors(ui).empty());
}

TEST_CASE("ui input: an edit box's word deletes, kills and emacs keys; HighlightText's clamps") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="UIParent" setAllPoints="true"/>
  <EditBox name="E" historyLines="4"><Size x="200" y="20"/>)" +
                    box(0, 0) + R"(<FontString/></EditBox>
</Ui>)");
    ui::InputRouter input(*ui.script, kScreen);
    ui::Frame& e = frame(ui, "E");
    clickAt(input, 50, 10);
    const ui::KeyModifiers ctrl{.ctrl = true};
    input.text("say  hello there");
    // Ctrl-Backspace and Ctrl-W: the word before the cursor (no trailing space here); then spaces and a word.
    input.keyDown("BACKSPACE", ctrl);
    CHECK(e.text() == "say  hello ");
    input.keyDown("W", ctrl);
    CHECK(e.text() == "say  ");
    input.keyDown("W", ctrl);
    CHECK(e.text().empty());
    // Ctrl-B/F move, Ctrl-D deletes forward, Ctrl-K kills to the end, Ctrl-U to the start.
    input.text("abcdef");
    input.keyDown("B", ctrl);
    input.keyDown("B", ctrl);
    CHECK(e.edit.cursor == 4);
    input.keyDown("D", ctrl);
    CHECK(e.text() == "abcdf");
    input.keyDown("F", ctrl);
    CHECK(e.edit.cursor == 5);
    input.keyDown("HOME");
    input.keyDown("RIGHT");
    input.keyDown("K", ctrl);
    CHECK(e.text() == "a");
    input.text("xyz");
    input.keyDown("LEFT");
    input.keyDown("U", ctrl);
    CHECK(e.text() == "z");
    CHECK(e.edit.cursor == 0);
    // Ctrl-Delete: spaces after the cursor, then the word.
    REQUIRE(ui.vm.run("E:SetText('ab  cd ef') E:SetCursorPosition(2)", "t"));
    input.keyDown("DELETE", ctrl);
    CHECK(e.text() == "ab ef");
    // Ctrl-P and Ctrl-N recall the history.
    REQUIRE(ui.vm.run("E:AddHistoryLine('first') E:AddHistoryLine('second')", "t"));
    input.keyDown("P", ctrl);
    CHECK(e.text() == "second");
    input.keyDown("P", ctrl);
    CHECK(e.text() == "first");
    input.keyDown("N", ctrl);
    CHECK(e.text() == "second");
    // HighlightText: none is all; an end past the text or before the start is the end; the start is clamped.
    REQUIRE(ui.vm.run("E:SetText('abcdef') E:HighlightText()", "t"));
    CHECK(std::pair{e.edit.selStart, e.edit.selEnd} == std::pair<std::size_t, std::size_t>{0, 6});
    REQUIRE(ui.vm.run("E:HighlightText(2, 99)", "t"));
    CHECK(std::pair{e.edit.selStart, e.edit.selEnd} == std::pair<std::size_t, std::size_t>{2, 6});
    REQUIRE(ui.vm.run("E:HighlightText(4, 1)", "t"));
    CHECK(std::pair{e.edit.selStart, e.edit.selEnd} == std::pair<std::size_t, std::size_t>{4, 6});
    REQUIRE(ui.vm.run("E:HighlightText(-3, 2.9)", "t"));
    CHECK(std::pair{e.edit.selStart, e.edit.selEnd} == std::pair<std::size_t, std::size_t>{0, 2});
    // The first highlight texture shows the selection, coloured 0xFF606060 (the constructor 0x00966B70).
    const ui::Region* highlight = e.part("EditHighlight");
    REQUIRE(highlight != nullptr);
    CHECK(highlight->shown());
    REQUIRE(highlight->solidColor.has_value());
    CHECK(highlight->solidColor->r == doctest::Approx(96.0f / 255.0f));
    REQUIRE(ui.vm.run("E:HighlightText(0, 0)", "t"));
    CHECK_FALSE(highlight->shown());
}
