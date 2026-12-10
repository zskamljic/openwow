#include "ow/ui/font.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/core/utf8.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>

namespace ow::ui {

FontOutline parseOutline(std::string_view flags) {
    if (core::iequals(flags, "NORMAL")) {
        return FontOutline::Normal;
    }
    if (core::iequals(flags, "THICK")) {
        return FontOutline::Thick;
    }
    return FontOutline::None;
}

std::string outlineFlags(const FontSpec& spec) {
    std::string flags;
    if (spec.outline == FontOutline::Normal) {
        flags = "OUTLINE";
    } else if (spec.outline == FontOutline::Thick) {
        flags = "THICKOUTLINE";
    }
    if (spec.monochrome) {
        flags += flags.empty() ? "MONOCHROME" : ", MONOCHROME";
    }
    return flags;
}

namespace {

// The number before a |4 escape and the form it selects (orig: Text_ResolvePluralForms 0x00481FC0,
// plural form 0x00817D10; docs/re/ui.md "Fonts"). The client keeps the last run of ASCII digits it
// saw, without a sign, and enUS (locale 0) uses the singular only for 1. The chosen form is copied
// until ':' or ';', with its leading spaces dropped, and the escape ends at ';' (or the end).
struct PluralForm {
    std::string_view text;
    std::size_t length = 0; // from the '|' through the ';'
};
PluralForm pluralForm(std::string_view text, std::size_t at) {
    unsigned int count = 0; // the client's 32-bit accumulator wraps; avoid signed overflow here
    bool inDigits = false;
    for (std::size_t i = 0; i < at; ++i) {
        if (text[i] >= '0' && text[i] <= '9') {
            count = inDigits ? (count * 10u) + static_cast<unsigned int>(text[i] - '0')
                             : static_cast<unsigned int>(text[i] - '0');
            inDigits = true;
        } else {
            inDigits = false;
        }
    }
    const int wanted = count == 1 ? 0 : 1;
    std::size_t cursor = at + 2; // after "|4"
    for (int form = 0; form < wanted; ++form) {
        while (cursor < text.size() && text[cursor] != ':' && text[cursor] != ';') {
            ++cursor;
        }
        if (cursor == text.size() || text[cursor] == ';') {
            break; // no further form: the client copies from here
        }
        ++cursor;
    }
    while (cursor < text.size() && text[cursor] == ' ') {
        ++cursor;
    }
    const std::size_t first = cursor;
    while (cursor < text.size() && text[cursor] != ':' && text[cursor] != ';') {
        ++cursor;
    }
    const std::string_view chosen = text.substr(first, cursor - first);
    while (cursor < text.size() && text[cursor] != ';') {
        ++cursor;
    }
    return {.text = chosen, .length = (cursor < text.size() ? cursor + 1 : cursor) - at};
}

// The client's escape code at text[at] (a '|' with something after it): how many bytes it takes and
// what it shows, if anything (orig: FUN_006BD5A0; the |4 pass is 0x00481FC0). Zero bytes: not a code,
// the bar is a glyph. A replacement is text to split again, for a plural form.
struct EscapeCode {
    std::size_t length = 0;
    std::string_view replacement;
    std::optional<TextPiece> piece;
    std::optional<std::uint32_t> color; // a |c code's RRGGBB, or 0xFFFFFFFF for |r
    std::uint8_t kind = 0;              // Text_Utf8EscapeScanner's code (TextUnit::kind)
};
int hexDigit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}
EscapeCode escapeCode(std::string_view text, std::size_t at) {
    const char code = core::toLowerAscii(text[at + 1]);
    if (code == 'c') { // |cAARRGGBB: the client needs all eight digits and forces the alpha to FF
        if (text.size() - at < 10) {
            return {};
        }
        std::uint32_t argb = 0;
        for (std::size_t i = at + 2; i < at + 10; ++i) {
            const int digit = hexDigit(text[i]);
            if (digit < 0) {
                return {};
            }
            argb = (argb << 4) | static_cast<std::uint32_t>(digit);
        }
        return {.length = 10, .replacement = {}, .piece = std::nullopt, .color = argb & 0xFFFFFFu, .kind = 1};
    }
    if (text[at + 1] == 'H') { // |H<link>|h opens a link: skip to its |h
        const auto end = text.find("|h", at + 2);
        return {
            .length = end == std::string_view::npos ? 2 : end + 2 - at,
            .replacement = {},
            .piece = std::nullopt,
            .color = std::nullopt,
            .kind = 5,
        };
    }
    if (code == 'r') { // |r ends a colour
        return {.length = 2, .replacement = {}, .piece = std::nullopt, .color = 0xFFFFFFFFu, .kind = 2};
    }
    if (code == 'h') { // |h closes a link's text, leaving the colour alone
        return {.length = 2, .replacement = {}, .piece = std::nullopt, .color = std::nullopt, .kind = 6};
    }
    if (text[at + 1] == 'T') { // |T<file>|t is an inline texture, like a link's |H: the client skips it
        const auto end = text.find("|t", at + 2);
        return {
            .length = end == std::string_view::npos ? 2 : end + 2 - at,
            .replacement = {},
            .piece = std::nullopt,
            .color = std::nullopt,
            .kind = 7,
        };
    }
    if (code == 't') {
        return {.length = 2, .replacement = {}, .piece = std::nullopt, .color = std::nullopt, .kind = 8};
    }
    if (code == 'n') {
        return {
            .length = 2,
            .replacement = {},
            .piece = TextPiece{.kind = TextPiece::Kind::Newline, .codepoint = 0, .color = 0xFFFFFFFFu},
            .color = std::nullopt,
            .kind = 3,
        };
    }
    if (code == '4' && (at + 2 == text.size() || text[at + 2] < '0' || text[at + 2] > '9')) {
        const PluralForm form = pluralForm(text, at);
        return {.length = form.length, .replacement = form.text, .piece = std::nullopt, .color = std::nullopt};
    }
    if (code == '|') { // a literal bar
        return {
            .length = 2,
            .replacement = {},
            .piece = TextPiece{.kind = TextPiece::Kind::Glyph, .codepoint = char32_t{'|'}, .color = 0xFFFFFFFFu},
            .color = std::nullopt,
            .kind = 4,
        };
    }
    return {};
}

} // namespace

