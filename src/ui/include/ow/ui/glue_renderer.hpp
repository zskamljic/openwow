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

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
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
    // Forgets the fonts rasterised so far and the Draw2d's atlas (Draw2d::clearFonts), for prepareFonts() at a
    // new pixelsPerUnit and the Draw2d's build() after it: a resized window (orig: 0x006BE020 on a resize
    // re-rasterises every font at the new pixel height).
    std::expected<void, std::string> clearFonts();

    // Draws a Minimap frame's map (DrawItem::minimap) into `pixels` (the frame's rect in pixels, y down); none: not
    // drawn.
    using MinimapPainter = std::function<void(const DrawItem& item, const Rect& pixels)>;
    void setMinimapPainter(MinimapPainter painter) { m_minimap = std::move(painter); }
    // Draws a PlayerModel frame's unit (DrawItem::model) into `pixels`, the same way; none: not drawn.
    void setModelPainter(MinimapPainter painter) { m_model = std::move(painter); }
    // Draws a Texture's portrait (DrawItem::portrait) into `pixels`; none: not drawn.
    void setPortraitPainter(MinimapPainter painter) { m_portrait = std::move(painter); }

    // Draws the list between the Draw2d's begin() and end(). `screen` is in UI units.
    void draw(const DrawList& list, const Screen& screen, float pixelsPerUnit);
    // The scroll rule an edit box uses to keep its cursor in view (T-0388); public so it can be tested
    // without a GPU. The caret stays put while it is inside the visible window; outside, the client puts it
    // at 0.25 or 0.75 of `boxWidthPixels` (0x00966710 -> 0x009649d0). `pixelsPerUnit` is the effective
    // pixels per UI unit (including the frame's scale) and scales the 0.8-unit gap the client leaves at
    // the right of the visible text (0x0096689a).
    [[nodiscard]] static float editScrollFromWidths(float prefixPixels, float boxWidthPixels, float previousScroll,
                                                    float pixelsPerUnit);

    // A FontString's block position by justifyV and its baseline inside a line, both in pixels
    // (T-0501). Public so the client's vertical placement can be tested without a GPU.
    [[nodiscard]] static float blockTop(const FontSpec& spec, const Rect& r, int height);
    [[nodiscard]] static int textBaseline(int px, FontOutline outline);

    // A line's pen keeps the resolved position for an edit box (which can be fractional, 822.5 pixels on
    // the login box at 1920x1200) and snaps to whole pixels for other FontStrings (T-0518).
    [[nodiscard]] static float linePenX(float left, bool editText);
    // The client cuts its text to a range of whole bytes, so a glyph whose ink straddles the visible
    // rectangle is still drawn (T-0518). `left`/`top` are the glyph's quad, `w`/`h` its bitmap size.
    [[nodiscard]] static bool glyphOverlapsClip(float left, float top, float w, float h, const Rect& clip);

private:
    // A font string laid out, kept until what it was laid out from changes: text is laid out again only
    // when its text, font or wrap width does, so a steady frame allocates nothing.
    struct LaidText {
        std::string text;
        std::string file;
        float height = 0.0f;
        float spacing = 0.0f;
        float shadowX = 0.0f;
        FontOutline outline = FontOutline::None;
        float pixelsPerUnit = 0.0f;
        float wrapWidth = 0.0f;
        float scale = 1.0f; // the region's effective scale, which also picks the font's pixel size (T-0478)
        TextLayout layout;
        const Font* glyphs = nullptr;   // null: nothing to draw
        const Font* outlined = nullptr; // the outline's font, or null
        std::uint64_t drawn = 0;        // the last draw() that showed it

        [[nodiscard]] bool laidFrom(const Region& region, float perUnit, float wrap, float scale) const;
    };

    // `region`'s text laid out for this screen in `wrap` screen units of width and `scale` effective units
    // per unit, or null when there is nothing to draw. The font is rasterised at `pixelsPerUnit * scale`
    // (T-0478); `wrap` is divided by the scale before the layout counts pixels.
    const LaidText* laidOut(const Region& region, float pixelsPerUnit, float wrap, float scale);
    // Resolve every edit box's visible text range before the draw loop: the caret is submitted before its
    // FontString, so it would otherwise slide using the previous frame's scroll (orig: 0x00966710).
    void resolveEditScroll(const DrawList& list, const Screen& screen, float pixelsPerUnit);
    // Submits one item after its rectangle and texture coordinates have been cut to any scroll clip.
    void drawItem(const DrawItem& item, const Rect& r, const std::array<glm::vec2, 4>& uv, bool text,
                  float pixelsPerUnit, const std::optional<Rect>& clip);
    // Draws a texture, sliding an edit box's caret with its text and clipping it to the resolved text range.
    // `uv` is in Draw2d's corner order (UL, UR, LR, LL), already cut to a scroll frame's clip if any.
    void drawTextureOrCaret(const DrawItem& item, const Rect& r, const std::array<glm::vec2, 4>& uv);
    void drawTexture(const DrawItem& item, const Rect& r, const std::array<glm::vec2, 4>& uv);
    // How far an edit box's text is scrolled left to keep its cursor inside `width` pixels (orig:
    // CSimpleEditBox's 0x009649d0, called from its text layout 0x00966710). Zero when the font is unmeasurable.
    [[nodiscard]] float editScrollPixels(const Frame& edit, const Region& shown, float pixelsPerUnit,
                                         float width) const;
    void drawText(const DrawItem& item, const Rect& r, float pixelsPerUnit, const std::optional<Rect>& clip);
    // A FontString's SetAlphaGradient over one line (Region::gradientStart/Length): `first` is the line's first
    // glyph as gradientGlyphCount counts them, `alpha` the text colour's alpha byte the fade starts from.
    struct GlyphGradient {
        int start = 0;
        int length = 0; // 0: none
        int alpha = 255;
        int first = 0;
    };
    // Glyphs whose quad does not overlap `clip` are not submitted: the client draws a FontString's text inside
    // its rectangle (CSimpleEditBox's visible range, 0x00966710) and clips a scroll child to its scroll
    // frame (0x0096B610). An unset clip draws them all. Only GlyphPass::Glyph takes the |c colours (glyphTint).
    void drawGlyphs(const Font& glyphs, std::span<const TextLayout::Glyph> placed, glm::vec2 pen, glm::vec4 tint,
                    const GlyphGradient& gradient, const std::optional<Rect>& clip, GlyphPass pass);
    // The font rasterised for `spec` at `px`, or its outline (`outline` pixels; 0: the glyphs).
    [[nodiscard]] const Font* font(const FontSpec& spec, int px, int outline) const;

    Draw2d* m_draw;       // never null
    FontMeasure* m_fonts; // never null
    FontMeasure::FileReader m_reader;
    ImageSource m_images;
    MinimapPainter m_minimap;
    MinimapPainter m_model;
    MinimapPainter m_portrait;
    std::map<std::tuple<std::string, int, int>, Font> m_rasterised; // by lower-case file, pixel size, outline
    std::unordered_map<const Region*, LaidText> m_texts;            // the font strings drawn lately
    std::uint64_t m_drawCount = 0;
};

} // namespace ow::ui
