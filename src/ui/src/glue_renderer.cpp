/// @file glue_renderer.cpp
#include "ow/ui/glue_renderer.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/ui/widget.hpp"

#include <algorithm>
#include <cmath>
#include <set>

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

std::expected<void, std::string> GlueRenderer::prepareFonts(const FrameRegistry& registry, float pixelsPerUnit) {
    std::set<std::pair<std::string, int>> wanted;
    const auto want = [&](const FontSpec& spec) {
        if (!spec.file.empty() && spec.height > 0.0f) {
            wanted.emplace(spec.file, pixelSize(spec, pixelsPerUnit));
        }
    };
    for (const auto& frame : registry.frames()) {
        for (const Region* region : frame->regions()) {
            if (region->type() == "FontString") {
                want(region->font);
            }
        }
    }
    for (const auto& [file, px] : wanted) {
        auto key = std::pair{core::toLowerAscii(file), px};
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
        auto font = m_draw->addFont(std::as_bytes(std::span(*bytes)), static_cast<float>(px),
                                    GlyphAtlas::FontOptions{.hinted = false, .lastChar = 0xFF});
        if (!font) {
            return std::unexpected(font.error());
        }
        m_rasterised.emplace(std::move(key), std::move(*font));
    }
    return {};
}

const Font* GlueRenderer::font(const FontSpec& spec, int px) const {
    const auto it = m_rasterised.find({core::toLowerAscii(spec.file), px});
    return it == m_rasterised.end() ? nullptr : &it->second;
}

void GlueRenderer::draw(const DrawList& list, const Screen& screen, float pixelsPerUnit) {
    for (const DrawItem& item : list.items()) {
        // UI units, y up from the bottom -> pixels, y down from the top.
        const Rect r{
            .x = item.rect.left * pixelsPerUnit,
            .y = (screen.height - item.rect.top) * pixelsPerUnit,
            .w = (item.rect.right - item.rect.left) * pixelsPerUnit,
            .h = (item.rect.top - item.rect.bottom) * pixelsPerUnit,
        };
        if (item.region->type() == "FontString") {
            drawText(item, r, pixelsPerUnit);
        } else {
            drawTexture(item, r);
        }
    }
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
    if (region.text.empty() || !m_fonts->layout(spec, region.text, pixelsPerUnit, region.layout.width, m_layout) ||
        m_layout.lines.empty()) {
        return;
    }
    const Font* glyphs = font(spec, m_layout.px);
    if (glyphs == nullptr) {
        return;
    }
    const float top = std::floor(blockTop(spec, r, m_layout.height));
    const glm::vec4 color(glm::vec3(spec.color), spec.color.a * item.alpha);
    const glm::vec4 shadow(glm::vec3(spec.shadowColor), spec.shadowColor.a * item.alpha);
    const glm::vec2 shadowOffset(spec.shadowX * pixelsPerUnit, -spec.shadowY * pixelsPerUnit);
    const bool hasShadow = shadow.a > 0.0f && (shadowOffset.x != 0.0f || shadowOffset.y != 0.0f);
    // The pen positions count the shadow's x offset in (the measured width does), but the glyphs are drawn
    // from the outline's start; the shadow goes on top of that.
    const int shadowPen = spec.shadowX > 0.0f ? static_cast<int>(std::lround(spec.shadowX * pixelsPerUnit)) : 0;
    // Measured on the original's login screen at 16 and 19 pixels: the baseline sits 0.85 of the pixel
    // height below the line's top (14 and 16 pixels), not at the face's ascender (16 and 19).
    const float ascent = std::round(0.85f * static_cast<float>(m_layout.px));
    const std::span all(m_layout.glyphs);
    for (std::size_t i = 0; i < m_layout.lines.size(); ++i) {
        const TextLayout::Line& line = m_layout.lines[i];
        const glm::vec2 pen{std::floor(lineLeft(spec, r, line.width)) - static_cast<float>(shadowPen),
                            top + static_cast<float>(i * m_layout.lineStep) + ascent};
        const auto placed = all.subspan(line.first, line.count);
        if (hasShadow) {
            drawGlyphs(*glyphs, placed, pen + shadowOffset, shadow);
        }
        drawOutline(*glyphs, placed, pen, outlinePixels(spec.outline), glm::vec4(0.0f, 0.0f, 0.0f, color.a));
        drawGlyphs(*glyphs, placed, pen, color);
    }
}

void GlueRenderer::drawGlyphs(const Font& glyphs, std::span<const TextLayout::Glyph> placed, glm::vec2 pen,
                              glm::vec4 tint) {
    for (const auto& g : placed) {
        m_draw->glyph(glyphs, pen.x + static_cast<float>(g.x), pen.y, g.codepoint, tint);
    }
}

// An outline is the glyph in black around itself, `pixels` far in every direction.
void GlueRenderer::drawOutline(const Font& glyphs, std::span<const TextLayout::Glyph> placed, glm::vec2 pen, int pixels,
                               glm::vec4 tint) {
    for (int dy = -pixels; dy <= pixels; ++dy) {
        for (int dx = -pixels; dx <= pixels; ++dx) {
            if (dx != 0 || dy != 0) {
                drawGlyphs(glyphs, placed, pen + glm::vec2(static_cast<float>(dx), static_cast<float>(dy)), tint);
            }
        }
    }
}

} // namespace ow::ui
