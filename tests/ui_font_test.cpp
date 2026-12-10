#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/ui/font.hpp"
#include "ow/ui/glue_renderer.hpp"
#include "ow/ui/interface.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <algorithm>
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

// orig: Text_Utf8EscapeScanner 0x006BD5A0 needs all eight hex digits, reads AA but writes 0xFFRRGGBB,
// and |r puts the font's colour back. T-0502.
TEST_CASE("ui fonts: |c gives each glyph its own colour") {
    std::vector<ui::TextPiece> pieces;
    ui::splitText("|cff20ff20ab|rcd", pieces);
    REQUIRE(pieces.size() == 4);
    CHECK(pieces[0].codepoint == U'a');
    CHECK(pieces[0].color == 0x20FF20u);
    CHECK(pieces[1].color == 0x20FF20u);
    CHECK(pieces[2].codepoint == U'c');
    CHECK(pieces[2].color == 0xFFFFFFFFu);
    CHECK(pieces[3].color == 0xFFFFFFFFu);
    // Fewer than eight hex digits leaves the bar a glyph, as the client does when its scanner fails.
    CHECK(glyphs("|cff20ff2") == U"|cff20ff2");
    const glm::vec4 green = ui::glyphTint(0xFF20FF20u, glm::vec4{1.0f, 1.0f, 1.0f, 0.5f}, ui::GlyphPass::Glyph);
    CHECK(green.r == doctest::Approx(32.0f / 255.0f));
    CHECK(green.g == doctest::Approx(1.0f));
    CHECK(green.b == doctest::Approx(32.0f / 255.0f));
    CHECK(green.a == doctest::Approx(0.5f));
    const glm::vec4 plain = ui::glyphTint(0xFFFFFFFFu, glm::vec4{0.5f, 0.25f, 0.0f, 0.5f}, ui::GlyphPass::Glyph);
    CHECK(plain.r == doctest::Approx(0.5f));
    CHECK(plain.g == doctest::Approx(0.25f));
    CHECK(plain.b == doctest::Approx(0.0f));
    CHECK(plain.a == doctest::Approx(0.5f));
}

// A |c colour tints only the glyph: the client's shadow vertices all take the string's shadow colour
// (0x006C4440, from 0x006C5E90 with CGxString +0x30) and its outline is black in the glyph texture. Tinting
// them too put a green halo round GlueDialog's support link (T-0649).
TEST_CASE("ui fonts: a |c colour leaves the shadow and outline their own colour") {
    const glm::vec4 shadow{0.0f, 0.0f, 0.0f, 0.75f};
    for (const ui::GlyphPass pass : {ui::GlyphPass::Shadow, ui::GlyphPass::Outline}) {
        const glm::vec4 tint = ui::glyphTint(0xFF06FF07u, shadow, pass);
        CHECK(tint.r == doctest::Approx(0.0f));
        CHECK(tint.g == doctest::Approx(0.0f));
        CHECK(tint.b == doctest::Approx(0.0f));
        CHECK(tint.a == doctest::Approx(0.75f));
    }
    const glm::vec4 glyph = ui::glyphTint(0xFF06FF07u, glm::vec4{1.0f, 0.82f, 0.0f, 0.75f}, ui::GlyphPass::Glyph);
    CHECK(glyph.r == doctest::Approx(6.0f / 255.0f));
    CHECK(glyph.g == doctest::Approx(1.0f));
    CHECK(glyph.b == doctest::Approx(7.0f / 255.0f));
    CHECK(glyph.a == doctest::Approx(0.75f));
}

// The tint GlueRenderer::drawGlyphs takes comes from the laid-out glyph, so the colour survives the
// line scan. T-0502.
TEST_CASE("ui fonts: |c colours reach the laid-out glyphs" * doctest::skip(!ow::test::clientDir())) {
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    ui::FontMeasure fonts([&fs](std::string_view path) -> std::optional<std::string> {
        auto data = fs.read(path);
        if (!data) {
            return std::nullopt;
        }
        return std::string(core::asChars(std::span<const std::uint8_t>(*data)));
    });
    const ui::FontSpec spec{.file = "Fonts\\FRIZQT__.TTF", .height = 12.0f};
    ui::TextLayout laid;
    REQUIRE(fonts.layout(spec, "|cff20ff20Hi|r!", 1200.0f / 768.0f, 0.0f, laid));
    REQUIRE(laid.glyphs.size() == 3);
    CHECK(laid.glyphs[0].codepoint == U'H');
    CHECK(laid.glyphs[0].color == 0x20FF20u);
    CHECK(laid.glyphs[1].color == 0x20FF20u);
    CHECK(laid.glyphs[2].codepoint == U'!');
    CHECK(laid.glyphs[2].color == 0xFFFFFFFFu);
}