TextUnit textUnit(std::string_view text, std::size_t at) {
    if (at >= text.size()) {
        return {};
    }
    if (text[at] == '\n') {
        return {.kind = 3, .length = 1};
    }
    if (text[at] == '\r') {
        return {.kind = 3, .length = at + 1 < text.size() && text[at + 1] == '\n' ? 2u : 1u};
    }
    if (text[at] == '|' && at + 1 < text.size()) {
        const EscapeCode code = escapeCode(text, at);
        if (code.length > 0) {
            return {.kind = code.kind, .length = code.length};
        }
    }
    return {.kind = 0, .length = std::max<std::size_t>(core::decodeUtf8(text, at).length, 1)};
}

std::string resolvePluralText(std::string_view text) {
    // One pass over the original text, as 0x00482110: a chosen form is copied into the result but not
    // scanned again by that pass. A doubled bar is a literal bar, so a following '4' is not a code.
    std::string out;
    out.reserve(text.size());
    for (std::size_t at = 0; at < text.size();) {
        if (text[at] == '|' && at + 1 < text.size()) {
            if (text[at + 1] == '|') {
                out.append("||");
                at += 2;
                continue;
            }
            if (text[at + 1] == '4' && (at + 2 == text.size() || text[at + 2] < '0' || text[at + 2] > '9')) {
                const PluralForm form = pluralForm(text, at);
                out.append(form.text);
                at += form.length;
                continue;
            }
        }
        out.push_back(text[at]);
        ++at;
    }
    return out;
}

