#pragma once

// The interim 2D layer behind the glue screens (T-0117): filled rectangles and text, drawn as one
// batch into the frame's dynamic-rendering pass. Deliberately small - the real widget engine
// (regions, font strings, layout: docs/re/ui.md, T-0114) will grow from here, and everything a
// screen needs is a rect plus a string.
//
//   auto draw = Draw2d::create(gpu.device(), gpu.colorFormat());
//   auto font = draw->addFont(ttf, 16.0f);          // FreeType, into the shared atlas
//   draw->build(gpu.device());                      // uploads the atlas once
//   ...
//   draw->begin(frame); draw->text(*font, 20, 20, "hi", white); draw->end();

#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/gx/vk.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

namespace ow::gx {
class Device;
}

namespace ow::ui {

// A rectangle in pixels; the origin is the frame's top-left corner and y grows downwards.
struct Rect {
    float x = 0, y = 0, w = 0, h = 0;

    [[nodiscard]] bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// One rasterised size of a font. The glyph bitmaps live in the Draw2d's shared atlas, so a Font is
// a plain value (metrics plus where each glyph is) and is cheap to copy or store.
class Font {
public:
    [[nodiscard]] float pixelSize() const { return m_pixelSize; }
    // Pixels from the top of a line to the next line.
    [[nodiscard]] float lineHeight() const { return m_lineHeight; }
    // Pixels from the top of a line to its baseline.
    [[nodiscard]] float ascent() const { return m_ascent; }
    // The width of `text` on one line. Bytes without a glyph (including UTF-8 continuation bytes)
    // contribute nothing.
    [[nodiscard]] float width(std::string_view text, float scale = 1.0f) const;

private:
    friend class Draw2d;
    // A glyph's quad in pixels relative to the pen (the pen is on the baseline) and its rect in the
    // atlas in texels. w == 0 means "no glyph" (space and control codes).
    struct Glyph {
        float x = 0, y = 0, w = 0, h = 0;
        float u = 0, v = 0, uw = 0, vh = 0;
        float advance = 0;
    };
    std::array<Glyph, 128> m_glyphs{}; // ASCII, indexed by the byte
    float m_pixelSize = 0, m_ascent = 0, m_lineHeight = 0;
};

// Draws one frame's 2D overlay: begin(), any number of rect()/border()/text(), end().
class Draw2d {
public:
    static std::expected<std::unique_ptr<Draw2d>, std::string> create(const gx::Device& device, vk::Format colorFormat);

    // Rasterises one size of `ttf` into the shared atlas. Add every font before build().
    std::expected<Font, std::string> addFont(std::span<const std::byte> ttf, float pixelSize);
    // Uploads the atlas: call once, after the last addFont(). Until then nothing is drawn.
    std::expected<void, std::string> build(gx::Uploader& uploader);

    // Hands the GPU objects to the device's retire queue, in the order they must be destroyed: the
    // frames already submitted may still read them (gx::Device::retire). Nothing draws afterwards.
    void release(const gx::Device& device);

    void begin(const gx::FrameContext& frame);
    void end();

    void rect(Rect r, glm::vec4 color);
    // An outline of `thickness` pixels just inside `r`.
    void border(Rect r, float thickness, glm::vec4 color);
    // A straight segment `thickness` pixels wide, centred on a..b.
    void line(glm::vec2 a, glm::vec2 b, float thickness, glm::vec4 color);
    // `x` is the left edge and `y` the top of the line.
    void text(const Font& font, float x, float y, std::string_view text, glm::vec4 color, float scale = 1.0f);
    // One line, centred in `box`.
    void centred(const Font& font, Rect box, std::string_view text, glm::vec4 color, float scale = 1.0f);

    Draw2d(const Draw2d&) = delete;
    Draw2d& operator=(const Draw2d&) = delete;

private:
    Draw2d() = default;

    struct Vertex {
        glm::vec2 position;
        glm::vec2 uv;
        std::uint32_t color;
    };
    struct PushConstants {
        glm::vec2 extent; // pixels, so the shader can go to clip space
    };

    static std::uint32_t pack(glm::vec4 color);
    // Places one glyph's bitmap in the atlas; false when it no longer fits.
    bool packGlyph(std::uint32_t w, std::uint32_t h, std::uint32_t& outX, std::uint32_t& outY);
    void quad(float x, float y, float w, float h, float u, float v, float uw, float vh, std::uint32_t color);
    // Any four corners (in order around the quad), solid.
    void quad(const std::array<glm::vec2, 4>& corners, std::uint32_t color);

    gx::Image m_atlas; // R8: every font's glyphs, plus an opaque texel at (0,0) for solid rects
    vk::raii::Sampler m_sampler{nullptr};
    vk::raii::DescriptorSetLayout m_setLayout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    vk::raii::DescriptorSet m_set{nullptr};
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::array<gx::Buffer, gx::Renderer::kFramesInFlight> m_buffers;
    std::vector<std::uint8_t> m_pixels;
    std::vector<Vertex> m_vertices;
    const gx::FrameContext* m_frame = nullptr;
    std::uint32_t m_width = 0, m_height = 0; // atlas size in texels
    std::uint32_t m_penX = 0, m_penY = 0, m_rowHeight = 0;
    bool m_built = false, m_overflowed = false;
};

} // namespace ow::ui
