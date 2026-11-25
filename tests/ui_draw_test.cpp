/// @file ui_draw_test.cpp
/// What drawing the frames needs (T-0218): strata and levels, backdrops, button states, the draw order
/// and the regions' looks, each as the original answers it (docs/re/ui.md "Drawing").
#include "ui_fixture.hpp"

#include "ow/ui/frame_draw.hpp"
#include "ow/ui/glue_renderer.hpp"
#include "ow/ui/widget.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

using ow::test::UiFixture;
namespace ui = ow::ui;

namespace {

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

const ui::Frame& frame(const UiFixture& ui, const char* name) {
    const ui::Frame* found = ui.registry.findFrame(name);
    REQUIRE(found != nullptr);
    return *found;
}

} // namespace

TEST_CASE("ui draw: strata and levels follow the parent, and a level change moves the children") {
    UiFixture ui;
    const std::string log = loadXml(ui, R"(<Ui>
  <Frame name="Top" frameStrata="HIGH">
    <Frames>
      <Frame name="$parentChild"><Frames><Frame name="$parentGrand"/></Frames></Frame>
      <Frame name="$parentLifted" frameLevel="5"/>
    </Frames>
  </Frame>
  <Frame name="Bad" frameStrata="NOPE" frameLevel="0"/>
  <Script>
    BORN = TopChildGrand:GetFrameStrata() .. TopChildGrand:GetFrameLevel() .. "," .. TopLifted:GetFrameLevel()
    Top:SetFrameLevel(3)
    RAISED = TopChild:GetFrameLevel() .. "," .. TopChildGrand:GetFrameLevel() .. "," .. TopLifted:GetFrameLevel()
    TopChild:SetFrameStrata("DIALOG")
    STRATA = TopChildGrand:GetFrameStrata() .. "," .. Top:GetFrameStrata()
    Top:SetFrameLevel(4)
    OTHER = TopChild:GetFrameLevel() .. "," .. TopLifted:GetFrameLevel()
    DEFAULT = Bad:GetFrameStrata() .. Bad:GetFrameLevel()
    NEGATIVE = select(2, pcall(Top.SetFrameLevel, Top, -1))
    UNKNOWN = select(2, pcall(Top.SetFrameStrata, Top, "NOPE"))
  </Script>
</Ui>)");
    INFO(log);
    INFO(errors(ui));
    CHECK(ui.global("BORN") == "HIGH2,5");       // parent + 1 a generation; frameLevel= sets its own
    CHECK(ui.global("RAISED") == "4,5,8");       // all moved by 3 (0x004910A0)
    CHECK(ui.global("STRATA") == "DIALOG,HIGH"); // a frame and its children (0x00491020)
    CHECK(ui.global("OTHER") == "4,9");          // a child in another strata stays
    CHECK(ui.global("DEFAULT") == "MEDIUM0");    // a top-level frame (0x004911B0)
    CHECK(log.contains("Frame Bad: Unknown frame strata: NOPE"));
    CHECK(log.contains("Frame Bad: Unknown frame level: 0"));
    CHECK(ui.global("NEGATIVE").contains("Top:SetFrameLevel(): Passed negative frame level: -1"));
    CHECK(ui.global("UNKNOWN").contains("Top:SetFrameStrata(): Unknown frame strata: NOPE"));
}