// SetText stores the rewritten text, so GetText answers the plural form, not the escape (T-0507).
TEST_CASE("ui fonts: the stored text has its |4 escape resolved") {
    CHECK(ui::resolvePluralText("1 |4Second:Seconds;") == "1 Second");
    CHECK(ui::resolvePluralText("18 |4Second:Seconds;") == "18 Seconds");
    CHECK(ui::resolvePluralText("-1 |4Second:Seconds;") == "-1 Second");
    CHECK(ui::resolvePluralText("2 |45") == "2 |45");       // a digit after the 4 is not a plural escape
    CHECK(ui::resolvePluralText("a||4b:c;") == "a||4b:c;"); // a doubled bar is literal
    CHECK(ui::resolvePluralText("1 |4|cffff0000Second:Seconds;") == "1 |cffff0000Second");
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
    ui.script->textSize = [](const ui::FontSpec& font, std::string_view text, float, float) {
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
  <Font name="PlainFont" font="Fonts\ARIALN.TTF" virtual="true">
    <FontHeight><AbsValue val="12"/></FontHeight>
  </Font>
  <Font font="Fonts\ARIALN.TTF"/>
</Ui>)";
    ui.files["Frames.xml"] = R"(<Ui>
  <Frame name="Holder">
    <Layers><Layer>
      <FontString name="Label" inherits="WideFont" text="Hello"/>
      <FontString name="Empty" inherits="BaseFont"/>
      <FontString name="Plain" inherits="PlainFont"/>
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
        -- orig: Script_FontString_GetFont 0x0048D510 pushes an empty C string for no flags, not nil.
        R9 = select(3, Plain:GetFont()) .. "|" .. select(3, Label:GetFont())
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
    CHECK(ui.global("R9") == "|OUTLINE");
    CHECK(ui.global("R8").contains("Label:SetFontObject(): Couldn't find font named NoSuchFont"));
}

// A FontString gives the GX font its height times its effective scale before it is rasterised
// (orig: CSimpleFontString_SetFont 0x00483750 -> GxuFont_Create 0x004BE9C0 -> HeightToPixels 0x006C0B20,
// capped at 32 by 0x006C22F0). Scale 1 is the old behaviour; below it the glyphs shrink, above it grow.
// T-0478.
TEST_CASE("ui fonts: the raster size follows the region's effective scale") {
    const ui::FontSpec spec{.file = "Fonts\\FRIZQT__.TTF", .height = 10.0f};
    constexpr float kPpu = 1200.0f / 768.0f;            // 1.5625 screen pixels per UI unit at 1200 lines
    CHECK(ui::fontPixelSize(spec, kPpu) == 16);         // scale 1: as before
    CHECK(ui::fontPixelSize(spec, kPpu * 0.9f) == 14);  // uiScale 0.9: ~11% fewer pixels
    CHECK(ui::fontPixelSize(spec, kPpu * 1.25f) == 20); // scale above 1 rounds up
    const ui::FontSpec huge{.file = "Fonts\\FRIZQT__.TTF", .height = 22.0f};
    CHECK(ui::fontPixelSize(huge, kPpu) == 32);        // the glyph cache's cap
    CHECK(ui::fontPixelSize(huge, kPpu * 0.9f) == 31); // under the cap at 0.9
}

// CharacterNameText's box is 16.875 px tall for a 17 px line at 1920x1200: the client centres that
// text on r.y, while a floor put ours a pixel high. The 10 px GameFontNormalSmall lines have a whole
// number of pixels in their box, so both rules agree there. T-0501.
TEST_CASE("ui fonts: vertical placement rounds the middle, baseline loses a pixel") {
    ui::FontSpec spec;
    const ui::Rect box{.x = 0.0f, .y = 100.0f, .w = 300.0f, .h = 16.875f};
    CHECK(ui::GlueRenderer::blockTop(spec, box, 17) == doctest::Approx(100.0f));
    CHECK(ui::GlueRenderer::blockTop(spec, ui::Rect{.y = 100.0f, .h = 14.0f}, 14) == doctest::Approx(100.0f));
    spec.justifyV = "TOP";
    CHECK(ui::GlueRenderer::blockTop(spec, box, 17) == doctest::Approx(100.0f));
    spec.justifyV = "BOTTOM";
    CHECK(ui::GlueRenderer::blockTop(spec, box, 17) == doctest::Approx(99.875f));
    CHECK(ui::GlueRenderer::textBaseline(14, ui::FontOutline::None) == 13);
    CHECK(ui::GlueRenderer::textBaseline(17, ui::FontOutline::None) == 16);
    CHECK(ui::GlueRenderer::textBaseline(23, ui::FontOutline::Normal) == 20); // the login buttons
}

