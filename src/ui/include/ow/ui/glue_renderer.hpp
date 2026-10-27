#pragma once
// Draws the laid-out frames (frame_draw.hpp's DrawList) with Draw2d: textures with their texture
// coordinates, colours and blend modes, font strings with the client's text layout (font.hpp), each in
// the place and order the client gives it (docs/re/ui.md "Drawing").
//
//   GlueRenderer glue(draw, fonts, reader, images);
//   glue.prepareFonts(registry, pixelsPerUnit);   // before draw.build(): every font the UI asks for
//   ... draw.begin(frame); glue.draw(list, screen, pixelsPerUnit); draw.end();

#include "ow/ui/draw2d.hpp"
#include "ow/ui/font.hpp"
#include "ow/ui/frame_draw.hpp"

#include <expected>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ow::ui {

class FrameRegistry;

class GlueRenderer {
public:
    // A texture's image, read and kept in the Draw2d on first use; 0 when there is none.
    using ImageSource = std::function<ImageId(std::string_view path)>;

    // All four are non-owning observers and must outlive the renderer.
    GlueRenderer(Draw2d& draw, FontMeasure& fonts, FontMeasure::FileReader reader, ImageSource images)
        : m_draw(&draw), m_fonts(&fonts), m_reader(std::move(reader)), m_images(std::move(images)) {}

    // Rasterises every font the font strings ask for, at this screen's pixel sizes, into
    // the Draw2d's atlas: call before its build(). Fonts asked for later are not drawn.
    std::expected<void, std::string> prepareFonts(const FrameRegistry& registry, float pixelsPerUnit);

    // Draws the list between the Draw2d's begin() and end(). `screen` is in UI units.
    void draw(const DrawList& list, const Screen& screen, float pixelsPerUnit);

private:
    void drawTexture(const DrawItem& item, const Rect& r);
    void drawText(const DrawItem& item, const Rect& r, float pixelsPerUnit);
    void drawGlyphs(const Font& glyphs, std::span<const TextLayout::Glyph> placed, glm::vec2 pen, glm::vec4 tint);
    void drawOutline(const Font& glyphs, std::span<const TextLayout::Glyph> placed, glm::vec2 pen, int pixels,
                     glm::vec4 tint);
    [[nodiscard]] const Font* font(const FontSpec& spec, int px) const;

    Draw2d* m_draw;       // never null
    FontMeasure* m_fonts; // never null
    FontMeasure::FileReader m_reader;
    ImageSource m_images;
    std::map<std::pair<std::string, int>, Font> m_rasterised; // by lower-case file and pixel size
    TextLayout m_layout{};                                    // reused for every font string
};

} // namespace ow::ui