// The login screen's account box, cut as the original cuts it (its GetTexCoord and GetPoint, T-0218).
TEST_CASE("ui draw: a backdrop is nine textures, placed and cut as the client's") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="Box">
    <Size x="200" y="37"/>
    <Anchors><Anchor point="CENTER"/></Anchors>
    <Backdrop bgFile="Bg" edgeFile="Edge" tile="true">
      <BackgroundInsets><AbsInset left="10" right="5" top="4" bottom="9"/></BackgroundInsets>
      <TileSize><AbsValue val="16"/></TileSize>
      <EdgeSize><AbsValue val="16"/></EdgeSize>
    </Backdrop>
  </Frame>
  <Script>
    Box:SetBackdropBorderColor(0.8, 0.8, 0.8)
    Box:SetBackdropColor(0.09, 0.09, 0.09)
    COUNT = Box:GetNumRegions()
    BORDER = string.format("%.4f", select(1, select(2, Box:GetRegions()):GetVertexColor()))
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("COUNT") == "9");
    CHECK(ui.global("BORDER") == "0.8000");
    const ui::Frame& box = frame(ui, "Box");
    REQUIRE(box.backdrop.has_value());
    const auto pieces = box.backdrop.value_or(ui::Backdrop{}).pieces;
    REQUIRE(std::ranges::none_of(pieces, [](const ui::Region* p) { return p == nullptr; }));
    // Never shown: 0..1 still, as the original's hidden frames answer.
    CHECK(pieces[1]->texCoord[3] == doctest::Approx(1.0f));
    ui::DrawList list;
    list.collect(ui.registry, {.width = 1024.0f, .height = 768.0f});
    CHECK(list.items().size() == 9);
    const auto& bg = *pieces[0];
    CHECK(bg.layer == ui::DrawLayer::Background);
    CHECK(bg.texCoord[6] == doctest::Approx(12.5f)); // 200 / 16
    CHECK(bg.texCoord[7] == doctest::Approx(2.3125f));
    // The background's bottom right takes the top inset (sic, 0x004A2E00).
    CHECK(bg.point(ui::FramePoint::BottomRight).value_or(ui::Anchor{}).y == doctest::Approx(4.0f));
    const std::array left{0.0078f, 0.0625f, 0.0078f, 0.25f, 0.1172f, 0.0625f, 0.1172f, 0.25f};
    const std::array top{0.2578f, 10.4375f, 0.3672f, 10.4375f, 0.2578f, 0.0625f, 0.3672f, 0.0625f};
    const std::array corner{0.5078f, 0.0625f, 0.5078f, 0.9375f, 0.6172f, 0.0625f, 0.6172f, 0.9375f};
    for (std::size_t i = 0; i < 8; ++i) {
        CHECK(pieces[1]->texCoord.at(i) == doctest::Approx(left.at(i)).epsilon(0.001));
        CHECK(pieces[3]->texCoord.at(i) == doctest::Approx(top.at(i)).epsilon(0.001));
        CHECK(pieces[5]->texCoord.at(i) == doctest::Approx(corner.at(i)).epsilon(0.001));
    }
    CHECK(pieces[1]->layout.width == doctest::Approx(16.0f));
    CHECK(pieces[3]->layout.height == doctest::Approx(16.0f));
}

TEST_CASE("ui draw: a button shows the texture for its state, a check button its check") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Font name="Norm" font="F.ttf"><FontHeight><AbsValue val="12"/></FontHeight><Color r="1" g="0.82" b="0"/></Font>
  <Font name="Grey" font="F.ttf"><FontHeight><AbsValue val="12"/></FontHeight><Color r="0.5" g="0.5" b="0.5"/></Font>
  <Button name="B" text="Okay">
    <NormalTexture file="Up"/><PushedTexture file="Down"/><DisabledTexture file="Off"/>
    <HighlightTexture file="Glow" alphaMode="ADD"/>
    <NormalFont style="Norm"/><DisabledFont style="Grey"/>
  </Button>
  <CheckButton name="C"><CheckedTexture file="Tick"/><DisabledCheckedTexture file="GreyTick"/></CheckButton>
  <Script>
    local function shown() local s = "" for _, r in ipairs({B:GetRegions()}) do s = s .. (r:IsShown() and "1" or "0") end return s end
    FRESH = shown() .. B:GetButtonState()
    TEXT = B:GetFontString():GetText() .. "," .. select(5, B:GetRegions()):GetText() -- made after the textures
    LAYER = B:GetHighlightTexture():GetDrawLayer() .. B:GetHighlightTexture():GetBlendMode()
    B:SetButtonState("PUSHED") PUSHED = shown() .. B:GetButtonState()
    B:SetButtonState("NORMAL") B:Disable() DISABLED = shown() .. B:GetButtonState()
    GREY = string.format("%.2f", B:GetFontString():GetTextColor())
    C:SetChecked(2) local a = C:GetCheckedTexture():IsShown() and 1 or 0
    C:SetChecked("0") local b = C:GetCheckedTexture():IsShown() and 1 or 0
    C:SetChecked(1) C:Disable()
    CHECKS = a .. b .. (C:GetCheckedTexture():IsShown() and 1 or 0) .. (C:GetDisabledCheckedTexture():IsShown() and 1 or 0)
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("FRESH") == "10011NORMAL"); // Up, Down, Off, Glow, the text
    CHECK(ui.global("TEXT") == "Okay,Okay");
    CHECK(ui.global("LAYER") == "HIGHLIGHTADD");
    CHECK(ui.global("PUSHED") == "01011PUSHED");
    CHECK(ui.global("DISABLED") == "00111DISABLED");
    CHECK(ui.global("GREY") == "0.50");
    CHECK(ui.global("CHECKS") == "1001");
}

