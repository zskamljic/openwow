#pragma once

// The client's fonts: what a <Font> object or a FontString asks for (file, height, outline, ...), and
// the text measurement of its font engine, which a FontString's size comes from (GxuFont; orig:
// FUN_006C1430, FUN_006C8CC0; docs/re/ui.md "Fonts").

#include "ow/core/strings.hpp"

#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ow::ui {

enum class FontOutline : std::uint8_t { None, Normal, Thick };

// One font as the XML and the Lua API set it up. Heights and spacing are in UI units.
struct FontSpec {
    std::string file; // "Fonts\FRIZQT__.TTF"; empty: no font yet
    float height = 0.0f;
    FontOutline outline = FontOutline::None;
    bool monochrome = false;
    float spacing = 0.0f;
    std::string justifyH = "CENTER";
    std::string justifyV = "MIDDLE";
    float shadowX = 0.0f;
    float shadowY = 0.0f;
    glm::vec4 color{1.0f};                         // <Color>, SetTextColor
    glm::vec4 shadowColor{0.0f, 0.0f, 0.0f, 1.0f}; // <Shadow><Color>, SetShadowColor
};

// "NORMAL", "THICK", anything else (none), case-insensitive, as outline= and SetFont's flags read it.
[[nodiscard]] FontOutline parseOutline(std::string_view flags);
// SetFont's flags back: "OUTLINE", "THICKOUTLINE", "MONOCHROME", comma separated, or "".
[[nodiscard]] std::string outlineFlags(const FontSpec& spec);

// Text laid out in pixels as the client's font engine lays it out: each glyph's pen position on its line
// (the left of its advance; FreeType's bitmap left goes on top), the lines' widths, and the pixel size.
struct TextLayout {
    struct Glyph {
        char32_t codepoint = 0;
        int x = 0;                        // pixels from the line's left edge
        std::uint32_t color = 0xFFFFFFFF; // 0xRRGGBB from a |c escape; white: the font's own colour
        std::size_t byte = 0;             // the glyph's first byte in the unescaped text (T-0504)
    };
    struct Line {
        int width = 0;                          // pixels, as measure() counts them
        std::size_t first = 0, count = 0;       // into glyphs
        std::size_t firstByte = 0, endByte = 0; // the line's span in the unescaped text (T-0504)
    };
    int px = 0;       // the font's pixel height on this screen
    int lineStep = 0; // pixels from one line's top to the next's: px plus the spacing
    int height = 0;   // pixels, as measure() counts them
    std::vector<Glyph> glyphs;
    std::vector<Line> lines;
};

// The client's escape codes in display text (orig: FUN_006BD5A0): what a measurement sees of it.
struct TextPiece {
    enum class Kind : std::uint8_t { Glyph, Newline };
    Kind kind = Kind::Glyph;
    char32_t codepoint = 0;           // a Glyph's
    std::uint32_t color = 0xFFFFFFFF; // the current |c colour (0xRRGGBB) for this piece
    std::size_t byte = 0;             // its first byte in the unescaped text (T-0504)
};

// The GX font's pixel height for `spec` on a screen with `pixelsPerUnit` pixels per UI unit: the
// font height times that rate, rounded and capped at the glyph cache's 32 pixels. A FontString gives
// the font its height times its effective scale (orig: 0x00483750 -> 0x004BE9C0 -> 0x006C0B20 /
// 0x006C22F0, docs/re/ui.md "Fonts"), so callers pass `pixelsPerUnit * effectiveScale(region)` here
// and to FontMeasure::measure/layout. T-0478.
[[nodiscard]] int fontPixelSize(const FontSpec& spec, float pixelsPerUnit);

// Measures text the way the client's font engine does: in whole pixels of a font rasterised at the
// height in pixels, then back in UI units. Faces are read once through `reader` and kept.
class FontMeasure {
public:
    using FileReader = std::function<std::optional<std::string>(std::string_view path)>;

    explicit FontMeasure(FileReader reader);
    ~FontMeasure();
    FontMeasure(const FontMeasure&) = delete;
    FontMeasure& operator=(const FontMeasure&) = delete;
    FontMeasure(FontMeasure&&) = delete;
    FontMeasure& operator=(FontMeasure&&) = delete;