void splitText(std::string_view text, std::vector<TextPiece>& out) {
    out.clear();
    // A plural escape is replaced by its form, which is split like the rest of the text. The rest of
    // the original text waits on `pending` (no allocation until a |4 is actually seen).
    struct Span {
        std::string_view text;
        std::size_t at = 0;
        std::uint32_t color = 0xFFFFFFFFu; // the colour to restore once this suffix is scanned
    };
    std::vector<Span> pending;
    Span current{.text = text};
    std::uint32_t currentColor = 0xFFFFFFFFu;
    while (true) {
        if (current.at >= current.text.size()) {
            if (pending.empty()) {
                break;
            }
            current = pending.back();
            currentColor = current.color;
            pending.pop_back();
            continue;
        }
        const std::size_t at = current.at;
        if (current.text[at] == '\n') {
            out.push_back(
                {.kind = TextPiece::Kind::Newline, .codepoint = 0, .color = currentColor, .byte = current.at});
            ++current.at;
            continue;
        }
        if (current.text[at] == '|' && at + 1 < current.text.size()) {
            if (const EscapeCode code = escapeCode(current.text, at); code.length > 0) {
                if (!code.replacement.empty()) {
                    pending.push_back({.text = current.text, .at = at + code.length, .color = currentColor});
                    current = {.text = code.replacement};
                } else if (code.color) {
                    currentColor = *code.color;
                    current.at = at + code.length;
                } else if (code.piece) {
                    out.push_back({
                        .kind = code.piece->kind,
                        .codepoint = code.piece->codepoint,
                        .color = currentColor,
                        .byte = current.at,
                    });
                    current.at = at + code.length;
                } else {
                    current.at = at + code.length;
                }
                continue;
            }
        }
        const auto cp = core::decodeUtf8(current.text, at);
        if (cp.value != core::kReplacementCharacter) {
            out.push_back(
                {.kind = TextPiece::Kind::Glyph, .codepoint = cp.value, .color = currentColor, .byte = current.at});
        }
        current.at = at + std::max<std::size_t>(cp.length, 1);
    }
}

glm::vec4 glyphTint(std::uint32_t color, glm::vec4 base, GlyphPass pass) {
    if (pass != GlyphPass::Glyph || color == 0xFFFFFFFFu) {
        return base;
    }
    // FUN_006BD5A0 writes 0xFFRRGGBB: the alpha byte is read but discarded (T-0502). The
    // FontString's own alpha and that of its ancestors still apply, through `base.a`.
    return {static_cast<float>((color >> 16) & 0xFFu) / 255.0f, static_cast<float>((color >> 8) & 0xFFu) / 255.0f,
            static_cast<float>(color & 0xFFu) / 255.0f, base.a};
}

int gradientGlyphCount(std::string_view text, std::vector<TextPiece>& pieces) {
    splitText(text, pieces);
    return static_cast<int>(
        std::ranges::count_if(pieces, [](const TextPiece& piece) { return piece.kind == TextPiece::Kind::Glyph; }));
}

// orig: 0x006C78F0 walks the glyphs' vertices (four a glyph): those before start * 4 get the alpha, then each odd
// vertex lowers it by a step (so a glyph's right edge is a step under its left), and from (start + length) * 4 on
// they keep what is left, 0 by then.
int textAlphaGradient(int index, int start, int length, int alpha) {
    if (length <= 0 || index < start) {
        return alpha;
    }
    const int step = static_cast<int>(std::nearbyint(static_cast<float>(alpha) / static_cast<float>(length)));
    const auto edge = [&](int steps) { return std::max(0, alpha - (steps * step)); };
    const int fromStart = index - start;
    if (fromStart >= length) {
        return edge(2 * length);
    }
    return (edge(2 * fromStart) + edge((2 * fromStart) + 1) + 1) / 2;
}

