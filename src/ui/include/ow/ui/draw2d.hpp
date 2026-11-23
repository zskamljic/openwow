#pragma once

// The interim 2D layer behind the glue screens (T-0117) and the HUD: filled rectangles, text and
// images (spell icons, T-0148), drawn in the order they were asked for into the frame's
// dynamic-rendering pass. Deliberately small - the real widget engine (regions, font strings,
// layout: docs/re/ui.md, T-0114) will grow from here.
//
//   auto draw = Draw2d::create(gpu.device(), gpu.colorFormat());
//   auto font = draw->addFont(ttf, 16.0f);          // FreeType, into the shared atlas (GlyphAtlas)
//   draw->build(gpu.device());                      // uploads the atlas once
//   ...
//   auto icon = draw->addImage(std::move(gpuImage));   // any time; its upload flushed before end()
//   draw->begin(frame); draw->image(r, *icon); draw->text(*font, 20, 20, "hi", white); draw->end();

#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/gx/vk.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <flat_map>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

namespace ow::gx {
class Device;
}

// NOLINTNEXTLINE(readability-identifier-naming) FreeType's bitmap type
struct FT_Bitmap_;

namespace ow::ui {

// A rectangle in pixels; the origin is the frame's top-left corner and y grows downwards.
struct Rect {
    float x = 0, y = 0, w = 0, h = 0;

    [[nodiscard]] bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// One rasterised size of a font. The glyph bitmaps live in a GlyphAtlas (the Draw2d's), so a Font
// is metrics plus where each glyph is.
class Font {
public:
    [[nodiscard]] float pixelSize() const { return m_pixelSize; }
    // Pixels from the top of a line to the next line.
    [[nodiscard]] float lineHeight() const { return m_lineHeight; }
    // Pixels from the top of a line to its baseline.
    [[nodiscard]] float ascent() const { return m_ascent; }
    // The width of `text` (UTF-8) on one line. Code points the font has no glyph for add nothing.
    [[nodiscard]] float width(std::string_view text, float scale = 1.0f) const;
    // Whether the font has `c` (a space counts: it has an advance).
    [[nodiscard]] bool has(char32_t c) const;
    // A glyph's quad in pixels relative to the pen (the pen is on the baseline) and its rect in the
    // atlas in uv. w == 0 means nothing to draw (a space).
    struct Glyph {
        float x = 0, y = 0, w = 0, h = 0;
        float u = 0, v = 0, uw = 0, vh = 0;
        float advance = 0;
    };
    // The glyph for `c`, null when the font has none.
    [[nodiscard]] const Glyph* glyph(char32_t c) const;

private:
    friend class Draw2d;
    friend class GlyphAtlas;
    std::array<Glyph, 128> m_ascii{};       // indexed by the byte; advance 0 = none
    std::flat_map<char32_t, Glyph> m_other; // everything past ASCII the font maps
    float m_pixelSize = 0, m_ascent = 0, m_lineHeight = 0;
};

// The CPU side of Draw2d's glyph atlas: FreeType renders fonts into one R8 image, packed shelf by
// shelf, with an opaque texel at (0,0) for solid rects. Apart from Draw2d so it is testable
// without a GPU.
class GlyphAtlas {
public:
    // Texels a side: the UI's font sizes with their full character maps, and an outline font for each outlined one
    // (T-0246, T-0389). FontStrings are rasterised at their effective scale (T-0478), so the sizes grow with the
    // screen: FrameXML used 57.6% of 2048x2048 at 720 lines and needs about 1.6 times that at 1200 (T-0500).
    static constexpr std::uint32_t kSize = 4096;

    GlyphAtlas();
    // How a font is rasterised.
    struct FontOptions {
        bool hinted = true;           // false: outlines as designed, as the client's font engine draws them
        char32_t lastChar = 0x10FFFF; // the highest code point kept (0xFF: Latin-1 only, for many sizes)
        // Above 0: each glyph is its outline instead, the glyph's coverage drawn at every offset up to
        // `outline` texels away but its own (as if it were drawn there in black, one over the other),
        // so the outline under a glyph is one quad, not eight (T-0246).
        int outline = 0;
    };
    // Rasterises every character `ttf` maps from U+0020 on up to `options.lastChar` (FRIZQT__.TTF: 252
    // code points, including Š/š, Ł/ł and Ž/ž) at `pixelSize`.
    std::expected<Font, std::string> addFont(std::span<const std::byte> ttf, float pixelSize);
    std::expected<Font, std::string> addFont(std::span<const std::byte> ttf, float pixelSize, FontOptions options);
    [[nodiscard]] std::span<const std::uint8_t> pixels() const { return m_pixels; }
    // Texels reached by the shelf packer (including the padding and the unused rest of the last shelf):
    // kSize x kSize minus this is what is still free.
    [[nodiscard]] std::size_t usedTexels() const { return (static_cast<std::size_t>(m_penY) * kSize) + m_penX; }
    // The texel solid rects sample, in uv.
    [[nodiscard]] static glm::vec2 solidUv() { return glm::vec2(0.5f / static_cast<float>(kSize)); }

private:
    // Places one glyph's bitmap; false when it no longer fits.
    bool pack(std::uint32_t w, std::uint32_t h, std::uint32_t& outX, std::uint32_t& outY);
    // A rendered glyph's bitmap (or its outline `grow` texels wider) into the atlas and its quad and uv into
    // `glyph`; an error when the atlas is full.
    std::expected<void, std::string> placeBitmap(const FT_Bitmap_& bitmap, int left, int top, int grow, float pixelSize,
                                                 Font::Glyph& glyph);

