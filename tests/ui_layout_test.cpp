// The UI layout engine (T-0114): anchors, size and scale into rectangles, as the client resolves them
// (docs/re/ui.md "Layout"), from XML and from Lua.

#include "ui_fixture.hpp"

#include "ow/ui/frame_draw.hpp"
#include "ow/ui/layout.hpp"
#include "ow/ui/widget.hpp"

#include <doctest/doctest.h>

#include <string>

namespace {

using ow::test::UiFixture;
using ow::ui::Anchor;
using ow::ui::FramePoint;
using ow::ui::layoutRect;
using ow::ui::Screen;

constexpr Screen kScreen{.width = 1000.0f, .height = 800.0f};

// The object's rectangle, which the test requires to exist.
ow::ui::UiRect placed(const ow::ui::ScriptObject& object) {
    const auto rect = layoutRect(object, kScreen);
    REQUIRE(rect.has_value());
    return rect.value_or(ow::ui::UiRect{});
}

// Runs Lua in the fixture's VM and returns what it left in the global `result`, as a string.
std::string lua(UiFixture& ui, const std::string& code) {
    ui.vm.run(code, "test");
    return ui.global("result");
}

} // namespace

TEST_CASE("ui layout: a point and a size place a frame, offsets are in its own scale") {
    ow::ui::FrameRegistry registry;
    auto& box = registry.createFrame("Frame", "Box", nullptr);
    box.layout.width = 100.0f;
    box.layout.height = 50.0f;
    box.setPoint(FramePoint::Center, {.relativePoint = FramePoint::Center});
    const auto rect = placed(box);
    CHECK(rect.left == doctest::Approx(450.0));
    CHECK(rect.bottom == doctest::Approx(375.0));
    CHECK(rect.right == doctest::Approx(550.0));
    CHECK(rect.top == doctest::Approx(425.0));

    // A child at twice the scale: its offset is doubled on screen, and its edges are read back in
    // its own units (half the screen's).
    auto& child = registry.createFrame("Frame", "Child", &box);
    child.layout.scale = 2.0f;
    child.layout.width = 10.0f;
    child.layout.height = 10.0f;
    child.setPoint(FramePoint::TopLeft, {.relativePoint = FramePoint::TopLeft, .x = 5.0f, .y = -5.0f});
    CHECK(ow::ui::effectiveScale(child) == doctest::Approx(2.0));
    const auto inner = placed(child);
    CHECK(inner.left * 2.0f == doctest::Approx(450.0 + 10.0));
    CHECK(inner.top * 2.0f == doctest::Approx(425.0 - 10.0));
    CHECK(inner.right - inner.left == doctest::Approx(10.0));
}

TEST_CASE("ui layout: effective alpha multiplies up the parent chain") {
    // orig: Script_GetEffectiveAlpha @ 0x0049F900: own alpha byte times the parent's effective alpha byte,
    // /255 truncated at each level (CSimpleFrame_SetParent 0x004911B0). The expected numbers match the
    // original client (tools/orig-lua.sh): 0.5 is stored as 127/255.
    ow::ui::FrameRegistry registry;
    auto& root = registry.createFrame("Frame", "Root", nullptr);
    root.setAlpha(0.5f);
    auto& child = registry.createFrame("Frame", "Child", &root);
    child.setAlpha(0.25f);
    auto& grand = registry.createFrame("Frame", "Grand", &child);
    grand.setAlpha(0.8f);

    CHECK(ow::ui::effectiveAlpha(root) == doctest::Approx(127.0 / 255.0));
    CHECK(ow::ui::effectiveAlpha(child) == doctest::Approx(31.0 / 255.0)); // (127*63)/255 = 31
    CHECK(ow::ui::effectiveAlpha(grand) == doctest::Approx(24.0 / 255.0)); // (31*204)/255 = 24

    root.setAlpha(1.0f);
    CHECK(ow::ui::effectiveAlpha(grand) == doctest::Approx(50.0 / 255.0)); // (63*204)/255 = 50
}

