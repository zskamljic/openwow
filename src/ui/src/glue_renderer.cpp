/// @file glue_renderer.cpp
#include "ow/ui/glue_renderer.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/ui/widget.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace ow::ui {

namespace {

// The client's glyph cache size cap (FUN_006C22F0, docs/re/ui.md "Fonts").
constexpr int kMaxFontPixels = 32;

// The top of the text block in its rectangle by justifyV (MIDDLE when it is neither TOP nor BOTTOM).
float blockTop(const FontSpec& spec, const Rect& r, int height) {
    if (core::iequals(spec.justifyV, "TOP")) {
        return r.y;
    }
    if (core::iequals(spec.justifyV, "BOTTOM")) {
        return r.y + r.h - static_cast<float>(height);
    }
    return r.y + std::floor((r.h - static_cast<float>(height)) * 0.5f);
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

int pixelSize(const FontSpec& spec, float pixelsPerUnit) {
    return std::min(static_cast<int>(std::lround(spec.height * pixelsPerUnit)), kMaxFontPixels);
}

} // namespace

std::expected<void, std::string> GlueRenderer::clearFonts() {
    m_texts.clear(); // their Font pointers are into m_rasterised
    m_rasterised.clear();
    return m_draw->clearFonts();
}

std::expected<void, std::string> GlueRenderer::prepareFonts(const FrameRegistry& registry, float pixelsPerUnit) {
    std::set<std::tuple<std::string, int, int>> wanted; // file, pixel size, outline pixels
    const auto want = [&](const FontSpec& spec) {
        if (!spec.file.empty() && spec.height > 0.0f) {
            const int px = pixelSize(spec, pixelsPerUnit);
            wanted.emplace(spec.file, px, 0);
            if (const int outline = outlinePixels(spec.outline); outline > 0) {
                wanted.emplace(spec.file, px, outline);
            }
        }
    };
    for (const auto& frame : registry.frames()) {
        for (const Region* region : frame->regions()) {
            if (region->type() == "FontString") {
                want(region->font);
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
        // Unhinted, as the client's font engine draws (load flags 0x208A), and Latin-1 only: the glue
        // screens ask for a dozen sizes, and the whole of FRIZQT__ at each would not fit the atlas.
        // An outlined font gets its outline as a font of its own, one quad a glyph under the glyph's.
        auto font = m_draw->addFont(std::as_bytes(std::span(*bytes)), static_cast<float>(px),
                                    GlyphAtlas::FontOptions{.hinted = false, .lastChar = 0xFF, .outline = outline});
        if (!font) {
            return std::unexpected(font.error());
        }
        m_rasterised.emplace(std::move(key), std::move(*font));
    }
    return {};
}

const Font* GlueRenderer::font(const FontSpec& spec, int px, int outline) const {
    const auto it = m_rasterised.find({core::toLowerAscii(spec.file), px, outline});
    return it == m_rasterised.end() ? nullptr : &it->second;
}

void GlueRenderer::draw(const DrawList& list, const Screen& screen, float pixelsPerUnit) {
    ++m_drawCount;
    for (const DrawItem& item : list.items()) {
        // UI units, y up from the bottom -> pixels, y down from the top.
        const Rect r{
            .x = item.rect.left * pixelsPerUnit,
            .y = (screen.height - item.rect.top) * pixelsPerUnit,
            .w = (item.rect.right - item.rect.left) * pixelsPerUnit,
            .h = (item.rect.top - item.rect.bottom) * pixelsPerUnit,
        };
        if (item.minimap != nullptr) {
            if (m_minimap) {
                m_minimap(item, r);
            }
        } else if (item.model != nullptr) {
            if (m_model) {
                m_model(item, r);
            }
        } else if (item.region == nullptr && !item.texture.empty()) {
            if (const ImageId image = m_images ? m_images(item.texture) : 0; image != 0) {
                m_draw->image(r, image, item.uv, {item.tint, item.alpha}, {.additive = item.additive});
            }
        } else if (item.region == nullptr) {
            std::array<glm::vec2, 7> fan{};
            const std::size_t n = sweepFan(r.x, r.y, r.w, r.h, item.sweepFrom, item.sweepTo, fan);
            m_draw->fan(std::span(fan.data(), n), {0.0f, 0.0f, 0.0f, item.alpha});
        } else if (item.region->type() == "FontString") {
            drawText(item, r, pixelsPerUnit);
        } else {
            drawTexture(item, r);
        }
    }
    // Forget the font strings no longer shown (hidden, or gone and their address maybe reused), now and
    // then rather than every frame.
    if (m_texts.size() > (2 * list.items().size()) + 64) {
        std::erase_if(m_texts, [&](const auto& entry) { return entry.second.drawn != m_drawCount; });
    }
}

bool GlueRenderer::LaidText::laidFrom(const Region& region, float perUnit, float wrap) const {
    const FontSpec& spec = region.font;
    return text == region.text && file == spec.file && height == spec.height && spacing == spec.spacing &&
           shadowX == spec.shadowX && outline == spec.outline && pixelsPerUnit == perUnit && wrapWidth == wrap;
}

const GlueRenderer::LaidText* GlueRenderer::laidOut(const Region& region, float pixelsPerUnit, float wrap) {
    LaidText& laid = m_texts[&region];
    laid.drawn = m_drawCount;
    if (!laid.laidFrom(region, pixelsPerUnit, wrap)) {
        const FontSpec& spec = region.font;
        laid.text = region.text;
        laid.file = spec.file;
        laid.height = spec.height;
        laid.spacing = spec.spacing;
        laid.shadowX = spec.shadowX;
        laid.outline = spec.outline;
        laid.pixelsPerUnit = pixelsPerUnit;
        laid.wrapWidth = wrap;
        laid.glyphs = nullptr;
        laid.outlined = nullptr;
        if (m_fonts->layout(spec, region.text, pixelsPerUnit, wrap, laid.layout) && !laid.layout.lines.empty()) {
            laid.glyphs = font(spec, laid.layout.px, 0);
            const int outlinePx = outlinePixels(spec.outline);
            laid.outlined = outlinePx > 0 ? font(spec, laid.layout.px, outlinePx) : nullptr;
        }
    }
    return laid.glyphs != nullptr ? &laid : nullptr;
}

void GlueRenderer::drawTexture(const DrawItem& item, const Rect& r) {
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
    const auto& tc = region.texCoord; // UL, LL, UR, LR
    const std::array<glm::vec2, 4> uv{
        glm::vec2{tc[0], tc[1]},
        glm::vec2{tc[4], tc[5]},
        glm::vec2{tc[6], tc[7]},
        glm::vec2{tc[2], tc[3]},
    };
    const bool outside = std::ranges::any_of(tc, [](float c) { return c < 0.0f || c > 1.0f; });
    m_draw->image(
        r, image, uv, color,
        {.additive = region.blend == BlendMode::Add, .repeat = region.horizTile || region.vertTile || outside});
}

// The text inside its rectangle by its justification, line by line, the shadow first.
void GlueRenderer::drawText(const DrawItem& item, const Rect& r, float pixelsPerUnit) {
    const Region& region = *item.region;
    const FontSpec& spec = region.font;
    // The client wraps to the width the anchors resolve to, not the FontString's own size field: the
    // character screen's realm name has <Size x="1"/> and LEFT/RIGHT anchors, and stays on one line
    // across the box on the original (T-0469).
    const float wrap = std::max(0.0f, r.w / pixelsPerUnit);
    const LaidText* laid = region.text.empty() ? nullptr : laidOut(region, pixelsPerUnit, wrap);
    if (laid == nullptr) {
        return;
    }
    // The client's text object is made as the string is drawn; it draws the stored gradient without counting it as
    // applied (measured: SetText, SetAlphaGradient(2, 1), a frame, SetAlphaGradient(2, 1) answers nil for "x\ny").
    region.gradientText.built = true;
    const TextLayout& layout = laid->layout;
    const Font& glyphs = *laid->glyphs;
    const Font* outline = laid->outlined;
    const float top = std::floor(blockTop(spec, r, layout.height));
    const glm::vec4 color(glm::vec3(spec.color), spec.color.a * item.alpha);
    const glm::vec4 shadow(glm::vec3(spec.shadowColor), spec.shadowColor.a * item.alpha);
    const glm::vec2 shadowOffset(spec.shadowX * pixelsPerUnit, -spec.shadowY * pixelsPerUnit);
    const bool hasShadow = shadow.a > 0.0f && (shadowOffset.x != 0.0f || shadowOffset.y != 0.0f);
    // The pen positions count the shadow's x offset in (the measured width does), but the glyphs are drawn
    // from the outline's start; the shadow goes on top of that.
    const int shadowPen = spec.shadowX > 0.0f ? static_cast<int>(std::lround(spec.shadowX * pixelsPerUnit)) : 0;
    // Measured on the original's login screen at 16 and 19 pixels: the baseline sits 0.85 of the pixel
    // height below the line's top (14 and 16 pixels), not at the face's ascender (16 and 19).
    const float ascent = std::round(0.85f * static_cast<float>(layout.px));
    const std::span all(layout.glyphs);
    // SetAlphaGradient fades the glyphs' vertices; the shadow and the outline fade with them here (not checked).
    GlyphGradient gradient{
        .start = region.gradientStart,
        .length = std::max(0, static_cast<int>(region.gradientLength)),
        .alpha = static_cast<int>(std::lround(std::clamp(spec.color.a, 0.0f, 1.0f) * 255.0f)),
    };
    for (std::size_t i = 0; i < layout.lines.size(); ++i) {
        const TextLayout::Line& line = layout.lines[i];
        const glm::vec2 pen{std::floor(lineLeft(spec, r, line.width)) - static_cast<float>(shadowPen),
                            top + static_cast<float>(i * layout.lineStep) + ascent};
        const auto placed = all.subspan(line.first, line.count);
        if (hasShadow) {
            drawGlyphs(glyphs, placed, pen + shadowOffset, shadow, gradient);
        }
        if (outline != nullptr) {
            drawGlyphs(*outline, placed, pen, glm::vec4(0.0f, 0.0f, 0.0f, color.a), gradient);
        }
        drawGlyphs(glyphs, placed, pen, color, gradient);
        gradient.first += static_cast<int>(placed.size());
    }
}

void GlueRenderer::drawGlyphs(const Font& glyphs, std::span<const TextLayout::Glyph> placed, glm::vec2 pen,
                              glm::vec4 tint, const GlyphGradient& gradient) {
    int index = gradient.first;
    for (const auto& g : placed) {
        glm::vec4 faded = tint;
        if (gradient.length > 0) {
            const int alpha = textAlphaGradient(index++, gradient.start, gradient.length, gradient.alpha);
            faded.a =
                gradient.alpha > 0 ? tint.a * static_cast<float>(alpha) / static_cast<float>(gradient.alpha) : 0.0f;
        }
        if (faded.a > 0.0f) {
            m_draw->glyph(glyphs, pen.x + static_cast<float>(g.x), pen.y, g.codepoint, faded);
        }
    }
}

} // namespace ow::ui