TEST_CASE("ui draw: the draw order is strata, level, creation, then layer with the textures first") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="High" frameStrata="HIGH" setAllPoints="true">
    <Layers><Layer level="BACKGROUND"><Texture name="HighBack"><Color r="1"/></Texture></Layer></Layers>
  </Frame>
  <Button name="Low" setAllPoints="true">
    <Layers>
      <Layer level="OVERLAY"><Texture name="LowOver"><Color r="1"/></Texture></Layer>
      <Layer level="ARTWORK">
        <FontString name="LowText" text="x"/>
        <Texture name="LowArt"><Color r="1"/></Texture>
      </Layer>
    </Layers>
    <HighlightTexture name="LowGlow"><Color r="1"/></HighlightTexture>
    <Frames>
      <Frame name="LowChild" setAllPoints="true">
        <Layers><Layer level="BACKGROUND"><Texture name="ChildBack"><Color r="1"/></Texture></Layer></Layers>
      </Frame>
    </Frames>
  </Button>
  <Frame name="Hidden" hidden="true" setAllPoints="true">
    <Layers><Layer><Texture name="HiddenTex"><Color r="1"/></Texture></Layer></Layers>
  </Frame>
</Ui>)");
    INFO(errors(ui));
    const auto names = [&](const ui::Frame* highlighted) {
        ui::DrawList list;
        list.collect(ui.registry, {.width = 1024.0f, .height = 768.0f}, highlighted);
        std::vector<std::string> out;
        for (const auto& item : list.items()) {
            out.push_back(item.region->name());
        }
        return out;
    };
    CHECK(names(nullptr) == std::vector<std::string>{"LowArt", "LowText", "LowOver", "ChildBack", "HighBack"});
    CHECK(names(&frame(ui, "Low")) ==
          std::vector<std::string>{"LowArt", "LowText", "LowOver", "LowGlow", "ChildBack", "HighBack"});
}

// The client's scissor for a scroll child is its scroll frame's rectangle clamped to the viewport
// (0x0096B610), not the child's rectangle. GlueRenderer drops an empty clip and cuts textured quads
// to a partial one, so a region hanging past the frame still carries the frame's full scissor.
// SetPortraitTexture (T-0343): a Texture with a unit portrait reaches the GPU through its own draw item,
// in the same rectangle and layer as the texture it replaced.
TEST_CASE("ui draw: a portrait Texture is drawn in its own rectangle") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Frame name="PortraitFrame">
  <Size x="64" y="64"/>
  <Anchors><Anchor point="CENTER"/></Anchors>
  <Layers><Layer><Texture name="Portrait"/></Layer></Layers>
</Frame></Ui>)");
    auto* frame = ui.registry.findFrame("PortraitFrame");
    REQUIRE(frame != nullptr);
    auto* region = frame->regions().front();
    REQUIRE(region != nullptr);
    region->portrait = ui::PortraitScene{.unit = 0x11, .serial = 3};

    ui::DrawList list;
    list.collect(ui.registry, {.width = 1024.0f, .height = 768.0f});
    const auto it =
        std::ranges::find_if(list.items(), [](const ui::DrawItem& item) { return item.portrait != nullptr; });
    REQUIRE(it != list.items().end());
    CHECK(it->portrait == region);
    CHECK(it->rect.right - it->rect.left == doctest::Approx(64.0f));
    CHECK(it->rect.top - it->rect.bottom == doctest::Approx(64.0f));
}

TEST_CASE("ui draw: a scroll child carries the scissor its textures are cut to") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <ScrollFrame name="S">
    <Size x="100" y="50"/>
    <Anchors><Anchor point="TOPLEFT"/></Anchors>
    <ScrollChild>
      <Frame name="SChild">
        <Size x="140" y="70"/>
        <Layers><Layer>
          <Texture name="Inside"><Size x="140" y="35"/><Anchors><Anchor point="TOPLEFT"/></Anchors><Color r="1"/></Texture>
          <Texture name="Cut"><Size x="140" y="35"/><Anchors><Anchor point="TOPLEFT" y="-30"/></Anchors><Color r="1"/></Texture>
          <Texture name="Outside"><Size x="140" y="35"/><Anchors><Anchor point="TOPLEFT" y="-65"/></Anchors><Color r="1"/></Texture>
        </Layer></Layers>
      </Frame>
    </ScrollChild>
  </ScrollFrame>
  <ScrollFrame name="Off">
    <Size x="100" y="50"/>
    <Anchors><Anchor point="TOPLEFT" y="800"/></Anchors>
    <ScrollChild>
      <Frame name="OffChild">
        <Size x="140" y="70"/>
        <Layers><Layer>
          <Texture name="OffTex"><Size x="140" y="35"/><Anchors><Anchor point="TOPLEFT"/></Anchors><Color r="1"/></Texture>
        </Layer></Layers>
      </Frame>
    </ScrollChild>
  </ScrollFrame>
