#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/ui/font.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace ow;

namespace {

std::u32string glyphs(std::string_view text) {
    std::vector<ui::TextPiece> pieces;
    ui::splitText(text, pieces);
    std::u32string out;
    for (const auto& p : pieces) {
        out.push_back(p.kind == ui::TextPiece::Kind::Newline ? U'\n' : p.codepoint);
    }
    return out;
}

} // namespace

TEST_CASE("ui fonts: the display codes a measurement skips") {
    CHECK(glyphs("|cffff0000Red|r text") == U"Red text");
    CHECK(glyphs("a|nb\nc") == U"a\nb\nc");
    CHECK(glyphs("a||b") == U"a|b");
    CHECK(glyphs("|Hitem:6948|h[Hearthstone]|h") == U"[Hearthstone]");
    CHECK(glyphs("caf\xC3\xA9") == U"café");
}

// The client rewrites the plural escape before laying text out (0x00481FC0, selector 0x00817D10).
// enUS picks the second form for every count but 1; only ASCII digits before the bar count, no sign.
TEST_CASE("ui fonts: |4 picks the form by the number before it") {
    CHECK(glyphs("18 |4Second:Seconds; until logout") == U"18 Seconds until logout");
    CHECK(glyphs("1 |4Second:Seconds; until logout") == U"1 Second until logout");
    CHECK(glyphs("0 |4Second:Seconds;") == U"0 Seconds");
    CHECK(glyphs("2 |4Second:Seconds;") == U"2 Seconds");
    CHECK(glyphs("-1 |4Second:Seconds;") == U"-1 Second");
    CHECK(glyphs("-2 |4Second:Seconds;") == U"-2 Seconds");
    CHECK(glyphs("5 apples |4Second:Seconds;") == U"5 apples Seconds");
    CHECK(glyphs("2 |4Second:  Seconds;") == U"2 Seconds");        // spaces after the separator are dropped
    CHECK(glyphs("1 |4|cffff0000Second:Seconds;") == U"1 Second"); // the form is split again

    // Missing forms: the client copies from the separator (or the end) when the chosen form is absent.
    CHECK(glyphs("1 |4Second;") == U"1 Second");
    CHECK(glyphs("2 |4Second;") == U"2 ");
    CHECK(glyphs("1 |4:Seconds;") == U"1 ");
    CHECK(glyphs("2 |4:Seconds;") == U"2 Seconds");
    CHECK(glyphs("1 |4Second") == U"1 Second");
    CHECK(glyphs("2 |4Second") == U"2 ");
    CHECK(glyphs("1 |4") == U"1 ");
    CHECK(glyphs("2 |4") == U"2 ");
    CHECK(glyphs("2 |45") == U"2 |45"); // a digit after the 4 makes it an ordinary pair of glyphs
}

TEST_CASE("ui fonts: <Font> objects, inheritance and the client's warnings") {
    test::UiFixture ui;
    // A stand-in measurement: 2 units per character, the height for one line; nothing for no text.
    ui.script->textSize = [](const ui::FontSpec& font, std::string_view text, float) {
        return std::optional(std::pair{static_cast<float>(text.size()) * 2.0f, text.empty() ? 0.0f : font.height});
    };
    ui.files["T.toc"] = "Fonts.xml\nFrames.xml\n";
    ui.files["Fonts.xml"] = R"(<Ui>
  <Font name="BaseFont" font="Fonts\FRIZQT__.TTF" outline="NORMAL" virtual="true">
    <Shadow><Offset><AbsDimension x="1" y="-1"/></Offset></Shadow>
    <FontHeight><AbsValue val="12"/></FontHeight>
  </Font>
  <Font name="WideFont" inherits="BaseFont" spacing="2" justifyH="LEFT" virtual="true"/>
  <Font name="LostFont" inherits="NoSuchFont" virtual="true"/>
  <Font name="NoHeight" font="Fonts\ARIALN.TTF" virtual="true"/>
  <Font font="Fonts\ARIALN.TTF"/>
</Ui>)";
    ui.files["Frames.xml"] = R"(<Ui>
  <Frame name="Holder">
    <Layers><Layer>
      <FontString name="Label" inherits="WideFont" text="Hello"/>
      <FontString name="Empty" inherits="BaseFont"/>
    </Layer></Layers>
  </Frame>
  <Button name="Push" text="Go">
    <ButtonText name="$parentText"/>
    <NormalFont style="BaseFont"/>
  </Button>
