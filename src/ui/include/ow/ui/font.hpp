#pragma once

// The client's fonts: what a <Font> object or a FontString asks for (file, height, outline, ...), and
// the text measurement of its font engine, which a FontString's size comes from (GxuFont; orig:
// FUN_006C1430, FUN_006C8CC0; docs/re/ui.md "Fonts").

#include <glm/vec4.hpp>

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
    glm::vec4 color{1.0f};                     // <Color>, SetTextColor
    glm::vec4 shadowColor{0.0f, 0.0f, 0.0f, 1.0f}; // <Shadow><Color>, SetShadowColor
};

// "NORMAL", "THICK", anything else (none), case-insensitive, as outline= and SetFont's flags read it.
[[nodiscard]] FontOutline parseOutline(std::string_view flags);
// SetFont's flags back: "OUTLINE", "THICKOUTLINE", "MONOCHROME", comma separated, or "".
[[nodiscard]] std::string outlineFlags(const FontSpec& spec);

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

    // The size of `text` (UTF-8, with the client's |c |r |n codes) in UI units, for a screen of
    // `pixelsPerUnit` pixels per UI unit (its pixel height / its UI height), wrapped at spaces to
    // `wrapWidth` UI units when that is above 0. Nullopt when the font cannot be read; an empty text
    // is 0 x 0.
    [[nodiscard]] std::optional<std::pair<float, float>> measure(const FontSpec& spec, std::string_view text,
                                                                 float pixelsPerUnit, float wrapWidth = 0.0f);

private:
    struct Face;
    Face* face(const std::string& file);
    static int lineWidth(Face& f, const FontSpec& spec, int px, float pixelsPerUnit, std::span<const char32_t> line);

    FileReader m_reader;
    std::unordered_map<std::string, std::unique_ptr<Face>> m_faces; // by file, null: unreadable
};

// The client's escape codes in display text (orig: FUN_006BD5A0): what a measurement sees of it.
struct TextPiece {
    enum class Kind : std::uint8_t { Glyph, Newline };
    Kind kind;
    char32_t codepoint; // a Glyph's
};
// Splits `text` into glyphs and line breaks, dropping colour (|cAARRGGBB, |r) and link (|H...|h, |h)
// codes; "||" is a literal bar and "|n" or "\n" a new line. Invalid UTF-8 bytes are skipped.
void splitText(std::string_view text, std::vector<TextPiece>& out);

} // namespace ow::ui