TEST_CASE("ui layout: each edge falls back as the client's does") {
    ow::ui::FrameRegistry registry;
    auto& f = registry.createFrame("Frame", "F", nullptr);
    // Two corners give the size; the explicit size is not needed.
    f.setPoint(FramePoint::TopLeft, {.relativePoint = FramePoint::TopLeft, .x = 10.0f, .y = -20.0f});
    f.setPoint(FramePoint::BottomRight, {.relativePoint = FramePoint::BottomRight, .x = -30.0f, .y = 40.0f});
    const auto corners = placed(f);
    CHECK(corners.left == doctest::Approx(10.0));
    CHECK(corners.right == doctest::Approx(970.0));
    CHECK(corners.bottom == doctest::Approx(40.0));
    CHECK(corners.top == doctest::Approx(780.0));

    // A left edge and a centre with no width: the right edge mirrors the left about the centre.
    f.clearPoints();
    f.setPoint(FramePoint::Left, {.relativePoint = FramePoint::Left, .x = 100.0f});
    f.setPoint(FramePoint::Center, {.relativePoint = FramePoint::Center});
    f.layout.height = 10.0f;
    CHECK(placed(f).right == doctest::Approx(2.0 * 500.0 - 100.0));

    // One corner and no size: not placed (GetLeft is nil).
    f.clearPoints();
    f.layout.height = 0.0f;
    f.setPoint(FramePoint::TopLeft, {});
    CHECK_FALSE(layoutRect(f, kScreen));
}

TEST_CASE("ui layout: <Size>, <Anchors> and setAllPoints from XML, with the client's quirks") {
    UiFixture ui;
    ui.files["UI\\T.toc"] = "T.xml\n";
    ui.files["UI\\T.xml"] = R"(<Ui>
  <Frame name="Holder">
    <Size><AbsDimension x="200" y="100"/></Size>
    <Anchors><Anchor point="BOTTOMLEFT"><Offset><AbsDimension x="10" y="20"/></Offset></Anchor></Anchors>
    <Layers><Layer>
      <Texture name="$parentFill"/>
      <FontString name="$parentLabel" justifyH="LEFT"/>
    </Layer></Layers>
    <Frames>
      <Frame name="$parentXOnly"><Size x="5"/></Frame>
      <Frame name="$parentNext">
        <Size x="10" y="10"/>
        <Anchors><Anchor point="TOPLEFT" relativeTo="$parentXOnly" relativePoint="BOTTOMRIGHT" x="3"/></Anchors>
      </Frame>
      <Frame name="$parentBoth" setAllPoints="true">
        <Anchors><Anchor point="TOP"/></Anchors>
      </Frame>
      <Frame name="$parentBad"><Anchors><Anchor point="MIDDLE"/><Anchor point="TOP" relativeTo="Nowhere"/></Anchors></Frame>
    </Frames>
  </Frame>
</Ui>)";
    const std::string log = ui.load("UI\\T.toc");
    CHECK(log.find("SETALLPOINTS set to true in frame with anchors (ignored)") != std::string::npos);
    CHECK(log.find("Invalid anchor point in frame: MIDDLE") != std::string::npos);
    CHECK(log.find("Couldn't find relative frame: Nowhere") != std::string::npos);

    auto* holder = ui.registry.findFrame("Holder");
    REQUIRE(holder != nullptr);
    CHECK(holder->layout.width == 200.0f);
    // <Size x="5"/> without a y= is not applied at all (the client's reader reports "not found").
    CHECK(ui.registry.findFrame("HolderXOnly")->layout.width == 0.0f);
    // An anchor's x= alone still counts; relativeTo resolves $parent against the frame's parent.
    const auto& point = ui.registry.findFrame("HolderNext")->points()[0];
    REQUIRE(point.has_value());
    const Anchor next = point.value_or(Anchor{});
    CHECK(next.relativeTo == ui.registry.findFrame("HolderXOnly"));
    CHECK(next.x == 3.0f);
    CHECK(next.y == 0.0f);

    // Regions without points: a texture fills the frame, a font string sits by its justification.
    REQUIRE(holder->regions().size() == 2);
    const auto fill = placed(*holder->regions()[0]);
    CHECK(fill.left == doctest::Approx(10.0));
    CHECK(fill.top == doctest::Approx(120.0));
    CHECK(holder->regions()[1]->point(FramePoint::Left).has_value());
}

