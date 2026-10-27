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
        const Rect r{.x = item.rect.left * pixelsPerUnit,
                     .y = (screen.height - item.rect.top) * pixelsPerUnit,
                     .w = (item.rect.right - item.rect.left) * pixelsPerUnit,
                     .h = (item.rect.top - item.rect.bottom) * pixelsPerUnit};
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
    const std::array<glm::vec2, 4> uv{glm::vec2{tc[0], tc[1]}, glm::vec2{tc[4], tc[5]}, glm::vec2{tc[6], tc[7]},
                                      glm::vec2{tc[2], tc[3]}};
    const bool outside = std::ranges::any_of(tc, [](float c) { return c < 0.0f || c > 1.0f; });
    m_draw->image(r, image, uv, color,
                 {.additive = region.blend == BlendMode::Add,
                  .repeat = region.horizTile || region.vertTile || outside});
}

// The text inside its rectangle by its justification, line by line, the shadow first.
void GlueRenderer::drawText(const DrawItem& item, const Rect& r, float pixelsPerUnit) {
    const Region& region = *item.region;
    const FontSpec& spec = region.font;
    if (region.text.empty() ||
        !m_fonts->layout(spec, region.text, pixelsPerUnit, region.layout.width, m_layout) || m_layout.lines.empty()) {
        return;
    }
    const Font* glyphs = font(spec, m_layout.px);
    if (glyphs == nullptr) {
        return;
    }
    float top = r.y + std::floor((r.h - static_cast<float>(m_layout.height)) * 0.5f);
    if (core::iequals(spec.justifyV, "TOP")) {
        top = r.y;
    } else if (core::iequals(spec.justifyV, "BOTTOM")) {
        top = r.y + r.h - static_cast<float>(m_layout.height);
    }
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
    // An outline is the glyph in black around itself: one pixel for NORMAL, two for THICK.
    const int outline = spec.outline == FontOutline::Thick ? 2 : (spec.outline == FontOutline::Normal ? 1 : 0);
    const glm::vec4 outlineColor(0.0f, 0.0f, 0.0f, color.a);
    for (std::size_t i = 0; i < m_layout.lines.size(); ++i) {
        const TextLayout::Line& line = m_layout.lines[i];
        float left = r.x + std::floor((r.w - static_cast<float>(line.width)) * 0.5f);
        if (core::iequals(spec.justifyH, "LEFT")) {
            left = r.x;
        } else if (core::iequals(spec.justifyH, "RIGHT")) {
            left = r.x + r.w - static_cast<float>(line.width);
        }
        left = std::floor(left) - static_cast<float>(shadowPen);
        const float baseline = std::floor(top) + static_cast<float>(i * m_layout.lineStep) + ascent;
        const std::span placed(m_layout.glyphs.data() + line.first, line.count);
        const auto pass = [&](glm::vec2 at, glm::vec4 tint) {
            for (const auto& g : placed) {
                m_draw->glyph(*glyphs, left + static_cast<float>(g.x) + at.x, baseline + at.y, g.codepoint, tint);
            }
        };
        if (hasShadow) {
            pass(shadowOffset, shadow);
        }
        for (int dy = -outline; dy <= outline; ++dy) {
            for (int dx = -outline; dx <= outline; ++dx) {
                if (dx != 0 || dy != 0) {
                    pass({static_cast<float>(dx), static_cast<float>(dy)}, outlineColor);
                }
            }
        }
        pass({}, color);
    }
}

} // namespace ow::ui