</Ui>)");
    INFO(errors(ui));
    ui::DrawList list;
    list.collect(ui.registry, {.width = 1024.0f, .height = 768.0f});
    const auto named = [&](std::string_view name) -> const ui::DrawItem& {
        const auto it = std::ranges::find_if(list.items(), [&](const ui::DrawItem& item) {
            return item.region != nullptr && item.region->name() == name;
        });
        REQUIRE(it != list.items().end());
        return *it;
    };
    // S is 0..100 by 718..768; its child hangs past it at every edge except the top, and two of
    // the three textures hang past its bottom. None of that changes the scissor.
    for (const std::string_view name : {"Inside", "Cut", "Outside"}) {
        const auto& item = named(name);
        REQUIRE(item.clip.has_value());
        CHECK(item.clip->left == doctest::Approx(0.0f));
        CHECK(item.clip->right == doctest::Approx(100.0f));
        CHECK(item.clip->bottom == doctest::Approx(718.0f));
        CHECK(item.clip->top == doctest::Approx(768.0f));
    }
    // Off lies past the viewport's top edge: its child gets an empty clip, so no quad is submitted.
    const auto& off = named("OffTex");
    REQUIRE(off.clip.has_value());
    CHECK(off.clip->right <= off.clip->left);
    CHECK(off.clip->top <= off.clip->bottom);
}

TEST_CASE("ui draw: a region's look as the original keeps it") {
    UiFixture ui;
    loadXml(ui, R"(<Ui>
  <Frame name="F">
    <Layers><Layer level="BORDER">
      <Texture name="Tinted" file="Interface\Glues\Shadow.blp" alpha="0.85">
        <TexCoords left="0.25" right="0.75" top="0" bottom="0.5"/>
        <Color r="1" g="1" b="1" a="0.85"/>
      </Texture>
      <Texture name="Solid"><Color r="0.9" g="0" b="0"/></Texture>
      <FontString name="Label" text="hi"/>
    </Layer></Layers>
  </Frame>
  <EditBox name="E"><FontString inherits="Nothing"/></EditBox>
  <Script>
    PATH = Tinted:GetTexture() .. "," .. Solid:GetTexture()
    ALPHA = string.format("%.4f,%.4f", Tinted:GetAlpha(), select(4, Tinted:GetVertexColor()))
    COORDS = table.concat({Tinted:GetTexCoord()}, ",")
    LAYER = Tinted:GetDrawLayer()
    Label:SetVertexColor(0.1, 0.2, 0.3)
    TEXT = string.format("%.4f", Label:GetTextColor())
    EDIT = E:GetNumRegions() .. select(1, E:GetRegions()):GetObjectType() .. select(5, E:GetRegions()):GetDrawLayer()
  </Script>
</Ui>)");
    INFO(errors(ui));
    CHECK(ui.global("PATH") == "Interface\\Glues\\Shadow,SolidTexture"); // without the extension
    CHECK(ui.global("ALPHA") == "0.8510,0.8510");                        // one byte for both
    CHECK(ui.global("COORDS") == "0.25,0,0.25,0.5,0.75,0,0.75,0.5");
    CHECK(ui.global("LAYER") == "BORDER");
    CHECK(ui.global("TEXT") == "0.1020");             // a font string's vertex colour is its text's, in bytes
    CHECK(ui.global("EDIT") == "5FontStringOVERLAY"); // its text, 3 highlight textures, the cursor
    const auto* solid = dynamic_cast<const ui::Region*>(frame(ui, "F").regions()[1]);
    REQUIRE(solid != nullptr);
    REQUIRE(solid->solidColor.has_value());
    CHECK(solid->solidColor.value_or(glm::vec4{0.0f}).r ==
          doctest::Approx(229.0f / 255.0f)); // 0.9 is 229, as the client's
    CHECK(ui::quantizeColor({0.78f, 0.0f, 0.0f, 1.0f}).r == doctest::Approx(199.0f / 255.0f));
}