namespace {

struct LibraryDeleter {
    void operator()(FT_Library library) const { FT_Done_FreeType(library); }
};
struct FaceDeleter {
    void operator()(FT_Face face) const { FT_Done_Face(face); }
};
using LibraryHandle = std::unique_ptr<std::remove_pointer_t<FT_Library>, LibraryDeleter>;
using FaceHandle = std::unique_ptr<std::remove_pointer_t<FT_Face>, FaceDeleter>;

// What the client keeps of a glyph for measuring, in pixels (orig: FUN_006C8CC0): the advance
// rounded down plus one, the left bearing rounded up (FUN_0088CF60, the CRT's ceil), and the width
// of the bitmap it renders.
struct GlyphMetrics {
    int advance = 0;
    int bearing = 0;
    int width = 0;
};

int outlineStart(FontOutline outline) {
    switch (outline) {
    case FontOutline::Normal: return 2;
    case FontOutline::Thick: return 4;
    case FontOutline::None: break;
    }
    return 0;
}

} // namespace

struct FontMeasure::Face {
    std::vector<FT_Byte> bytes; // FreeType reads the face from here for as long as it lives
    LibraryHandle library;
    FaceHandle face;
    std::map<std::pair<int, char32_t>, GlyphMetrics> glyphs; // by (pixel height, code point)
    std::map<std::pair<char32_t, char32_t>, int> kerning;    // font units, negative only (0: none)
    int size = 0;                                            // the pixel size set on `face`