</Ui>)";
    const std::string log = ui.load("T.toc");
    CHECK(log.contains("Couldn't find inherited font: NoSuchFont"));
    CHECK(log.contains("Font NoHeight: Missing font height in Font element"));
    CHECK(log.contains("Unnamed font node at top level"));

    const std::string script = R"(
        local file, height, flags = Label:GetFont()
        R1 = file .. "|" .. height .. "|" .. flags
        R2 = Label:GetFontObject():GetName() .. "|" .. Label:GetJustifyH()
        R3 = Label:GetWidth() .. "x" .. Label:GetHeight() .. " " .. Label:GetStringWidth()
        R4 = Empty:GetWidth() .. "x" .. Empty:GetHeight()
        local sx, sy = WideFont:GetShadowOffset()
        R5 = WideFont:GetObjectType() .. "|" .. WideFont:GetSpacing() .. "|" .. sx .. "," .. sy
        Label:SetFontObject("BaseFont")
        R6 = Label:GetFontObject():GetName() .. "|" .. Label:GetJustifyH()
        R7 = Push:GetTextWidth() .. "|" .. select(2, PushText:GetFont())
        local ok, message = pcall(Label.SetFontObject, Label, "NoSuchFont")
        R8 = message
    )";
    ui.vm.run(script, "test");
    CHECK(ui.vm.errors().empty());
    CHECK(ui.global("R1") == "Fonts\\FRIZQT__.TTF|12|OUTLINE");
    CHECK(ui.global("R2") == "WideFont|LEFT");
    CHECK(ui.global("R3") == "10x12 10"); // the text's size stands in for a size of 0
    CHECK(ui.global("R4") == "1x1");      // an empty FontString answers 1 x 1
    CHECK(ui.global("R5") == "Font|2|1,-1");
    CHECK(ui.global("R6") == "BaseFont|CENTER");
    CHECK(ui.global("R7") == "4|12"); // the button's text= and NormalFont reach its ButtonText
    CHECK(ui.global("R8").contains("Label:SetFontObject(): Couldn't find font named NoSuchFont"));
}

// The original's own answers at 1920x1200 (1228.8 x 768 UI units, 1200 / 768 pixels per unit) for
// glue FontStrings in FRIZQT__.TTF (T-0114's dump, docs/re/ui.md "Fonts").
TEST_CASE("ui fonts: text measures what the original's does" * doctest::skip(!ow::test::clientDir())) {
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    ui::FontMeasure fonts([&fs](std::string_view path) -> std::optional<std::string> {
        auto data = fs.read(path);
        if (!data) {
            return std::nullopt;
        }
        return std::string(core::asChars(std::span<const std::uint8_t>(*data)));
    });
    constexpr float kPixelsPerUnit = 1200.0f / 768.0f;
    const auto font = [](float height, float shadow, float spacing = 0.0f) {
        return ui::FontSpec{
            .file = "Fonts\\FRIZQT__.TTF",
            .height = height,
            .outline = ui::FontOutline::Normal,
            .spacing = spacing,
            .shadowX = shadow,
            .shadowY = -shadow,
        };
    };
    const auto size = [&](const ui::FontSpec& spec, std::string_view text, float wrap = 0.0f) {
        return fonts.measure(spec, text, kPixelsPerUnit, wrap).value_or(std::pair{-1.0f, -1.0f});
    };
    // OptionsFontSmall (10, shadow 1): 44 and 172 pixels by 16.
    // GlueFontDisableLarge's 18 and outline (T-0469). A realm name with a PvP suffix stays on one
    // line when it has LEFT/RIGHT anchors, even though its <Size x="1"/> makes GetWidth answer 1.
    CHECK(size(font(18, 0), "Paradise (PVP)", 244.0f).second == doctest::Approx(17.92f));
    CHECK(size(font(18, 0), "Paradise (PVP)", 1.0f).second == doctest::Approx(35.84f));
    CHECK(size(font(10, 1), "High").first == doctest::Approx(28.16f));
    CHECK(size(font(10, 1), "High").second == doctest::Approx(10.24f));
    CHECK(size(font(10, 1), "Game Sound Output").first == doctest::Approx(110.08f));
    // GlueFontNormal (15): "10" has a kerning pair of -1.77 pixels, which counts as 1.
    CHECK(size(font(15, 1), "10").first == doctest::Approx(22.40f));
    // GlueFontNormalHuge (22 = 34 pixels) is rasterised at 32: "Downloading Update" 338 by 32.
    CHECK(size(font(22, 2), "Downloading Update").first == doctest::Approx(216.32f));
    CHECK(size(font(22, 2), "Downloading Update").second == doctest::Approx(20.48f));
    // Wrapped to 235: RealmWizardLocationLabelDescription's two lines of 19 pixels.
    CHECK(size(font(12, 1), "(for best results choose the region closest to you)", 235.0f).second ==
          doctest::Approx(24.32f));
    CHECK(size(font(18, 2, 2.0f), "line one\nline two").second == doctest::Approx(38.4f)); // 2 x 28 + 4
}

// orig: 0x006C78F0's walk over the glyphs' vertices, a glyph's two edges a step apart (T-0473).
TEST_CASE("ui fonts: SetAlphaGradient's fade over the glyphs") {
    using ow::ui::textAlphaGradient;
    CHECK(textAlphaGradient(5, 3, 0, 255) == 255);  // no length: whole
    CHECK(textAlphaGradient(2, 3, 30, 255) == 255); // before the start
    // step = round(255 / 30) = 8 (8.5 to even): left edge 255, right edge 247
    CHECK(textAlphaGradient(3, 3, 30, 255) == 251);
    CHECK(textAlphaGradient(4, 3, 30, 255) == 235); // 239 and 231
    CHECK(textAlphaGradient(18, 3, 30, 255) == 11); // 15 and 7
    CHECK(textAlphaGradient(19, 3, 30, 255) == 0);  // both under 0
    CHECK(textAlphaGradient(40, 3, 30, 255) == 0);  // past start + length
    std::vector<ow::ui::TextPiece> pieces;
    CHECK(ow::ui::gradientGlyphCount("Hello world", pieces) == 11);
    CHECK(ow::ui::gradientGlyphCount("x\ny", pieces) == 2);
    CHECK(ow::ui::gradientGlyphCount("|cffff0000ab|r", pieces) == 2);
}