TEST_CASE("ui layout: SetPoint, GetPoint, the size getters and their errors from Lua") {
    UiFixture ui;
    ui.files["UI\\T.toc"] = "T.xml\n";
    ui.files["UI\\T.xml"] =
        R"(<Ui><Frame name="P"><Size x="300" y="200"/><Anchors><Anchor point="BOTTOMLEFT"/></Anchors>
      <Frames><Frame name="$parentA"/><Frame name="$parentB"/></Frames></Frame></Ui>)";
    ui.load("UI\\T.toc", 0);
    ui.script->environment().screenWidth = 1000.0f;
    ui.script->environment().screenHeight = 800.0f;

    // SetPoint("point", x, y) leaves the region out; GetPoint reports the parent as the relative.
    CHECK(lua(ui, R"(PA:SetPoint("TOPLEFT", 10, -10) PA:SetPoint("BOTTOMRIGHT", "$parent", "CENTER")
      local p, rel, rp, x, y = PA:GetPoint(1)
      result = p .. " " .. rel:GetName() .. " " .. rp .. " " .. x .. " " .. y .. " " .. PA:GetNumPoints())") ==
          "TOPLEFT P TOPLEFT 10 -10 2");
    // As in the original (tools/orig-lua.sh): n is truncated, n < 1 is the first point, past the last is nothing.
    CHECK(lua(ui, "result = PA:GetPoint(0) .. PA:GetPoint(-1) .. PA:GetPoint(1.7) .. PA:GetPoint(2)") ==
          "TOPLEFTTOPLEFTTOPLEFTBOTTOMRIGHT");
    CHECK(lua(ui, "result = select('#', PA:GetPoint(3)) .. select('#', PA:GetPoint(2^40)) .. select('#', "
                  "PB:GetPoint(1))") == "000");
    // No size: GetWidth is the rectangle's.
    CHECK(lua(ui, "result = PA:GetLeft() .. ' ' .. PA:GetTop() .. ' ' .. PA:GetWidth() .. ' ' .. PA:GetHeight()") ==
          "10 190 140 90");
    // An explicit size wins over the rectangle in GetWidth (orig: Script_GetWidth).
    CHECK(lua(ui, "PA:SetWidth(5) result = PA:GetWidth() .. ' ' .. PA:GetRight() - PA:GetLeft()") == "5 140");
    CHECK(lua(ui, "PB:SetWidth(1) PB:SetHeight(1) result = tostring(PB:GetLeft())") == "nil");

    CHECK(lua(ui, "local ok, e = pcall(PA.SetPoint, PA, 'TOP', PA) result = e")
              .ends_with("PA:SetPoint(): trying to anchor to itself"));
    CHECK(lua(ui, "local ok, e = pcall(PB.SetPoint, PB, 'TOP', PA) result = tostring(ok)") == "true");
    CHECK(lua(ui, "local ok, e = pcall(PA.SetPoint, PA, 'TOP', PB) result = e")
              .ends_with("PA:SetPoint(): PB is dependent on this"));
    CHECK(lua(ui, "local ok, e = pcall(PA.SetPoint, PA, 'TOP', 'Missing') result = e")
              .ends_with("PA:SetPoint(): Couldn't find region named 'Missing'"));
    CHECK(lua(ui, "local ok, e = pcall(PA.SetScale, PA, 0) result = e").ends_with("PA:SetScale(): Scale must be > 0"));
    CHECK(lua(ui, "PA:SetScale(2) result = PA:GetScale() .. ' ' .. PA:GetEffectiveScale()") == "2 2");
}