    // The client loads unhinted outlines (0x208A: NO_HINTING, NO_BITMAP, PEDANTIC, LINEAR_DESIGN), so
    // FreeType's hinting interpreter has no say; the bitmap width is the outline's box, rounded out.
    std::optional<GlyphMetrics> glyph(int px, char32_t c) {
        if (const auto it = glyphs.find({px, c}); it != glyphs.end()) {
            return it->second;
        }
        if (size != px) {
            if (FT_Set_Pixel_Sizes(face.get(), static_cast<FT_UInt>(px), 0) != 0) {
                return std::nullopt;
            }
            size = px;
        }
        const FT_UInt index = FT_Get_Char_Index(face.get(), c);
        if (index == 0 || FT_Load_Glyph(face.get(), index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0) {
            return std::nullopt;
        }
        const FT_GlyphSlotRec& slot = *face->glyph;
        GlyphMetrics m;
        m.advance = static_cast<int>(slot.metrics.horiAdvance >> 6) + 1;
        m.bearing = static_cast<int>(std::ceil(static_cast<double>(slot.metrics.horiBearingX) / 64.0));
        if (slot.outline.n_points > 0) {
            FT_BBox box;
            FT_Outline_Get_CBox(&slot.outline, &box);
            m.width = static_cast<int>(((box.xMax + 63) & ~63) - (box.xMin & ~63)) >> 6;
        } else {
            m.width = (px + 3) >> 2; // an empty glyph (a space): the client's stand-in bitmap
        }
        glyphs.emplace(std::pair{px, c}, m);
        return m;
    }

    // The pair's kerning in whole pixels: the client takes the unscaled value only when it is negative
    // (orig: FUN_006C3D40, FT_Get_Kerning mode 2), and it counts as whole pixels, rounded towards zero
    // (measured: pairs under a pixel change nothing, "10" at 23 px, -1.77 px, takes 1).
    int kern(int px, char32_t left, char32_t right) {
        if (!FT_HAS_KERNING(face.get())) {
            return 0;
        }
        auto it = kerning.find({left, right});
        if (it == kerning.end()) {
            FT_Vector k{};
            FT_Get_Kerning(face.get(), FT_Get_Char_Index(face.get(), left), FT_Get_Char_Index(face.get(), right),
                           FT_KERNING_UNSCALED, &k);
            it = kerning.emplace(std::pair{left, right}, k.x < 0 ? static_cast<int>(k.x) : 0).first;
        }
        return static_cast<int>(static_cast<double>(it->second) * px / face->units_per_EM);
    }
};

FontMeasure::FontMeasure(FileReader reader) : m_reader(std::move(reader)) {}
FontMeasure::~FontMeasure() = default;

FontMeasure::Face* FontMeasure::face(std::string_view file) {
    if (const auto it = m_faces.find(file); it != m_faces.end()) {
        return it->second.get();
    }
    std::unique_ptr<Face> loaded;
    if (auto bytes = m_reader ? m_reader(file) : std::nullopt) {
        auto f = std::make_unique<Face>();
        f->bytes.assign(bytes->begin(), bytes->end());
        FT_Library library = nullptr;
        if (FT_Init_FreeType(&library) == 0) {
            f->library.reset(library);
            FT_Face handle = nullptr;
            if (FT_New_Memory_Face(library, f->bytes.data(), static_cast<FT_Long>(f->bytes.size()), 0, &handle) == 0) {
                f->face.reset(handle);
                loaded = std::move(f);
            }
        }
    }
    if (!loaded) {
        log::warn("ui: cannot read the font {}", file);
    }
    return m_faces.emplace(std::string(file), std::move(loaded)).first->second.get();
}

// The glyph cache's height cap (orig: CGxFont_SetPixelSize 0x006C22F0, font +0x24C).
constexpr int kMaxFontPixels = 32;

int fontPixelSize(const FontSpec& spec, float pixelsPerUnit) {
    return std::min(static_cast<int>(std::lround(spec.height * pixelsPerUnit)), kMaxFontPixels);
}

// One line's width in pixels (orig: FUN_006C1430 over FUN_006C3D40 and FUN_006C09A0): the pen starts
// at the shadow's x offset when it is positive (a FontString passes its shadow, 0x00483E80 +0x10C) plus
// the outline's start (2 for NORMAL, 4 for THICK); every glyph but the last adds its advance (one more
// for THICK) and its kerning with the next; the last adds its left bearing and its bitmap, widened by
// the outline. Code points the font has no glyph for add nothing.
int FontMeasure::lineWidth(Face& f, const FontSpec& spec, int px, float pixelsPerUnit, std::span<const char32_t> line,
                           std::span<const std::uint32_t> colors, std::vector<TextLayout::Glyph>* placed,
                           std::span<const std::size_t> bytes) {
    const int outline = outlineStart(spec.outline);
    const int thick = spec.outline == FontOutline::Thick ? 1 : 0;
    const int shadow = spec.shadowX > 0.0f ? static_cast<int>(std::lround(spec.shadowX * pixelsPerUnit)) : 0;
    int pen = 0;
    std::optional<GlyphMetrics> last;
    char32_t lastCode = 0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char32_t c = line[i];
        const auto g = f.glyph(px, c);
        if (!g) {
            continue;
        }
        pen += last ? last->advance + thick + f.kern(px, lastCode, c) : shadow + outline;
        if (placed != nullptr) {
            placed->push_back({
                .codepoint = c,
                .x = pen,
                .color = i < colors.size() ? colors[i] : 0xFFFFFFFFu,
                .byte = i < bytes.size() ? bytes[i] : 0,
            });
        }
        last = g;
        lastCode = c;
    }
    return last ? pen + last->bearing + last->width + outline : 0;
}