// The host's textSize callback measures at pixelsPerUnit * scale, so its UI-unit answer is the
// client's GetStringWidth (0x00483E80): the scaled extent divided by the scale. The answer stays in
// unscaled units while the underlying raster (and so the drawn glyphs) shrinks or grows. T-0478.
TEST_CASE("ui fonts: textSize measures at the effective scale" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    auto created = ui::Interface::create(fs, {.screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200});
    REQUIRE(created.has_value());
    ui::Interface& iface = **created;
    const ui::FontSpec spec{
        .file = "Fonts\\FRIZQT__.TTF",
        .height = 10.0f,
        .outline = ui::FontOutline::Normal,
        .shadowX = 1.0f,
        .shadowY = -1.0f,
    };
    CHECK(iface.pixelsPerUnit() == doctest::Approx(1200.0f / 768.0f));
    const auto& measure = iface.script().textSize;
    REQUIRE(measure != nullptr);
    const auto at1 = measure(spec, "High", 0.0f, 1.0f);
    const auto at09 = measure(spec, "High", 0.0f, 0.9f);
    const auto at125 = measure(spec, "High", 0.0f, 1.25f);
    REQUIRE(at1.has_value());
    REQUIRE(at09.has_value());
    REQUIRE(at125.has_value());
    // The reported width stays in the font's own (unscaled) units, close to scale 1 despite the different
    // raster; the client divides by the scale for exactly this reason.
    CHECK(at09->first == doctest::Approx(at1->first).epsilon(0.1f));
    CHECK(at125->first == doctest::Approx(at1->first).epsilon(0.1f));
    // In screen pixels the smaller raster really draws a narrower string at 0.9.
    CHECK(at09->first * iface.pixelsPerUnit() * 0.9f < at1->first * iface.pixelsPerUnit());
    CHECK(at125->first * iface.pixelsPerUnit() * 1.25f > at1->first * iface.pixelsPerUnit());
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

// EULAText block 36, TOSFont (FRIZQT__.TTF 12 OUTLINE) wrapped to 530 units. The original lays it
// out in 8 lines (97.28 units); ours used to need 9 (109.44). T-0244's probes on the original pin
// the counts: changing only '/' or only '.' in the URL keeps 8 lines, changing both gives 9, and
// one dot after "www." alone gives 9. FUN_006C02F0 admits breaks after '-', ';' and '/', never
// after '.' or ':'; the punctuation changes where the client's persistent break state lands on the
// following lines, not the break predicate itself (T-0303).
// orig: CSimpleFontString_GetStringHeight 0x00483FA0 -> CSimpleFontString_WrapText 0x00483A40 ->
// FUN_006C1D40 0x006C1D40 / FUN_006C02F0 0x006C02F0.
TEST_CASE("ui fonts: EULAText block 36 wraps like the client" * doctest::skip(!ow::test::clientDir())) {
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    ui::FontMeasure fonts([&fs](std::string_view path) -> std::optional<std::string> {
        auto data = fs.read(path);
        if (!data) {
            return std::nullopt;
        }
        return std::string(core::asChars(std::span<const std::uint8_t>(*data)));
    });
    const ui::FontSpec spec{.file = "Fonts\\FRIZQT__.TTF", .height = 12.0f, .outline = ui::FontOutline::Normal};
    constexpr float kPpu = 1200.0f / 768.0f;
    const std::string text =
        "3. Service and Terms of Use. You must accept the Terms of Use in order to access the Service and play the "
        "Game. The Terms of Use agreement governs all aspects of game play. You may view the Terms of Use by visiting "
        "the following website: http://www.worldofwarcraft.com/legal/termsofuse.shtml. If you do not agree with the "
        "Terms of Use, then (a) you may not register for an Account to play the Game, and (b) you may call "
        "(800)757-7707 within thirty (30) days after the original purchase to arrange to return the Game and to "
        "request a full refund of the purchase price. Once you accept the License Agreement and the Terms of Use, "
        "you will no longer be eligible for a refund.";
    const auto lineCount = [&](std::string_view value) {
        ui::TextLayout laid;
        REQUIRE(fonts.layout(spec, value, kPpu, 530.0f, laid));
        return laid.lines.size();
    };
    CHECK(lineCount(text) == 8);
    std::string noSlash = text;
    std::ranges::replace(noSlash, '/', 'x');
    CHECK(lineCount(noSlash) == 8); // slashes gone: the remaining punctuation still lands the breaks
    std::string noDot = text;
    std::ranges::replace(noDot, '.', 'x');
    CHECK(lineCount(noDot) == 8); // dots gone: the slashes change the persistent break state
    std::ranges::replace(noSlash, '.', 'x');
    CHECK(lineCount(noSlash) == 9); // neither left: one more line
    const std::string oneDot =
        "3. Service and Terms of Use. You must accept the Terms of Use in order to access the Service and play the "
        "Game. The Terms of Use agreement governs all aspects of game play. You may view the Terms of Use by visiting "
        "the following website: httpxxxwww.worldofwarcraftxcomxlegalxtermsofusexshtmlx If you do not agree with the "
        "Terms of Use, then (a) you may not register for an Account to play the Game, and (b) you may call "
        "(800)757-7707 within thirty (30) days after the original purchase to arrange to return the Game and to "
        "request a full refund of the purchase price. Once you accept the License Agreement and the Terms of Use, "
        "you will no longer be eligible for a refund.";
    CHECK(lineCount(oneDot) == 9); // one dot after "www." is not enough on its own
    CHECK(lineCount(text) == 8);   // no state leaked between the probes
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