TEST_CASE("ui layout: a dimension with trailing junk keeps its number and warns") {
    UiFixture ui;
    ui.files["UI\\T.toc"] = "T.xml\n";
    ui.files["UI\\T.xml"] = R"(<Ui><Frame name="J"><Size x="10abc" y="20"/></Frame></Ui>)";
    const std::string log = ui.load("UI\\T.toc");
    CHECK(log.contains(R"(Size element: x="10abc" is not a number)"));
    CHECK(lua(ui, "result = J:GetWidth() .. ' ' .. J:GetHeight()") == "10 20");
}

TEST_CASE("ui layout: a texture takes its image's size until it is given one") {
    UiFixture ui;
    ui.files["UI\\T.toc"] = "T.xml\n";
    ui.files["UI\\T.xml"] = R"(<Ui><Frame name="F"/></Ui>)";
    ui.load("UI\\T.toc", 0);
    ui.script->imageSize = [](std::string_view path) -> std::optional<std::pair<float, float>> {
        if (path == "Small") {
            return std::pair{16.0f, 16.0f};
        }
        if (path == "Wide") {
            return std::pair{256.0f, 64.0f};
        }
        return std::nullopt;
    };
    // Checked in the original (T-0114): the size comes with the file, a second file replaces it, and
    // SetWidth overrides the width only.
    CHECK(lua(ui, R"(local t = F:CreateTexture() local before = t:GetNumPoints() .. " " .. t:GetWidth()
      t:SetTexture("Small") local small = t:GetWidth() .. "x" .. t:GetHeight()
      t:SetTexture("Wide") local wide = t:GetWidth() .. "x" .. t:GetHeight()
      t:SetWidth(5) result = before .. " " .. small .. " " .. wide .. " " .. t:GetWidth() .. "x" .. t:GetHeight())") ==
          "0 0 16x16 256x64 5x64");
}

TEST_CASE("ui layout: a scroll frame pins its child's top left") {
    UiFixture ui;
    ui.files["UI\\T.toc"] = "T.xml\n";
    ui.files["UI\\T.xml"] =
        R"(<Ui><ScrollFrame name="S"><ScrollChild><Frame name="SChild"/></ScrollChild></ScrollFrame></Ui>)";
    ui.load("UI\\T.toc", 0);
    const auto* child = ui.registry.findFrame("SChild");
    REQUIRE(child != nullptr);
    CHECK(child->pointCount() == 1);
    CHECK(child->point(FramePoint::TopLeft).has_value());
}