    // The size of `text` (UTF-8, with the client's |c |r |n codes) in the caller's UI units, for a
    // screen of `pixelsPerUnit` effective pixels per unit (screen pixels per unit times the region's
    // effective scale), wrapped at spaces to `wrapWidth` UI units when that is above 0. Nullopt when
    // the font cannot be read; an empty text is 0 x 0. T-0478.
    [[nodiscard]] std::optional<std::pair<float, float>> measure(const FontSpec& spec, std::string_view text,
                                                                 float pixelsPerUnit, float wrapWidth = 0.0f);
    // Where an edit box's caret or selection edge stands before byte `at` of one line of `text`, in the caller's
    // UI units: the pen position of the glyph that starts there (not the prefix's measured width, which ends at
    // the last glyph's bitmap: "hello w" is 43.52 wide but 'o' starts at 42.88 at 1200 lines, both clients), the
    // line's width at its end, 0 at its start. Nullopt when the font cannot be read. T-0395.
    [[nodiscard]] std::optional<float> caretX(const FontSpec& spec, std::string_view text, std::size_t at,
                                              float pixelsPerUnit);
    // The same, glyph by glyph (into `out`, reused); false when the font cannot be read.
    bool layout(const FontSpec& spec, std::string_view text, float pixelsPerUnit, float wrapWidth, TextLayout& out);

private:
    struct Face;
    Face* face(std::string_view file);
    static int lineWidth(Face& f, const FontSpec& spec, int px, float pixelsPerUnit, std::span<const char32_t> line,
                         std::span<const std::uint32_t> colors, std::vector<TextLayout::Glyph>* placed = nullptr,
                         std::span<const std::size_t> bytes = {});

    FileReader m_reader;
    // By file (any case), null: unreadable.
    std::unordered_map<std::string, std::unique_ptr<Face>, core::CaseInsensitiveHash, core::CaseInsensitiveEqual>
        m_faces;
    // layout()'s scratch, kept so that laying a text out again allocates nothing.
    std::vector<TextPiece> m_pieces;
    std::vector<char32_t> m_line;
    std::vector<std::uint32_t> m_lineColors; // each laid-out glyph's |c colour, parallel to m_line
    std::vector<std::size_t> m_lineBytes;    // each laid-out glyph's byte offset, parallel to m_line
    std::vector<char32_t> m_candidate;
    TextLayout m_measured; // measure()'s
};

// Resolves the client's numeric escapes at text-set time (orig: Text_ResolveNumericEscapes
// 0x00482110 and Text_ResolvePluralForm 0x00481FC0): the |4 singular/plural choice is written into
// the stored string, which is what GetText answers. Other codes are copied unchanged.
[[nodiscard]] std::string resolvePluralText(std::string_view text);

// The client's scanner reads one display-text unit at a time (orig: Text_Utf8EscapeScanner 0x006BD5A0):
// kind 0 is an ordinary UTF-8 character, 1 `|cAARRGGBB`, 2 `|r`, 3 a line break (`\n`, `\r`, `\r\n`, `|n`),
// 4 `||`, 5 `|H...|h`, 6 `|h`, 7 `|T...|t` and 8 `|t`. `length` is the bytes that unit consumes. T-0504.
struct TextUnit {
    std::uint8_t kind = 0;
    std::size_t length = 1;
};
[[nodiscard]] TextUnit textUnit(std::string_view text, std::size_t at);

// Splits `text` into glyphs and line breaks, applying |cAARRGGBB and |r to each piece's colour and
// dropping link (|H...|h, |h) codes; "||" is a literal bar and "|n" or "\n" a new line. "|4a:b;" keeps
// a or b by the number before it, as the client does (enUS: singular only at 1). Invalid UTF-8 bytes
// are skipped. The client reads the colour's alpha byte but forces it to 0xFF (FUN_006BD5A0), so only
// the RRGGBB is kept here. T-0502.
void splitText(std::string_view text, std::vector<TextPiece>& out);

// The three quads a glyph is drawn with, in the client's order: the shadow at its offset, the outline, the glyph.
enum class GlyphPass : std::uint8_t { Shadow, Outline, Glyph };

// The tint Draw2d gets for one laid-out glyph in `pass`: for the glyph its |c colour in `color` (0xFFFFFFFF:
// the font's own), with `base` supplying the alpha the FontString's colour and region alpha leave (T-0502).
// The shadow and outline keep `base` whatever the |c colour: the client writes every shadow vertex with the
// string's shadow colour (orig: 0x006C4440) and its outline is black in the glyph texture (T-0649).
[[nodiscard]] glm::vec4 glyphTint(std::uint32_t color, glm::vec4 base, GlyphPass pass);

// SetAlphaGradient's glyphs: splitText's glyphs of `text`, spaces included, line breaks and colour and link codes
// not (measured on the original: "Hello world" has 11, "x\ny" and "|cffff0000ab|r" 2). Split into `pieces` (reused).
[[nodiscard]] int gradientGlyphCount(std::string_view text, std::vector<TextPiece>& pieces);

// The alpha byte SetAlphaGradient leaves on glyph `index` (counted as gradientGlyphCount counts) of a text whose
// colour has the alpha byte `alpha` (orig: 0x006C78F0): whole before `start`; from it, each glyph's left edge and
// right edge each a step of alpha / length (rounded) fainter than the edge before, down to 0; past start + length,
// 0. A length of 0 leaves every glyph whole. The client sets the two edges' vertices apart; this is their mean,
// as one glyph is drawn with one colour.
[[nodiscard]] int textAlphaGradient(int index, int start, int length, int alpha);

} // namespace ow::ui