    std::vector<std::uint8_t> m_pixels;
    std::uint32_t m_penX = 1, m_penY = 0, m_rowHeight = 1; // past the solid texel
};

// An image added to a Draw2d (addImage); 0 is none.
using ImageId = std::uint32_t;

// Draws one frame's 2D overlay: begin(), any number of rect()/border()/text()/image(), end().
class Draw2d {
public:
    // How many images one Draw2d holds: the HUD's icons are the spells it shows, a few dozen; the glue
    // screens' textures a few hundred.
    static constexpr std::uint32_t kMaxImages = 512;
    // The images replaceImage may have replaced within the frames in flight (their sets wait to be retired): the
    // minimap's four tiles at once, a few times over.
    static constexpr std::uint32_t kReplacedImages = 16;

    static std::expected<std::unique_ptr<Draw2d>, std::string> create(const gx::Device& device, vk::Format colorFormat);

    // Rasterises one size of `ttf` into the shared atlas. Add every font before build().
    std::expected<Font, std::string> addFont(std::span<const std::byte> ttf, float pixelSize);
    std::expected<Font, std::string> addFont(std::span<const std::byte> ttf, float pixelSize,
                                             GlyphAtlas::FontOptions options);
    // How much of the kSize x kSize glyph atlas the fonts added so far occupy (T-0389).
    [[nodiscard]] std::size_t glyphTexelsUsed() const { return m_glyphs.usedTexels(); }
    // Uploads the atlas: call once, after the last addFont(). Until then nothing is drawn.
    std::expected<void, std::string> build(gx::Uploader& uploader);
    // Forgets every font, so that addFont() and build() can make a new atlas (a resized window wants its fonts at
    // new pixel sizes). The Fonts handed out before are invalid; nothing is drawn until the next build(). The
    // atlas the frames in flight sample goes to the device's retire queue.
    std::expected<void, std::string> clearFonts();
    // Keeps `image` (RGBA or BC, any size, mipmapped or not) for image(). Its upload may still be
    // recorded in an uploader, which must be flushed before the end() that first draws it. Fails
    // once kMaxImages are held.
    std::expected<ImageId, std::string> addImage(gx::Image image);
    // Puts `image` in place of what `id` showed (the minimap's tiles as the player moves); the old image and its
    // descriptor sets go to the device's retire queue, as the frames in flight may still read them. Its upload
    // must be flushed before the next end(), as addImage's.
    std::expected<void, std::string> replaceImage(ImageId id, gx::Image image);

    // Hands the GPU objects to the device's retire queue, in the order they must be destroyed: the
    // frames already submitted may still read them (gx::Device::retire). Nothing draws afterwards.
    void release(const gx::Device& device);

    void begin(const gx::FrameContext& frame);
    void end();
    // Something else recorded at this point of the 2D layer, in order with the quads around it (a model frame's
    // 3D scene): end() calls it between the quads before and after, then binds the 2D state again. It may change
    // the viewport and scissor but must leave them as the full frame.
    using Recorder = std::function<void(const gx::FrameContext& frame)>;
    void record(Recorder recorder);