// orig: FUN_004A3CA0 / Script_GetTextColor 0x0048D890 multiply the colour byte by the float
// _kByteToUnit (0x3B80806E), not by 1/255; the live GameFontNormal answer is recorded in
// .re-cache/T-0505/orig.txt: 0.99999780301005 0.81960606575012 0 0.99999779462814.
TEST_CASE("ui draw: GetTextColor converts the stored bytes with the client's constant") {
    UiFixture ui;
    loadXml(ui, R"(<Ui><Frame name="F"><Layers><Layer>
      <FontString name="Label" inherits="GameFontNormal"/>
    </Layer></Layers></Frame><Script>
      Label:SetVertexColor(1, 0.82, 0, 1)
      R1, R2, R3, R4 = Label:GetTextColor()
    </Script></Ui>)");
    INFO(errors(ui));
    CHECK(ui.vm.errors().empty());
    // The live answer is 0.99999780301005 0.81960606575012 0 0.99999779462814: the client's x87
    // rounds some of the byte products to float32. The double product is within 3e-8 of each.
    CHECK(ui.global("R1") == "0.99999780301005"); // 255 * the constant, not 1
    CHECK(ui.global("R2") == "0.81960604246706"); // 209 * the constant (3e-8 from the live x87 value)
    CHECK(ui.global("R3") == "0");
    CHECK(ui.global("R4") == "0.99999780301005");
}

// T-0388: the original's CSimpleEditBox keeps the caret inside its text insets by sliding the shown text.
// From its layout 0x00966710 -> 0x009649d0: the caret stays where it is inside the visible window, moves to
// 0.25 of the box when it goes off the left and to 0.75 when it goes off the right.
TEST_CASE("ui draw: an edit box scrolls its text to keep the cursor in view") {
    const auto scroll = [](float caret, float width, float previous) {
        return ui::GlueRenderer::editScrollFromWidths(caret, width, previous, 1.0f);
    };
    CHECK(scroll(0.0f, 100.0f, 0.0f) == 0.0f);
    CHECK(scroll(99.0f, 100.0f, 0.0f) == 0.0f); // still inside the 0.8-unit right gap
    CHECK(scroll(100.0f, 100.0f, 0.0f) == doctest::Approx(25.0f));
    CHECK(scroll(100.0f, 100.0f, 25.0f) == 25.0f); // still inside the scrolled window
    CHECK(scroll(160.0f, 100.0f, 25.0f) == doctest::Approx(85.0f));
    CHECK(scroll(30.0f, 100.0f, 25.0f) == 25.0f); // moving left inside the window keeps the start
    CHECK(scroll(10.0f, 100.0f, 25.0f) == 0.0f);  // off the left: clamp the 25% anchor at the start
    CHECK(ui::GlueRenderer::editScrollFromWidths(99.0f, 100.0f, 0.0f, 2.0f) == doctest::Approx(24.0f));
}

// T-0518: a short text fits without scrolling, but the login box's text rectangle begins at x=822.5.
// Snapping the pen down to 822 and requiring the first glyph's whole bitmap inside that rectangle dropped
// its `x`; the client cuts to whole bytes, so ink straddling the edge is still drawn.
TEST_CASE("ui draw: an edit box keeps a fractional pen and draws straddling glyphs") {
    const ui::Rect text{.x = 822.5f, .y = 350.0f, .w = 285.0f, .h = 16.0f};
    CHECK(ui::GlueRenderer::linePenX(822.5f, false) == doctest::Approx(822.0f));
    CHECK(ui::GlueRenderer::linePenX(822.5f, true) == doctest::Approx(822.5f));
    CHECK(ui::GlueRenderer::glyphOverlapsClip(822.5f, 350.0f, 16.0f, 16.0f, text));
    CHECK(ui::GlueRenderer::glyphOverlapsClip(822.0f, 350.0f, 16.0f, 16.0f, text));
    CHECK_FALSE(ui::GlueRenderer::glyphOverlapsClip(806.0f, 350.0f, 16.0f, 16.0f, text));
    CHECK_FALSE(ui::GlueRenderer::glyphOverlapsClip(1108.0f, 350.0f, 16.0f, 16.0f, text));
}
