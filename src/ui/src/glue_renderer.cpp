/// @file glue_renderer.cpp
#include "ow/ui/glue_renderer.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/core/utf8.hpp"
#include "ow/ui/layout.hpp"
#include "ow/ui/widget.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>

namespace ow::ui {

namespace {

// A FontString's font height is multiplied by its effective scale (region +0x7C, which
// Script_GetEffectiveScale 0x0049F790 reads) before the GX font is made (orig: CSimpleFontString_SetFont
// @ 0x00483750 (docs/re/ui.md), then 0x004BE9C0 -> 0x006C0B20). At glue scale 1 this is the existing
// pixelsPerUnit. Keep a bad scale from dividing by zero; the client's SetScale refuses 0 (T-0478).
float fontScale(const Region& region) {
    const float scale = effectiveScale(region);
    return scale > 0.0f ? scale : 1.0f;
}

// A line's left edge in its rectangle by justifyH (CENTER when it is neither LEFT nor RIGHT).
float lineLeft(const FontSpec& spec, const Rect& r, int width) {
    if (core::iequals(spec.justifyH, "LEFT")) {
        return r.x;
    }
    if (core::iequals(spec.justifyH, "RIGHT")) {
        return r.x + r.w - static_cast<float>(width);
    }
    return r.x + std::floor((r.w - static_cast<float>(width)) * 0.5f);
}

// One pixel of outline for NORMAL, two for THICK.
int outlinePixels(FontOutline outline) {
    switch (outline) {
    case FontOutline::Normal: return 1;
    case FontOutline::Thick: return 2;
    case FontOutline::None: break;
    }
    return 0;
}

// A pixel rectangle cut to another; a zero or negative extent means nothing is left.
Rect cutRect(const Rect& r, const Rect& clip) {
    const float x = std::max(r.x, clip.x);
    const float y = std::max(r.y, clip.y);
    return {
        .x = x,
        .y = y,
        .w = std::min(r.x + r.w, clip.x + clip.w) - x,
        .h = std::min(r.y + r.h, clip.y + clip.h) - y,
    };
}

// The region's texture coordinates in Draw2d's corner order: UL, UR, LR, LL. Region::texCoord is
// stored UL, LL, UR, LR (the client's SetTexCoord argument order, docs/re/ui.md).
std::array<glm::vec2, 4> regionUv(const Region& region) {
    const auto& tc = region.texCoord;
    return {glm::vec2{tc[0], tc[1]}, glm::vec2{tc[4], tc[5]}, glm::vec2{tc[6], tc[7]}, glm::vec2{tc[2], tc[3]}};
}

struct ClippedTexture {
    Rect rect;
    std::array<glm::vec2, 4> uv;
};

// The overlap of two clips, as an empty rect when they do not overlap.
Rect overlap(const Rect& a, const Rect& b) {
    const Rect cut = cutRect(a, b);
    return cut.w > 0.0f && cut.h > 0.0f ? cut : Rect{};
}

// Cuts a textured quad to a scissor rectangle without moving the texture under it: the uv of the
// visible corners is interpolated from the original quad, as the client's scissor keeps the pixels
// the shader would have written. Null when nothing is left.
std::optional<ClippedTexture> cutTextured(const Rect& r, const Rect& clip, const std::array<glm::vec2, 4>& uv) {
    if (r.w <= 0.0f || r.h <= 0.0f) {
        return std::nullopt;
    }
    const Rect cut = cutRect(r, clip);
    if (cut.w <= 0.0f || cut.h <= 0.0f) {
        return std::nullopt;
    }
    const float u0 = (cut.x - r.x) / r.w;
    const float u1 = (cut.x + cut.w - r.x) / r.w;
    const float v0 = (cut.y - r.y) / r.h;
    const float v1 = (cut.y + cut.h - r.y) / r.h;
    const auto at = [&](float u, float v) { return glm::mix(glm::mix(uv[0], uv[1], u), glm::mix(uv[3], uv[2], u), v); };
    return ClippedTexture{.rect = cut, .uv = {at(u0, v0), at(u1, v0), at(u1, v1), at(u0, v1)}};
}

} // namespace

// The top of the text block in its rectangle by justifyV (MIDDLE when it is neither TOP nor BOTTOM).
float GlueRenderer::blockTop(const FontSpec& spec, const Rect& r, int height) {
    if (core::iequals(spec.justifyV, "TOP")) {
        return r.y;
    }
    if (core::iequals(spec.justifyV, "BOTTOM")) {
        return r.y + r.h - static_cast<float>(height);
    }
    // The client's middle justification snaps to the nearest pixel (the title box is 16.875 px tall for
    // a 17 px line: the text sits on r.y, not r.y-1 as a floor would give). T-0501.
    return r.y + std::round((r.h - static_cast<float>(height)) * 0.5f);
}

// The glyph baseline inside one line. FUN_006C6CD0 adds GxuFont_HeightToPixels (plus 2 for a shadow,
// 4 for an outline, from CGxFont_SetPixelSize's +0x178) to the pen; the login screen's outlined fonts
// fit the original at 0.85*px because our atlas already bakes the outline's top padding, while a
// plain CharacterFrame font needs the full height less the shadow pixel (T-0501).
int GlueRenderer::textBaseline(int px, FontOutline outline) {
    if (outline != FontOutline::None) {
        return static_cast<int>(std::lround(0.85f * static_cast<float>(px)));
    }
    return px - 1;
}

std::expected<void, std::string> GlueRenderer::clearFonts() {
    m_texts.clear(); // their Font pointers are into m_rasterised
    m_rasterised.clear();
    return m_draw->clearFonts();
}

std::expected<void, std::string> GlueRenderer::prepareFonts(const FrameRegistry& registry, float pixelsPerUnit) {
    std::set<std::tuple<std::string, int, int>> wanted; // file, pixel size, outline pixels
    const auto want = [&](const FontSpec& spec, float scale) {
        if (!spec.file.empty() && spec.height > 0.0f) {
            const int px = fontPixelSize(spec, pixelsPerUnit * scale);
            wanted.emplace(spec.file, px, 0);
            if (const int outline = outlinePixels(spec.outline); outline > 0) {
                wanted.emplace(spec.file, px, outline);
            }
        }
    };
    for (const auto& frame : registry.frames()) {
        for (const Region* region : frame->regions()) {
            if (region->type() == "FontString") {
                want(region->font, fontScale(*region));
            }
        }
    }
    for (const auto& [file, px, outline] : wanted) {
        auto key = std::tuple{core::toLowerAscii(file), px, outline};
        if (m_rasterised.contains(key)) {
            continue;
        }
        const auto bytes = m_reader ? m_reader(file) : std::nullopt;
        if (!bytes) {
            log::warn("ui: cannot read the font {}", file);
            continue;
        }
        // Unhinted, as the client's font engine draws (load flags 0x208A), with the font's whole cmap: the
        // client looks glyphs up by code point and renders one on a miss (0x006C3FC0 -> 0x006C2480 ->
        // 0x006C8CC0, docs/re/ui.md). FRIZQT__ maps 252 code points. Every size the UI asks for at this screen's
        // height is baked once into the fixed atlas (GlyphAtlas::kSize); an outlined font gets its outline as a font
        // of its own, one quad a glyph under the glyph's. The client caches glyphs on demand and has no such
        // limit: a size that no longer fits is left out (its text is not drawn) rather than failing the UI (T-0500).
        auto font = m_draw->addFont(std::as_bytes(std::span(*bytes)), static_cast<float>(px),
                                    GlyphAtlas::FontOptions{.hinted = false, .outline = outline});
        if (!font) {
            log::warn("ui: {} at {} px (outline {}) left out: {}", file, px, outline, font.error());
            continue;
        }
        m_rasterised.emplace(std::move(key), std::move(*font));
    }
    const std::size_t used = m_draw->glyphTexelsUsed();
    log::info("ui: glyph atlas {}x{}: {} texels used ({:.1f}%)", GlyphAtlas::kSize, GlyphAtlas::kSize, used,
              100.0f * static_cast<float>(used) / static_cast<float>(GlyphAtlas::kSize * GlyphAtlas::kSize));
    return {};
}

const Font* GlueRenderer::font(const FontSpec& spec, int px, int outline) const {
    const auto it = m_rasterised.find({core::toLowerAscii(spec.file), px, outline});
    return it == m_rasterised.end() ? nullptr : &it->second;
}

void GlueRenderer::resolveEditScroll(const DrawList& list, const Screen& screen, float pixelsPerUnit) {
    // UI units, y up from the bottom -> pixels, y down from the top.
    const auto rectOf = [&](const DrawItem& item) {
        return Rect{
            .x = item.rect.left * pixelsPerUnit,
            .y = (screen.height - item.rect.top) * pixelsPerUnit,
            .w = (item.rect.right - item.rect.left) * pixelsPerUnit,
            .h = (item.rect.top - item.rect.bottom) * pixelsPerUnit,
        };
    };
    for (const DrawItem& item : list.items()) {
        if (item.region == nullptr || item.region->type() != "FontString") {
            continue;
        }
        Frame* edit = item.region->parent();
        if (edit == nullptr || edit->type() != "EditBox" || edit->part("FontString") != item.region) {
            continue;
        }
        const Rect text = rectOf(item);
        edit->edit.visibleLeft = text.x;
        edit->edit.visibleRight = text.x + text.w;
        edit->edit.scrollPixels = editScrollPixels(*edit, *item.region, pixelsPerUnit, text.w);
    }
}

void GlueRenderer::draw(const DrawList& list, const Screen& screen, float pixelsPerUnit) {
    ++m_drawCount;
    // UI units, y up from the bottom -> pixels, y down from the top.
    const auto rectOf = [&](const DrawItem& item) {
        return Rect{
            .x = item.rect.left * pixelsPerUnit,
            .y = (screen.height - item.rect.top) * pixelsPerUnit,
            .w = (item.rect.right - item.rect.left) * pixelsPerUnit,
            .h = (item.rect.top - item.rect.bottom) * pixelsPerUnit,
        };
    };
    // A scroll child's clip is in screen units, y up: the same conversion as the item's rectangle.
    const auto clipOf = [&](const std::optional<UiRect>& clip) -> std::optional<Rect> {
        if (!clip.has_value()) {
            return std::nullopt;
        }
        const UiRect& c = *clip;
        if (c.right <= c.left || c.top <= c.bottom) {
            return Rect{};
        }
        return Rect{
            .x = c.left * pixelsPerUnit,
            .y = (screen.height - c.top) * pixelsPerUnit,
            .w = (c.right - c.left) * pixelsPerUnit,
            .h = (c.top - c.bottom) * pixelsPerUnit,
        };
    };
    // DrawList adds a frame's textures before its FontStrings, so the caret would otherwise slide using the
    // previous frame's scroll. Resolve every edit box's visible text first (orig: 0x00966710's layout pass).
    resolveEditScroll(list, screen, pixelsPerUnit);
    for (const DrawItem& item : list.items()) {
        const auto clip = clipOf(item.clip);
        if (clip.has_value() && (clip->w <= 0.0f || clip->h <= 0.0f)) {
            continue; // wholly outside the scroll frame
        }
        Rect r = rectOf(item);
        const bool text = item.region != nullptr && item.region->type() == "FontString";
        std::array<glm::vec2, 4> uv = item.uv;
        if (item.region != nullptr && !text) {
            uv = regionUv(*item.region);
        }
        if (clip.has_value() && !text) {
            // A FontString keeps its full rectangle for wrapping and justification; only its glyphs are cut.
            const auto cut = cutTextured(r, *clip, uv);
            if (!cut.has_value()) {
                continue;
            }
            r = cut->rect;
            uv = cut->uv;
        }
        drawItem(item, r, uv, text, pixelsPerUnit, clip);
    }
    // Forget the font strings no longer shown (hidden, or gone and their address maybe reused), now and
    // then rather than every frame.
    if (m_texts.size() > (2 * list.items().size()) + 64) {
        std::erase_if(m_texts, [&](const auto& entry) { return entry.second.drawn != m_drawCount; });
    }
}

void GlueRenderer::drawItem(const DrawItem& item, const Rect& r, const std::array<glm::vec2, 4>& uv, bool text,
                            float pixelsPerUnit, const std::optional<Rect>& clip) {
    if (item.portrait != nullptr) {
        if (m_portrait) {
            m_portrait(item, r);
        }
    } else if (item.minimap != nullptr) {
        if (m_minimap) {
            m_minimap(item, r);
        }
    } else if (item.model != nullptr) {
        if (m_model) {
            m_model(item, r);
        }
    } else if (item.region == nullptr && !item.texture.empty()) {
        if (const ImageId image = m_images ? m_images(item.texture) : 0; image != 0) {
            m_draw->image(r, image, uv, {item.tint, item.alpha}, {.additive = item.additive});
        }
    } else if (item.region == nullptr) {
        std::array<glm::vec2, 7> fan{};
        const std::size_t n = sweepFan(r.x, r.y, r.w, r.h, item.sweepFrom, item.sweepTo, fan);
        m_draw->fan(std::span(fan.data(), n), {0.0f, 0.0f, 0.0f, item.alpha});
    } else if (text) {
        drawText(item, r, pixelsPerUnit, clip);
    } else {
        drawTextureOrCaret(item, r, uv);
    }
}

bool GlueRenderer::LaidText::laidFrom(const Region& region, float perUnit, float wrap, float withScale) const {
    const FontSpec& spec = region.font;
    return text == region.text && file == spec.file && height == spec.height && spacing == spec.spacing &&
           shadowX == spec.shadowX && outline == spec.outline && pixelsPerUnit == perUnit && wrapWidth == wrap &&
           scale == withScale;
}

const GlueRenderer::LaidText* GlueRenderer::laidOut(const Region& region, float pixelsPerUnit, float wrap,
                                                    float withScale) {
    LaidText& laid = m_texts[&region];
    laid.drawn = m_drawCount;
    if (!laid.laidFrom(region, pixelsPerUnit, wrap, withScale)) {
        const FontSpec& spec = region.font;
        laid.text = region.text;
        laid.file = spec.file;
        laid.height = spec.height;
        laid.spacing = spec.spacing;
        laid.shadowX = spec.shadowX;
        laid.outline = spec.outline;
        laid.pixelsPerUnit = pixelsPerUnit;
        laid.wrapWidth = wrap;
        laid.scale = withScale;
        laid.glyphs = nullptr;
        laid.outlined = nullptr;
        // The font's pixels are scaled, but `wrap` is a width in screen units: the layout turns its
        // UI-unit limit back into the same screen pixels it did at scale 1.
        if (m_fonts->layout(spec, region.text, pixelsPerUnit * withScale, wrap / withScale, laid.layout) &&
            !laid.layout.lines.empty()) {
            laid.glyphs = font(spec, laid.layout.px, 0);
            const int outlinePx = outlinePixels(spec.outline);
            laid.outlined = outlinePx > 0 ? font(spec, laid.layout.px, outlinePx) : nullptr;
        }
    }
    return laid.glyphs != nullptr ? &laid : nullptr;
}

float GlueRenderer::editScrollFromWidths(float prefixPixels, float boxWidthPixels, float previousScroll,
                                         float pixelsPerUnit) {
    if (boxWidthPixels <= 0.0f) {
        return previousScroll;
    }
    // The visible text ends 0.8 UI units short of the box's right edge (0x0096689a: DDC_GetWidthScale *
    // 1024 / 1024, then FUN_0047c070 at 4:3). The caret may still move inside this window without scrolling.
    const float visibleEnd = previousScroll + std::max(0.0f, boxWidthPixels - 0.8f * pixelsPerUnit);
    if (prefixPixels < previousScroll) {
        return std::max(0.0f, prefixPixels - 0.25f * boxWidthPixels);
    }
    if (prefixPixels > visibleEnd) {
        return std::max(0.0f, prefixPixels - 0.75f * boxWidthPixels);
    }
    return previousScroll;
}

float GlueRenderer::linePenX(float left, bool editText) { return editText ? left : std::floor(left); }

bool GlueRenderer::glyphOverlapsClip(float left, float top, float w, float h, const Rect& clip) {
    return left + w > clip.x && left < clip.x + clip.w && top + h > clip.y && top < clip.y + clip.h;
}

float GlueRenderer::editScrollPixels(const Frame& edit, const Region& shown, float pixelsPerUnit, float width) const {
    std::string_view prefix = shown.text;
    if (edit.edit.password) {
        // The FontString shows one '*' a character, but the caret is a byte offset into the real text.
        const std::string_view text = edit.text();
        std::size_t letters = 0;
        for (std::size_t at = 0; at < std::min(edit.edit.cursor, text.size()); at += core::utf8Length(text, at)) {
            ++letters;
        }
        prefix = prefix.substr(0, std::min(letters, prefix.size()));
    } else {
        prefix = prefix.substr(0, std::min(edit.edit.cursor, prefix.size()));
    }
    // The caret's anchor offset is in the frame's own scale (layout.cpp), as is the resolved text rect.
    // The client measures the prefix at that effective scale (0x00482380 -> GxuFontGetTextExtent), so
    // rasterise it there too before bringing the width back into screen pixels. T-0478.
    const float scaledPixelsPerUnit = pixelsPerUnit * fontScale(shown);
    const auto size = m_fonts->measure(shown.font, prefix, scaledPixelsPerUnit);
    if (!size) {
        return edit.edit.scrollPixels;
    }
    return editScrollFromWidths(size->first * scaledPixelsPerUnit, width, edit.edit.scrollPixels, scaledPixelsPerUnit);
}

void GlueRenderer::drawTextureOrCaret(const DrawItem& item, const Rect& r, const std::array<glm::vec2, 4>& uv) {
    // An edit box's caret is anchored to the text's unscrolled width; slide it with the text so it stays where
    // the visible characters end (orig: CSimpleEditBox's cursor, 0x00967670).
    Rect drawn = r;
    if (const Frame* edit = item.region->parent(); edit != nullptr && edit->part("EditCursor") == item.region) {
        drawn.x -= edit->edit.scrollPixels;
        if (drawn.x < edit->edit.visibleLeft || drawn.x + drawn.w > edit->edit.visibleRight) {
            return;
        }
    } else if (edit != nullptr && edit->part("EditHighlight") == item.region) {
        // The selection slides with the text too, cut to the part of the box the text shows in (T-0395).
        drawn.x -= edit->edit.scrollPixels;
        if (edit->edit.visibleRight > edit->edit.visibleLeft) {
            const float left = std::max(drawn.x, edit->edit.visibleLeft);
            const float right = std::min(drawn.x + drawn.w, edit->edit.visibleRight);
            if (right <= left) {
                return;
            }
            drawn.x = left;
            drawn.w = right - left;
        }
    }
    drawTexture(item, drawn, uv);
}

void GlueRenderer::drawTexture(const DrawItem& item, const Rect& r, const std::array<glm::vec2, 4>& uv) {
    const Region& region = *item.region;
    const glm::vec3 tint(region.vertexColor);
    ImageId image = 0;
    glm::vec4 color{tint, item.alpha};
    if (region.solidColor) {
        color = glm::vec4(tint * glm::vec3(*region.solidColor), item.alpha * region.solidColor->a);
    } else {
        image = m_images ? m_images(region.texture) : 0;
        if (image == 0) {
            return;
        }
    }
    const auto& tc = region.texCoord;
    const bool outside = std::ranges::any_of(tc, [](float c) { return c < 0.0f || c > 1.0f; });
    m_draw->image(
        r, image, uv, color,
        {.additive = region.blend == BlendMode::Add, .repeat = region.horizTile || region.vertTile || outside});
}

// The text inside its rectangle by its justification, line by line, the shadow first.
void GlueRenderer::drawText(const DrawItem& item, const Rect& r, float pixelsPerUnit, const std::optional<Rect>& clip) {
    const Region& region = *item.region;
    const FontSpec& spec = region.font;
    const float scale = fontScale(region);
    const float fontPerUnit = pixelsPerUnit * scale; // the font's pixels per local UI unit (T-0478)
    const Frame* edit = region.parent();
    const bool editText = edit != nullptr && edit->type() == "EditBox" && edit->part("FontString") == &region;
    const float scroll = editText ? edit->edit.scrollPixels : 0.0f;
    // Edit boxes clip horizontally to their own rectangle (T-0388); a scroll frame's child clips to the
    // scroll frame too, in both directions (0x0096B610). Other FontStrings are sized to their text and the
    // client's layout is still being filled in for some of them (T-0469's realm name has a Size of 1 and
    // LEFT/RIGHT anchors), so they are not clipped on their own.
    std::optional<Rect> glyphClip = clip;
    if (editText) {
        constexpr float kFar = 1e9f;
        const Rect editClip{.x = r.x, .y = -kFar, .w = r.w, .h = 2.0f * kFar};
        glyphClip = clip.has_value() ? overlap(*clip, editClip) : editClip;
    }
    // The client wraps to the width the anchors resolve to, not the FontString's own size field: the
    // character screen's realm name has <Size x="1"/> and LEFT/RIGHT anchors, and stays on one line
    // across the box on the original (T-0469).
    const float wrap = std::max(0.0f, r.w / pixelsPerUnit);
    const LaidText* laid = region.text.empty() ? nullptr : laidOut(region, pixelsPerUnit, wrap, scale);
    if (laid == nullptr) {
        return;
    }
    // The client's text object is made as the string is drawn; it draws the stored gradient without counting it as
    // applied (measured: SetText, SetAlphaGradient(2, 1), a frame, SetAlphaGradient(2, 1) answers nil for "x\ny").
    region.gradientText.built = true;
    const TextLayout& layout = laid->layout;
    const Font& glyphs = *laid->glyphs;
    const Font* outline = laid->outlined;
    const float top = std::floor(GlueRenderer::blockTop(spec, r, layout.height));
    const glm::vec4 color(glm::vec3(spec.color), spec.color.a * item.alpha);
    const glm::vec4 shadow(glm::vec3(spec.shadowColor), spec.shadowColor.a * item.alpha);
    const glm::vec2 shadowOffset(spec.shadowX * fontPerUnit, -spec.shadowY * fontPerUnit);
    const bool hasShadow = shadow.a > 0.0f && (shadowOffset.x != 0.0f || shadowOffset.y != 0.0f);
    // The pen positions count the shadow's x offset in (the measured width does), but the glyphs are drawn
    // from the outline's start; the shadow goes on top of that.
    const int shadowPen = spec.shadowX > 0.0f ? static_cast<int>(std::lround(spec.shadowX * fontPerUnit)) : 0;
    // Height-in-units FontStrings have flags bit 7 clear: FUN_006C6CD0 adds GxuFont_HeightToPixels
    // to the glyph's y, with the client's one-pixel correction. The old 0.85*px login-screen fit left
    // CharacterFrame's text 1-3 px high (T-0501).
    const auto ascent = static_cast<float>(textBaseline(layout.px, spec.outline));
    const std::span all(layout.glyphs);
    // SetAlphaGradient fades the glyphs' vertices; the shadow and the outline fade with them here (not checked).
    GlyphGradient gradient{
        .start = region.gradientStart,
        .length = std::max(0, static_cast<int>(region.gradientLength)),
        .alpha = static_cast<int>(std::lround(std::clamp(spec.color.a, 0.0f, 1.0f) * 255.0f)),
    };
    for (std::size_t i = 0; i < layout.lines.size(); ++i) {
        const TextLayout::Line& line = layout.lines[i];
        const float left = lineLeft(spec, r, line.width);
        const glm::vec2 pen{linePenX(left, editText) - static_cast<float>(shadowPen) - scroll,
                            top + static_cast<float>(i * layout.lineStep) + ascent};
        const auto placed = all.subspan(line.first, line.count);
        // The |c colours reach only the glyphs: the client's shadow vertices all take the string's shadow
        // colour (orig: 0x006C4440, called from 0x006C5E90 with CGxString +0x30), and its outline is black in
        // the glyph texture, which a vertex tint cannot colour (T-0649).
        if (hasShadow) {
            drawGlyphs(glyphs, placed, pen + shadowOffset, shadow, gradient, glyphClip, GlyphPass::Shadow);
        }
        if (outline != nullptr) {
            drawGlyphs(*outline, placed, pen, glm::vec4(0.0f, 0.0f, 0.0f, color.a), gradient, glyphClip,
                       GlyphPass::Outline);
        }
        drawGlyphs(glyphs, placed, pen, color, gradient, glyphClip, GlyphPass::Glyph);
        gradient.first += static_cast<int>(placed.size());
    }
}

void GlueRenderer::drawGlyphs(const Font& glyphs, std::span<const TextLayout::Glyph> placed, glm::vec2 pen,
                              glm::vec4 tint, const GlyphGradient& gradient, const std::optional<Rect>& clip,
                              GlyphPass pass) {
    int index = gradient.first;
    for (const auto& g : placed) {
        // The |c colour is on the laid-out glyph, so each piece reaches Draw2d with its own tint
        // (orig: CSimpleFontString_Layout 0x006C7B10, Text_Utf8EscapeScanner 0x006BD5A0; T-0502).
        glm::vec4 faded = glyphTint(g.color, tint, pass);
        if (gradient.length > 0) {
            const int alpha = textAlphaGradient(index++, gradient.start, gradient.length, gradient.alpha);
            faded.a =
                gradient.alpha > 0 ? tint.a * static_cast<float>(alpha) / static_cast<float>(gradient.alpha) : 0.0f;
        }
        if (faded.a > 0.0f) {
            const float x = pen.x + static_cast<float>(g.x);
            const Font::Glyph* face = glyphs.glyph(g.codepoint);
            if (face != nullptr && clip.has_value()) {
                const float left = x + face->x;
                const float top = pen.y + face->y;
                if (!glyphOverlapsClip(left, top, face->w, face->h, *clip)) {
                    continue;
                }
            }
            m_draw->glyph(glyphs, x, pen.y, g.codepoint, faded);
        }
    }
}

} // namespace ow::ui