namespace {

bool isSpace(char32_t c) { return std::iswspace(static_cast<std::wint_t>(c)) != 0; }

// Whether the client's font engine allows a line break between two adjacent glyphs (orig:
// FUN_006C02F0 @ 0x006C02F0, called per glyph by FUN_006C1D40 @ 0x006C1D40 while it lays a line
// out; EDI holds the preceding glyph, EAX the one being read). That predicate admits breaks before
// whitespace, after '-', ';' and '/', before a bar escape, and at the CJK boundaries; it rejects
// them after opening and before closing punctuation (tables at 0x006C0588/0x006C0590,
// 0x006C05CC/0x006C05D4 and 0x006C067C/0x006C0684). In particular '.' and ':' are not breaks.
// The EULA URL's apparent dot wrapping (T-0244) comes from line-state and width effects, not from
// the predicate: all nine one-punctuation variants agree with the original with '.' excluded.
// docs/re/ui.md "Fonts" (T-0303).
bool canBreakBetween(char32_t prev, char32_t next) {
    if (prev == 0) {
        return false;
    }
    if (prev == U'-' || prev == U';' || prev == U'/') {
        return true;
    }
    if (next == U'|' || next == static_cast<char32_t>(0xFFFFFFFFu)) {
        return true;
    }
    if (isSpace(prev)) {
        return false;
    }
    if (isSpace(next)) {
        return true;
    }
    switch (prev) {
    case U'$':
    case U'(':
    case U'[':
    case U'\\':
    case U'{':
    case 0x2018:
    case 0x201C:
    case 0x2035:
    case 0x3008:
    case 0x300A:
    case 0x300C:
    case 0x300E:
    case 0x3010:
    case 0x3014:
    case 0xFE59:
    case 0xFE5B:
    case 0xFE5D:
    case 0xFF04:
    case 0xFF08:
    case 0xFF3B:
    case 0xFF5B:
    case 0xFFE1:
    case 0xFFE5:
    case 0xFFE6: return false;
    default: break;
    }
    switch (next) {
    case U'!':
    case U'%':
    case U')':
    case U',':
    case U'.':
    case U':':
    case U';':
    case U'?':
    case U']':
    case U'}':
    case 0x00B0:
    case 0x00B7:
    case 0x2013:
    case 0x2014:
    case 0x2019:
    case 0x201D:
    case 0x2022:
    case 0x2026:
    case 0x2027:
    case 0x2032:
    case 0x2033:
    case 0x2103:
    case 0x3009:
    case 0x300B:
    case 0x300D:
    case 0x300F:
    case 0x3011:
    case 0x3015:
    case 0x301E:
    case 0x30FC:
    case 0xFE30:
    case 0xFE50:
    case 0xFE51:
    case 0xFE52:
    case 0xFE54:
    case 0xFE55:
    case 0xFE56:
    case 0xFE57:
    case 0xFE5A:
    case 0xFE5C:
    case 0xFE5E:
    case 0xFF01:
    case 0xFF05:
    case 0xFF09:
    case 0xFF0C:
    case 0xFF0E:
    case 0xFF1A:
    case 0xFF1B:
    case 0xFF1F:
    case 0xFF3D:
    case 0xFF5D:
    case 0xFF70:
    case 0xFF9E:
    case 0xFF9F:
    case 0xFFE0: return false;
    default: break;
    }
    if (prev == 0x3002 || prev == 0xFF0C) {
        return true;
    }
    return (next >= 0x1100 && next <= 0x11FF) || (next >= 0x3000 && next <= 0xD7AF) ||
           (next >= 0xF900 && next <= 0xFAFF) || (next >= 0xFF00 && next <= 0xFF9F);
}

} // namespace

// The text's lines: its own line breaks, and with a width to keep to, breaks at the spaces before the
// words that would not fit (the space itself goes); a word wider than the width stays whole on a line
// of its own. The height in pixels is the font height on this screen times the region's effective
// scale, rounded (FUN_006C0B20) and at most 32 (FUN_006C22F0: the original measures GlueFontNormalHuge,
// 22 UI units = 34 pixels at 1200 lines, at 32); lines are that far apart plus the spacing, rounded up
// (measured: spacing 1.5 is 3 pixels at 1200 lines, 2 is 4). The widest line is the width. T-0478.
std::optional<std::pair<float, float>> FontMeasure::measure(const FontSpec& spec, std::string_view text,
                                                            float pixelsPerUnit, float wrapWidth) {
    TextLayout& laid = m_measured;
    if (!layout(spec, text, pixelsPerUnit, wrapWidth, laid)) {
        return std::nullopt;
    }
    int widest = 0;
    for (const auto& line : laid.lines) {
        widest = std::max(widest, line.width);
    }
    return std::pair{static_cast<float>(widest) / pixelsPerUnit, static_cast<float>(laid.height) / pixelsPerUnit};
}

