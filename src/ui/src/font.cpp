#include "ow/ui/font.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/core/utf8.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <algorithm>
#include <cmath>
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
};
EscapeCode escapeCode(std::string_view text, std::size_t at) {
    const char code = core::toLowerAscii(text[at + 1]);
    if (code == 'c') { // |cAARRGGBB
        return {.length = std::min<std::size_t>(10, text.size() - at), .replacement = {}, .piece = std::nullopt};
    }
    if (text[at + 1] == 'H') { // |H<link>|h opens a link: skip to its |h
        const auto end = text.find("|h", at + 2);
        return {.length = end == std::string_view::npos ? 2 : end + 2 - at, .replacement = {}, .piece = std::nullopt};
    }
    if (code == 'r' || code == 'h') { // |r ends a colour, |h closes a link's text
        return {.length = 2, .replacement = {}, .piece = std::nullopt};
    }
    if (code == 'n') {
        return {.length = 2, .replacement = {}, .piece = TextPiece{.kind = TextPiece::Kind::Newline, .codepoint = 0}};
    }
    if (code == '4' && (at + 2 == text.size() || text[at + 2] < '0' || text[at + 2] > '9')) {
        const PluralForm form = pluralForm(text, at);
        return {.length = form.length, .replacement = form.text, .piece = std::nullopt};
    }
    if (code == '|') { // a literal bar
        return {
            .length = 2,
            .replacement = {},
            .piece = TextPiece{.kind = TextPiece::Kind::Glyph, .codepoint = char32_t{'|'}},
        };
    }
    return {};
}

} // namespace

void splitText(std::string_view text, std::vector<TextPiece>& out) {
    out.clear();
    // A plural escape is replaced by its form, which is split like the rest of the text. The rest of
    // the original text waits on `pending` (no allocation until a |4 is actually seen).
    struct Span {
        std::string_view text;
        std::size_t at = 0;
    };
    std::vector<Span> pending;
    Span current{.text = text};
    while (true) {
        if (current.at >= current.text.size()) {
            if (pending.empty()) {
                break;
            }
            current = pending.back();
            pending.pop_back();
            continue;
        }
        const std::size_t at = current.at;
        if (current.text[at] == '\n') {
            out.push_back({.kind = TextPiece::Kind::Newline, .codepoint = 0});
            ++current.at;
            continue;
        }
        if (current.text[at] == '|' && at + 1 < current.text.size()) {
            if (const EscapeCode code = escapeCode(current.text, at); code.length > 0) {
                if (!code.replacement.empty()) {
                    pending.push_back({.text = current.text, .at = at + code.length});
                    current = {.text = code.replacement};
                } else if (code.piece) {
                    out.push_back(*code.piece);
                    current.at = at + code.length;
                } else {
                    current.at = at + code.length;
                }
                continue;
            }
        }
        const auto cp = core::decodeUtf8(current.text, at);
        if (cp.value != core::kReplacementCharacter) {
            out.push_back({.kind = TextPiece::Kind::Glyph, .codepoint = cp.value});
        }
        current.at = at + std::max<std::size_t>(cp.length, 1);
    }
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
                           std::vector<TextLayout::Glyph>* placed) {
    const int outline = outlineStart(spec.outline);
    const int thick = spec.outline == FontOutline::Thick ? 1 : 0;
    const int shadow = spec.shadowX > 0.0f ? static_cast<int>(std::lround(spec.shadowX * pixelsPerUnit)) : 0;
    int pen = 0;
    std::optional<GlyphMetrics> last;
    char32_t lastCode = 0;
    for (const char32_t c : line) {
        const auto g = f.glyph(px, c);
        if (!g) {
            continue;
        }
        pen += last ? last->advance + thick + f.kern(px, lastCode, c) : shadow + outline;
        if (placed != nullptr) {
            placed->push_back({.codepoint = c, .x = pen});
        }
        last = g;
        lastCode = c;
    }
    return last ? pen + last->bearing + last->width + outline : 0;
}

namespace {

// A word onto a line, after a space when the line has something on it already.
void appendWord(std::vector<char32_t>& line, std::span<const TextPiece> word) {
    if (!line.empty()) {
        line.push_back(char32_t{' '});
    }
    for (const auto& piece : word) {
        line.push_back(piece.codepoint);
    }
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

bool FontMeasure::layout(const FontSpec& spec, std::string_view text, float pixelsPerUnit, float wrapWidth,
                         TextLayout& out) {
    out.glyphs.clear();
    out.lines.clear();
    out.height = 0;
    if (spec.file.empty() || !(spec.height > 0.0f) || !(pixelsPerUnit > 0.0f)) {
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
    const int limit = wrapWidth > 0.0f ? static_cast<int>(wrapWidth * pixelsPerUnit) : 0;
    std::vector<char32_t>& line = m_line;
    std::vector<char32_t>& candidate = m_candidate;
    line.clear();
    const auto finish = [&] {
        TextLayout::Line done{.first = out.glyphs.size()};
        done.width = lineWidth(*f, spec, px, pixelsPerUnit, line, &out.glyphs);
        done.count = out.glyphs.size() - done.first;
        out.lines.push_back(done);
        line.clear();
    };
    const auto isWordGlyph = [&](std::size_t k) {
        return pieces[k].kind == TextPiece::Kind::Glyph && pieces[k].codepoint != char32_t{' '};
    };
    std::size_t at = 0;
    while (at <= pieces.size()) {
        std::size_t end = at; // the next word: up to a space, a line break or the end
        while (end < pieces.size() && isWordGlyph(end)) {
            ++end;
        }
        const std::span word(pieces.begin() + static_cast<std::ptrdiff_t>(at),
                             pieces.begin() + static_cast<std::ptrdiff_t>(end));
        candidate = line;
        appendWord(candidate, word);
        if (limit > 0 && !line.empty() && lineWidth(*f, spec, px, pixelsPerUnit, candidate) > limit) {
            finish();
            appendWord(line, word);
        } else {
            line = candidate;
        }
        if (end >= pieces.size()) {
            break;
        }
        if (pieces[end].kind == TextPiece::Kind::Newline) {
            finish();
        }
        at = end + 1;
    }
    finish();
    const auto lines = static_cast<int>(out.lines.size());
    out.height = (lines * px) + ((lines - 1) * (out.lineStep - px));
    return true;
}

} // namespace ow::ui