    void rect(Rect r, glm::vec4 color);
    // An outline of `thickness` pixels just inside `r`.
    void border(Rect r, float thickness, glm::vec4 color);
    // A solid fan: `points[0]` joined to each neighbouring pair after it (a polygon seen whole from its first point).
    void fan(std::span<const glm::vec2> points, glm::vec4 color);
    // A straight segment `thickness` pixels wide, centred on a..b.
    void line(glm::vec2 a, glm::vec2 b, float thickness, glm::vec4 color);
    // `x` is the left edge and `y` the top of the line.
    void text(const Font& font, float x, float y, std::string_view text, glm::vec4 color, float scale = 1.0f);
    // One line, centred in `box`.
    void centred(const Font& font, Rect box, std::string_view text, glm::vec4 color, float scale = 1.0f);
    // `image` stretched over `r`, its colours multiplied by `tint`. Nothing for ImageId 0.
    void image(Rect r, ImageId image, glm::vec4 tint = {1.0f, 1.0f, 1.0f, 1.0f});
    // How a quad is blended and sampled.
    struct QuadStyle {
        bool additive = false; // src*a + dst (a texture's ADD blend mode), else alpha blending
        bool repeat = false;   // texture coordinates past 0..1 wrap around (tiled textures)
    };
    // `image` (0: a solid quad) over `r`, the texture coordinates of its corners given top left, top
    // right, bottom right, bottom left.
    void image(Rect r, ImageId image, const std::array<glm::vec2, 4>& uv, glm::vec4 tint, QuadStyle style);
    // `image` over `r` (clamped), its texture coordinates from `uvMin` (top left) to `uvMax` (bottom right), its alpha
    // multiplied by `mask`'s at `maskMin`..`maskMax` (clamped): the minimap's tiles through its round mask. Nothing
    // without either image.
    void maskedImage(Rect r, ImageId image, glm::vec2 uvMin, glm::vec2 uvMax, ImageId mask, glm::vec2 maskMin,
                     glm::vec2 maskMax, glm::vec4 tint);
    // The same, with the four screen corners given explicitly (top left, top right, bottom right, bottom left)
    // and a texture/mask coordinate for each. A rotated minimap tile keeps its mask coordinates unrotated
    // (orig: Minimap_PlaceTileQuad @ 0x0057D5F0 computes them from the view before the view matrix turns).
    void maskedImage(const std::array<glm::vec2, 4>& corners, ImageId image, const std::array<glm::vec2, 4>& uv,
                     ImageId mask, const std::array<glm::vec2, 4>& maskUv, glm::vec4 tint);
    // One glyph of `font` with its pen at `x` on the baseline `baselineY` (pixels).
    void glyph(const Font& font, float x, float baselineY, char32_t c, glm::vec4 color);

    // A colour packed for the vertex buffer's R8G8B8A8 attribute: each channel rounded, clamped to a
    // byte and stored r lowest. Static, so the tests can pin it (T-0175).
    static std::uint32_t pack(glm::vec4 color);

    ~Draw2d() = default;
    Draw2d(const Draw2d&) = delete;
    Draw2d& operator=(const Draw2d&) = delete;
    Draw2d(Draw2d&&) = delete;
    Draw2d& operator=(Draw2d&&) = delete;

private:
    Draw2d() = default;

    struct Vertex {
        glm::vec2 position;
        glm::vec2 uv;
        std::uint32_t color;
        glm::vec2 maskUv{}; // a masked batch's mask coordinates
    };
    struct PushConstants {
        glm::vec2 extent;       // pixels, so the shader can go to clip space
        std::uint32_t rgba = 0; // 0: the atlas, whose R is coverage; 1: an image, whose texels are colours; 2: an
                                // image times its mask's alpha
    };
    // A run of vertices that sample the same texture: 0 the atlas, otherwise an image; with a mask, through it.
    struct Batch {
        ImageId image = 0;
        std::uint32_t first = 0;
        QuadStyle style;
        ImageId mask = 0;
        std::size_t recorder = kNoRecorder; ///< an index into m_recorders: a record() point, no quads
    };
    static constexpr std::size_t kNoRecorder = static_cast<std::size_t>(-1);
    struct ImageEntry {
        gx::Image image;
        vk::raii::DescriptorSet set{nullptr};
        vk::raii::DescriptorSet repeatSet{nullptr}; // the same image through the wrapping sampler
    };

    // An image's clamped and repeating descriptor sets.
    std::expected<ImageEntry, std::string> makeEntry(gx::Image image);
    // Starts a new batch when the next quads sample another texture, or blend or wrap otherwise, than
    // the last ones.
    void use(ImageId image) { use(image, QuadStyle{}); }
    void use(ImageId image, QuadStyle style, ImageId mask = 0);
    void quad(float x, float y, float w, float h, float u, float v, float uw, float vh, std::uint32_t color);
    // One batch's quads (vertices first..last), its textures bound.
    void drawBatch(const vk::raii::CommandBuffer& cmd, const Batch& batch, std::uint32_t last, glm::vec2 extent) const;
    // Any four corners (in order around the quad), solid.
    void quad(const std::array<glm::vec2, 4>& corners, std::uint32_t color);
    // A new atlas image and its descriptor set.
    std::expected<void, std::string> createAtlas();

    const gx::Device* m_device = nullptr; // a non-owning observer: the device outlives the Draw2d
    gx::Image m_atlas;                    // R8: every font's glyphs, plus an opaque texel at (0,0) for solid rects
    vk::raii::Sampler m_sampler{nullptr};
    vk::raii::Sampler m_repeatSampler{nullptr};
    vk::raii::DescriptorSetLayout m_setLayout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    vk::raii::DescriptorSet m_set{nullptr};
    vk::raii::DescriptorPool m_imagePool{nullptr}; // one set per image
    std::vector<ImageEntry> m_images;              // ImageId - 1
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    vk::raii::Pipeline m_additivePipeline{nullptr};
    std::array<gx::Buffer, gx::Renderer::kFramesInFlight> m_buffers;
    GlyphAtlas m_glyphs;
    std::vector<Vertex> m_vertices;
    std::vector<Batch> m_batches;      // this frame's, in drawing order
    std::vector<Recorder> m_recorders; // this frame's record() points
    const gx::FrameContext* m_frame = nullptr;
    bool m_built = false, m_overflowed = false;
};

} // namespace ow::ui