std::optional<float> FontMeasure::caretX(const FontSpec& spec, std::string_view text, std::size_t at,
                                         float pixelsPerUnit) {
    if (at == 0 || text.empty()) {
        return 0.0f;
    }
    TextLayout& laid = m_measured;
    if (!layout(spec, text.substr(0, std::min(at, text.size())), pixelsPerUnit, 0.0f, laid)) {
        return std::nullopt;
    }
    const std::size_t before = laid.glyphs.size();
    const float prefixWidth = laid.lines.empty() ? 0.0f : static_cast<float>(laid.lines.back().width) / pixelsPerUnit;
    if (at >= text.size()) {
        return prefixWidth;
    }
    if (!layout(spec, text, pixelsPerUnit, 0.0f, laid)) {
        return std::nullopt;
    }
    return before < laid.glyphs.size() ? static_cast<float>(laid.glyphs[before].x) / pixelsPerUnit : prefixWidth;
}

namespace {

// One pass of FUN_006C1D40's glyph loop: it returns the first glyph past the line, the remembered
// break offset (glyphs kept before it) and whether the cap was reached.
struct LineScan {
    std::size_t end;
    std::size_t remembered;
    bool overflow;
};

template <typename WidthFn>
LineScan scanLine(const std::vector<TextPiece>& pieces, std::size_t at, int limit, bool& breakFlag, bool wordOnly,
                  std::vector<char32_t>& line, std::vector<std::uint32_t>& colors, std::vector<std::size_t>& bytes,
                  std::vector<char32_t>& candidate, WidthFn width) {
    std::size_t remembered = 0;
    std::size_t i = at;
    char32_t prev = 0;
    while (i < pieces.size() && pieces[i].kind != TextPiece::Kind::Newline) {
        const char32_t c = pieces[i].codepoint;
        if (canBreakBetween(prev, c)) {
            if (breakFlag || remembered != 0) {
                remembered = line.size(); // the break is just before c
            }
            breakFlag = true;
        }
        candidate.assign(line.begin(), line.end());
        candidate.push_back(c);
        const bool tooWide = limit > 0 && width(candidate) > limit;
        if (tooWide && !line.empty() && (!wordOnly || remembered != 0)) {
            return {.end = i, .remembered = remembered, .overflow = true};
        }
        // A single glyph wider than the line cannot be split; keep it and let the next one wrap.
        line.push_back(c);
        colors.push_back(pieces[i].color);
        bytes.push_back(pieces[i].byte);
        prev = c;
        ++i;
    }
    return {.end = i, .remembered = remembered, .overflow = false};
}

bool canLayout(const FontSpec& spec, float pixelsPerUnit) {
    return !spec.file.empty() && spec.height > 0.0f && pixelsPerUnit > 0.0f;
}

template <typename Finish>
std::size_t finishLine(const std::vector<TextPiece>& pieces, std::size_t start, std::size_t end, Finish finish) {
    finish(start, end);
    if (end < pieces.size() && pieces[end].kind == TextPiece::Kind::Newline) {
        ++end;
        if (end == pieces.size()) {
            finish(end, end); // a trailing line break leaves an empty line, as before
        }
    }
    return end;
}

} // namespace