// 0x0096B4C0: range = max(0, child - frame) / frame scale. 0x0096B1C0: the child's TOPLEFT moves to
// (-horizontal, +vertical), so a positive vertical offset lifts its overhang into view. The C++ setter's
// 2^-20 dead zone (0x009F1224) and its lack of clamping are pinned too. Lua's UpdateScrollChildRect
// (0x009727B0) and the getters (0x009726F0/0x00972750) only write/read the cached values: the range
// changes on the layer update (0x0096B5A0), as the quest log's 0-before-draw/17-after shows (T-0510).
TEST_CASE("ui layout: scroll ranges and offsets from the child rect") {
    UiFixture ui;
    ui.files["UI\\T.toc"] = "T.xml\n";
    ui.files["UI\\T.xml"] = R"(<Ui>
  <ScrollFrame name="S">
    <Size x="100" y="50"/>
    <Anchors><Anchor point="TOPLEFT"/></Anchors>
    <ScrollChild><Frame name="SChild"><Size x="140" y="70"/></Frame></ScrollChild>
    <Scripts><OnScrollRangeChanged>RANGE_EVENT = string.format("%.2f %.2f", xrange, yrange)</OnScrollRangeChanged></Scripts>
  </ScrollFrame>
  <Script>
    local hr, vr = S:GetHorizontalScrollRange(), S:GetVerticalScrollRange()
    S:UpdateScrollChildRect()
    RANGE = string.format("%.2f %.2f", hr, vr) .. " " ..
            string.format("%.2f %.2f", S:GetHorizontalScrollRange(), S:GetVerticalScrollRange())
    S:SetVerticalScroll(5)
    S:SetHorizontalScroll(10)
    SCROLL = string.format("%.2f %.2f", S:GetHorizontalScroll(), S:GetVerticalScroll())
    local p, rel, rp, x, y = SChild:GetPoint(1)
    POINT = p .. " " .. rel:GetName() .. " " .. rp .. " " .. string.format("%.2f %.2f", x, y)
    S:SetVerticalScroll(5.0000001)
    TINY = S:GetVerticalScroll()
    S:SetVerticalScroll(1000)
    FAR = S:GetVerticalScroll()
  </Script>
</Ui>)";
    ui.load("UI\\T.toc", 0);

    CHECK(ui.global("RANGE") == "0.00 0.00 0.00 0.00");
    // The layer update consumes the flag the Lua call set; the answer is in the cached ranges then.
    ow::ui::DrawList list;
    list.collect(ui.registry, kScreen, nullptr, ui.script.get());
    CHECK(lua(ui, "result = string.format('%.2f %.2f', S:GetHorizontalScrollRange(), "
                  "S:GetVerticalScrollRange())") == "40.00 20.00");
    CHECK(ui.global("RANGE_EVENT") == "40.00 20.00");
    CHECK(ui.global("SCROLL") == "10.00 5.00");
    CHECK(ui.global("POINT") == "TOPLEFT S TOPLEFT -10.00 5.00");
    CHECK(ui.global("TINY") == "5");
    CHECK(ui.global("FAR") == "1000");

    const auto* child = ui.registry.findFrame("SChild");
    REQUIRE(child != nullptr);
    CHECK(child->parent() == ui.registry.findFrame("S"));
    CHECK(child->pointCount() == 1); // ClearAllPoints before the offset is applied (0x0048A510)
}

TEST_CASE("ui layout: each object knows who is anchored to it, and a destroyed region takes those anchors along") {
    UiFixture ui;
    auto& holder = ui.registry.createFrame("Frame", "Holder", nullptr);
    auto& other = ui.registry.createFrame("Frame", "Other", nullptr);
    auto& child = ui.registry.createFrame("Frame", "Child", nullptr);
    child.setPoint(FramePoint::TopLeft, {.relativeTo = &holder});
    child.setPoint(FramePoint::BottomRight, {.relativeTo = &holder, .relativePoint = FramePoint::BottomRight});
    CHECK(holder.dependents().size() == 2);
    child.setPoint(FramePoint::TopLeft, {.relativeTo = &other}); // replacing a point moves its entry
    CHECK(holder.dependents().size() == 1);
    CHECK(other.dependents().size() == 1);
    child.clearPoint(FramePoint::BottomRight);
    CHECK(holder.dependents().empty());
    child.clearPoints();
    CHECK(other.dependents().empty());

    auto& region = ui.registry.createRegion("Texture", {}, holder);
    auto& texture = ui.registry.createRegion("Texture", {}, holder);
    texture.setPoint(FramePoint::Left, {.relativeTo = &region});
    texture.setPoint(FramePoint::Right, {.relativeTo = &other});
    region.setPoint(FramePoint::Center, {.relativeTo = &other});
    child.setPoint(FramePoint::Top, {.relativeTo = &region});
    CHECK(other.dependents().size() == 2);
    ui.registry.destroyRegion(region);
    CHECK_FALSE(texture.point(FramePoint::Left).has_value());
    CHECK(texture.point(FramePoint::Right).has_value());
    CHECK_FALSE(child.point(FramePoint::Top).has_value());
    CHECK(other.dependents().size() == 1); // the destroyed region's own anchor is gone from it
    CHECK(holder.regions().size() == 1);
}