bool FontMeasure::layout(const FontSpec& spec, std::string_view text, float pixelsPerUnit, float wrapWidth,
                         TextLayout& out) {
    out.glyphs.clear();
    out.lines.clear();
    out.height = 0;
    if (!canLayout(spec, pixelsPerUnit)) {
        return false;
    }
    Face* f = face(spec.file);
    const int px = fontPixelSize(spec, pixelsPerUnit);
    if (f == nullptr || px <= 0) {
        return false;
    }
    out.px = px;
    out.lineStep = px + static_cast<int>(std::ceil(spec.spacing * pixelsPerUnit));
    std::vector<TextPiece>& pieces = m_pieces;
    splitText(text, pieces);
    if (pieces.empty()) {
        return true;
    }
    // The client rounds its cap in pixel space before converting back to UI units (FUN_0088CF60 at
    // 0x006C205A); one extra UI unit reproduces every EULA variant at 530 units.
    const int limit = wrapWidth > 0.0f ? static_cast<int>((wrapWidth + 1.0f) * pixelsPerUnit) : 0;
    std::vector<char32_t>& line = m_line;
    std::vector<std::uint32_t>& colors = m_lineColors;
    std::vector<std::size_t>& bytes = m_lineBytes;
    line.clear();
    colors.clear();
    bytes.clear();
    // `start`/`end` are piece indices: the line owns [start, end), so a caret at pieces[end].byte
    // draws on the next line (or at the newline's own byte, just after this line's last glyph).
    const auto finish = [&](std::size_t start, std::size_t end) {
        TextLayout::Line done{.first = out.glyphs.size()};
        done.width = lineWidth(*f, spec, px, pixelsPerUnit, line, colors, &out.glyphs, bytes);
        done.count = out.glyphs.size() - done.first;
        done.firstByte = start < pieces.size() ? pieces[start].byte : text.size();
        done.endByte = end < pieces.size() ? pieces[end].byte : text.size();
        if (done.endByte <= done.firstByte && end == pieces.size() && done.count > 0) {
            done.endByte = text.size();
        }
        out.lines.push_back(done);
        line.clear();
        colors.clear();
        bytes.clear();
    };
    // The client scans a line glyph by glyph and remembers the last legal break before it fills
    // (orig: FUN_006C1D40 @ 0x006C1D40). A break is an offset in the piece stream; the byte flag
    // passed to that function is persistent across lines (0x006C7B10 sets it once before its line
    // loop). The predicate FUN_006C02F0 admits breaks before whitespace and after '-', ';' and
    // '/', but never after '.'. docs/re/ui.md "Fonts" (T-0303).
    bool breakFlag = true;
    // A FontString with <Size x="1"/> and LEFT/RIGHT anchors reports a width of one unit but lays
    // out using its anchor width (T-0114). Keep the old word-only fallback for that degenerate
    // script measurement: there is no real pixel cap to hard-split inside a word.
    const bool wordOnly = wrapWidth <= 1.0f;
    std::size_t at = 0;
    while (at < pieces.size()) {
        if (pieces[at].kind == TextPiece::Kind::Newline) {
            finish(at, at);
            ++at;
            continue;
        }
        line.clear();
        colors.clear();
        bytes.clear();
        const auto width = [&](const std::vector<char32_t>& value) {
            return lineWidth(*f, spec, px, pixelsPerUnit, value, {}, nullptr);
        };
        const LineScan scan = scanLine(pieces, at, limit, breakFlag, wordOnly, line, colors, bytes, m_candidate, width);
        if (!scan.overflow) {
            at = finishLine(pieces, at, scan.end, finish);
            continue;
        }
        std::size_t end = scan.end;
        if (scan.remembered != 0) {
            line.resize(scan.remembered);
            colors.resize(scan.remembered);
            bytes.resize(scan.remembered);
            end = at + scan.remembered;
        }
        finish(at, end);
        at = end;
        while (at < pieces.size() && pieces[at].kind == TextPiece::Kind::Glyph && isSpace(pieces[at].codepoint)) {
            ++at; // the client skips whitespace at the start of the next line
        }
        if (scan.remembered == 0) {
            breakFlag = false; // a hard split (flags bit 6 is clear for a FontString)
        }
    }
    const auto lines = static_cast<int>(out.lines.size());
    out.height = (lines * px) + ((lines - 1) * (out.lineStep - px));
    return true;
}

} // namespace ow::ui
