#include "ow/ui/draw2d.hpp"

#include "ow/core/log.hpp"
#include "ow/core/utf8.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/pipelines.hpp"

#include "shaders/ui_frag.hpp"
#include "shaders/ui_vert.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace ow::ui {
namespace {

// The per-frame vertex buffers: the glue screens' busiest (the options panels) are ~2100 quads, three
// a glyph (T-0246), so 4096 is a ceiling with room (extra draws are dropped, not corrupt).
constexpr std::uint32_t kGlyphPadding = 1;
constexpr std::size_t kMaxVertices = 4096UZ * 6;

// FreeType handles, wrapped so no path leaks them (docs/STYLE.md: no naked resources).
struct FtLibrary {
    FT_Library handle = nullptr;
    FtLibrary() { FT_Init_FreeType(&handle); }
    ~FtLibrary() {
        if (handle != nullptr) {
            FT_Done_FreeType(handle);
        }
    }
    FtLibrary(const FtLibrary&) = delete;
    FtLibrary& operator=(const FtLibrary&) = delete;
    FtLibrary(FtLibrary&&) = delete;
    FtLibrary& operator=(FtLibrary&&) = delete;
};

struct FtFace {
    FT_Face handle = nullptr;
    FtFace() = default;
    ~FtFace() {
        if (handle != nullptr) {
            FT_Done_Face(handle);
        }
    }
    FtFace(const FtFace&) = delete;
    FtFace& operator=(const FtFace&) = delete;
    FtFace(FtFace&&) = delete;
    FtFace& operator=(FtFace&&) = delete;
};

// A FreeType bitmap's rows, `pitch` bytes apart (FT_PIXEL_MODE_GRAY: a byte a texel, top row first).
std::span<const std::uint8_t> bitmapBytes(const FT_Bitmap& bitmap) {
    return {bitmap.buffer, static_cast<std::size_t>(bitmap.pitch) * bitmap.rows};
}

// A glyph's bitmap grown by `pixels` texels on every side: at each texel, the coverage of the glyph
// drawn at every offset up to `pixels` away but (0,0), each over the others (1 - the product of what
// each leaves through).
std::vector<std::uint8_t> outlineBitmap(const FT_Bitmap& bitmap, int pixels) {
    const auto source = bitmapBytes(bitmap);
    const auto pitch = static_cast<std::size_t>(bitmap.pitch);
    const std::size_t w = bitmap.width;
    const std::size_t h = bitmap.rows;
    const auto grow = static_cast<std::size_t>(pixels);
    const std::size_t outW = w + (2 * grow);
    std::vector<float> through(outW * (h + (2 * grow)), 1.0f);
    for (std::size_t oy = 0; oy <= 2 * grow; ++oy) { // the offset plus `pixels`
        for (std::size_t ox = 0; ox <= 2 * grow; ++ox) {
            if (ox == grow && oy == grow) {
                continue;
            }
            for (std::size_t y = 0; y < h; ++y) {
                for (std::size_t x = 0; x < w; ++x) {
                    through[((y + oy) * outW) + x + ox] *=
                        1.0f - (static_cast<float>(source[(y * pitch) + x]) / 255.0f);
                }
            }
        }
    }
    std::vector<std::uint8_t> coverage(through.size());
    std::ranges::transform(through, coverage.begin(),
                           [](float t) { return static_cast<std::uint8_t>(std::lround((1.0f - t) * 255.0f)); });
    return coverage;
}

} // namespace

std::uint32_t Draw2d::pack(glm::vec4 color) {
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return byte(color.r) | byte(color.g) << 8 | byte(color.b) << 16 | byte(color.a) << 24;
}

const Font::Glyph* Font::glyph(char32_t c) const {
    if (c < m_ascii.size()) {
        return m_ascii[c].advance > 0.0f || m_ascii[c].w > 0.0f ? &m_ascii[c] : nullptr;
    }
    const auto it = m_other.find(c);
    return it == m_other.end() ? nullptr : &it->second;
}

bool Font::has(char32_t c) const { return glyph(c) != nullptr; }

float Font::width(std::string_view text, float scale) const {
    float total = 0.0f;
    for (std::size_t at = 0; at < text.size();) {
        const auto c = core::decodeUtf8(text, at);
        at += c.length;
        if (const Glyph* g = glyph(c.value)) {
            total += g->advance;
        }
    }
    return total * scale;
}

GlyphAtlas::GlyphAtlas() : m_pixels(static_cast<std::size_t>(kSize) * kSize, 0) {
    m_pixels[0] = 0xFF; // the opaque texel solid rects sample
}

bool GlyphAtlas::pack(std::uint32_t w, std::uint32_t h, std::uint32_t& outX, std::uint32_t& outY) {
    const std::uint32_t paddedW = w + kGlyphPadding;
    const std::uint32_t paddedH = h + kGlyphPadding;
    if (m_penX + paddedW > kSize) { // next shelf
        m_penX = 0;
        m_penY += m_rowHeight;
        m_rowHeight = 0;
    }
    if (m_penY + paddedH > kSize) {
        return false;
    }
    outX = m_penX;
    outY = m_penY;
    m_penX += paddedW;
    m_rowHeight = std::max(m_rowHeight, paddedH);
    return true;
}

std::expected<Font, std::string> GlyphAtlas::addFont(std::span<const std::byte> ttf, float pixelSize) {
    return addFont(ttf, pixelSize, FontOptions{});
}

std::expected<void, std::string> GlyphAtlas::placeBitmap(const FT_Bitmap& bitmap, int left, int top, int grow,
                                                         float pixelSize, Font::Glyph& glyph) {
    const std::uint32_t w = bitmap.width + 2 * static_cast<std::uint32_t>(grow);
    const std::uint32_t h = bitmap.rows + 2 * static_cast<std::uint32_t>(grow);
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    if (!pack(w, h, x, y)) {
        return std::unexpected(
            std::format("draw2d: the {} px glyphs do not fit the {}x{} atlas", pixelSize, kSize, kSize));
    }
    // The bitmap, or its outline, row by row into the atlas.
    std::vector<std::uint8_t> outline;
    std::span<const std::uint8_t> rows = bitmapBytes(bitmap);
    auto pitch = static_cast<std::size_t>(bitmap.pitch);
    if (grow > 0) {
        outline = outlineBitmap(bitmap, grow);
        rows = outline;
        pitch = w;
    }
    for (std::size_t row = 0; row < h; ++row) {
        std::ranges::copy(rows.subspan(row * pitch, w),
                          m_pixels.begin() + static_cast<std::ptrdiff_t>(((y + row) * kSize) + x));
    }
    constexpr float kAtlasSize = kSize;
    glyph.x = static_cast<float>(left - grow);
    glyph.y = -static_cast<float>(top + grow); // the pen sits on the baseline
    glyph.w = static_cast<float>(w);
    glyph.h = static_cast<float>(h);
    glyph.u = static_cast<float>(x) / kAtlasSize;
    glyph.v = static_cast<float>(y) / kAtlasSize;
    glyph.uw = glyph.w / kAtlasSize;
    glyph.vh = glyph.h / kAtlasSize;
    return {};
}

std::expected<Font, std::string> GlyphAtlas::addFont(std::span<const std::byte> ttf, float pixelSize,
                                                     FontOptions options) {
    if (ttf.empty()) {
        return std::unexpected("draw2d: the font file is empty");
    }
    FtLibrary const library;
    if (library.handle == nullptr) {
        return std::unexpected("draw2d: FT_Init_FreeType failed");
    }
    FtFace face;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) FreeType takes the font bytes as FT_Byte*
    if (FT_New_Memory_Face(library.handle, reinterpret_cast<const FT_Byte*>(ttf.data()),
                           static_cast<FT_Long>(ttf.size()), 0, &face.handle) != 0) {
        return std::unexpected("draw2d: FreeType cannot read the font");
    }
    if (FT_Set_Pixel_Sizes(face.handle, 0, static_cast<FT_UInt>(std::lround(pixelSize))) != 0) {
        return std::unexpected("draw2d: FreeType cannot set the pixel size");
    }

    Font font;
    font.m_pixelSize = pixelSize;
    font.m_ascent = static_cast<float>(face.handle->size->metrics.ascender) / 64.0f;
    font.m_lineHeight = static_cast<float>(face.handle->size->metrics.height) / 64.0f;
    std::vector<std::pair<char32_t, Font::Glyph>> other; // sorted for the flat_map below
    FT_UInt index = 0;
    for (FT_ULong c = FT_Get_First_Char(face.handle, &index); index != 0;
         c = FT_Get_Next_Char(face.handle, c, &index)) {
        if (c < 0x20 || c == 0x7F || c > options.lastChar) { // control codes draw nothing
            continue;
        }
        const FT_Int32 flags = FT_LOAD_RENDER | (options.hinted ? 0 : FT_LOAD_NO_HINTING);
        if (FT_Load_Glyph(face.handle, index, flags) != 0) {
            continue;
        }
        const auto* slot = face.handle->glyph;
        Font::Glyph glyph;
        glyph.advance = static_cast<float>(slot->advance.x) / 64.0f;
        if (slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && slot->bitmap.width != 0 && slot->bitmap.rows != 0) {
            if (auto placed = placeBitmap(slot->bitmap, slot->bitmap_left, slot->bitmap_top,
                                          std::max(options.outline, 0), pixelSize, glyph);
                !placed) {
                return std::unexpected(std::move(placed.error()));
            }
        }
        if (c < font.m_ascii.size()) {
            font.m_ascii[c] = glyph;
        } else {
            other.emplace_back(static_cast<char32_t>(c), glyph);
        }
    }
    std::ranges::sort(other, {}, &std::pair<char32_t, Font::Glyph>::first);
    for (auto& [c, glyph] : other) {
        font.m_other.emplace_hint(font.m_other.end(), c, glyph);
    }
    return font;
}

std::expected<std::unique_ptr<Draw2d>, std::string> Draw2d::create(const gx::Device& device,
                                                                   vk::Format colorFormat) try {
    std::unique_ptr<Draw2d> draw(new Draw2d());
    draw->m_device = &device;
    const auto& dev = device.device();
    draw->m_sampler = vk::raii::Sampler(dev, vk::SamplerCreateInfo{
                                                 .magFilter = vk::Filter::eLinear,
                                                 .minFilter = vk::Filter::eLinear,
                                                 .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                                 .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                                 .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                                 .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                                 .maxLod = vk::LodClampNone,
                                             }); // icons are mipmapped
    draw->m_repeatSampler = vk::raii::Sampler(dev, vk::SamplerCreateInfo{
                                                       .magFilter = vk::Filter::eLinear,
                                                       .minFilter = vk::Filter::eLinear,
                                                       .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                                       .addressModeU = vk::SamplerAddressMode::eRepeat,
                                                       .addressModeV = vk::SamplerAddressMode::eRepeat,
                                                       .addressModeW = vk::SamplerAddressMode::eRepeat,
                                                       .maxLod = vk::LodClampNone,
                                                   });
    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
    };
    draw->m_setLayout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &binding});
    // Clamped and repeating sets for every image, and the replaced images' sets until they are retired.
    constexpr std::uint32_t kImageSets = 2 * (kMaxImages + kReplacedImages);
    const vk::DescriptorPoolSize imageSize{
        .type = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = kImageSets,
    };
    draw->m_imagePool = vk::raii::DescriptorPool(dev, {
                                                          .flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                          .maxSets = kImageSets,
                                                          .poolSizeCount = 1,
                                                          .pPoolSizes = &imageSize,
                                                      });
    if (auto atlas = draw->createAtlas(); !atlas) {
        return std::unexpected(atlas.error());
    }
    const vk::DescriptorSetLayout layout = *draw->m_setLayout;

    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
        .size = sizeof(PushConstants),
    };
    const std::array setLayouts{layout, layout}; // set 1: a masked batch's mask (else the atlas, unread)
    draw->m_layout = vk::raii::PipelineLayout(dev, {
                                                       .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                       .pSetLayouts = setLayouts.data(),
                                                       .pushConstantRangeCount = 1,
                                                       .pPushConstantRanges = &push,
                                                   });
    const std::array bindings = {
        vk::VertexInputBindingDescription{
            .binding = 0,
            .stride = sizeof(Vertex),
            .inputRate = vk::VertexInputRate::eVertex,
        },
    };
    const std::array attributes = {
        vk::VertexInputAttributeDescription{
            .location = 0,
            .binding = 0,
            .format = vk::Format::eR32G32Sfloat,
            .offset = offsetof(Vertex, position),
        },
        vk::VertexInputAttributeDescription{
            .location = 1,
            .binding = 0,
            .format = vk::Format::eR32G32Sfloat,
            .offset = offsetof(Vertex, uv),
        },
        vk::VertexInputAttributeDescription{
            .location = 2,
            .binding = 0,
            .format = vk::Format::eR8G8B8A8Unorm,
            .offset = offsetof(Vertex, color),
        },
        vk::VertexInputAttributeDescription{
            .location = 3,
            .binding = 0,
            .format = vk::Format::eR32G32Sfloat,
            .offset = offsetof(Vertex, maskUv),
        },
    };
    // With the scene's depth attachment but no depth test or write: the overlay always wins.
    for (const auto blend : {gx::BlendKind::Alpha, gx::BlendKind::Additive}) {
        (blend == gx::BlendKind::Alpha ? draw->m_pipeline : draw->m_additivePipeline) =
            gx::createMeshPipeline(dev, {
                                            .vertexShader = kUiVert,
                                            .fragmentShader = kUiFrag,
                                            .bindings = bindings,
                                            .attributes = attributes,
                                            .layout = *draw->m_layout,
                                            .colorFormat = colorFormat,
                                            .depthFormat = gx::Renderer::kDepthFormat,
                                            .blend = blend,
                                            .depthTest = false,
                                        });
    }
    for (auto& buffer : draw->m_buffers) {
        auto created =
            gx::Buffer::create(device, kMaxVertices * sizeof(Vertex), vk::BufferUsageFlagBits::eVertexBuffer, true);
        if (!created) {
            return std::unexpected("draw2d: vertex buffer: " + created.error());
        }
        buffer = std::move(*created);
    }
    return draw;
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("draw2d: {}", e.what()));
}

std::expected<Font, std::string> Draw2d::addFont(std::span<const std::byte> ttf, float pixelSize) {
    return addFont(ttf, pixelSize, GlyphAtlas::FontOptions{});
}

std::expected<void, std::string> Draw2d::createAtlas() try {
    auto atlas = gx::Image::create(
        *m_device, {.format = vk::Format::eR8Unorm, .width = GlyphAtlas::kSize, .height = GlyphAtlas::kSize});
    if (!atlas) {
        return std::unexpected("draw2d: atlas: " + atlas.error());
    }
    m_atlas = std::move(*atlas);
    const auto& dev = m_device->device();
    const vk::DescriptorPoolSize size{.type = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = 1};
    m_pool = vk::raii::DescriptorPool(dev, {
                                               .flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                               .maxSets = 1,
                                               .poolSizeCount = 1,
                                               .pPoolSizes = &size,
                                           });
    const vk::DescriptorSetLayout layout = *m_setLayout;
    m_set = std::move(
        vk::raii::DescriptorSets(dev, {.descriptorPool = *m_pool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);
    const vk::DescriptorImageInfo info{
        .sampler = *m_sampler,
        .imageView = m_atlas.view(),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    dev.updateDescriptorSets(
        vk::WriteDescriptorSet{
            .dstSet = *m_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &info,
        },
        {});
    return {};
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("draw2d: atlas: {}", e.what()));
}

std::expected<void, std::string> Draw2d::clearFonts() {
    m_glyphs = GlyphAtlas();
    if (!m_built) {
        return {};
    }
    m_built = false;
    // The frames in flight still sample the old atlas: it goes to the retire queue (the set before its pool)
    // and the next build() uploads into a new one.
    m_device->retire(std::move(m_set));
    m_device->retire(std::move(m_pool));
    m_device->retire(std::move(m_atlas));
    return createAtlas();
}

std::expected<Font, std::string> Draw2d::addFont(std::span<const std::byte> ttf, float pixelSize,
                                                 GlyphAtlas::FontOptions options) {
    if (m_built) {
        return std::unexpected("draw2d: the atlas is already built");
    }
    return m_glyphs.addFont(ttf, pixelSize, options);
}

std::expected<void, std::string> Draw2d::build(gx::Uploader& uploader) {
    if (m_built) {
        return {};
    }
    const auto pixels = m_glyphs.pixels();
    const gx::Uploader::Region region{.offset = 0, .size = pixels.size()};
    uploader.upload(m_atlas, pixels, std::span(&region, 1));
    uploader.flush();
    if (!uploader.ok()) {
        return std::unexpected("draw2d: atlas upload: " + uploader.error());
    }
    m_built = true;
    return {};
}

std::expected<ImageId, std::string> Draw2d::addImage(gx::Image image) {
    if (!image) {
        return std::unexpected("draw2d: no image");
    }
    if (m_images.size() >= kMaxImages) {
        return std::unexpected(std::format("draw2d: over {} images", kMaxImages));
    }
    auto entry = makeEntry(std::move(image));
    if (!entry) {
        return std::unexpected(entry.error());
    }
    m_images.push_back(std::move(*entry));
    return static_cast<ImageId>(m_images.size());
}

std::expected<void, std::string> Draw2d::replaceImage(ImageId id, gx::Image image) {
    if (!image) {
        return std::unexpected("draw2d: no image");
    }
    if (id == 0 || id > m_images.size()) {
        return std::unexpected(std::format("draw2d: no image {}", id));
    }
    auto entry = makeEntry(std::move(image));
    if (!entry) {
        return std::unexpected(entry.error());
    }
    ImageEntry& old = m_images[id - 1];
    m_device->retire(std::move(old.set)); // the sets refer to the image: first
    m_device->retire(std::move(old.repeatSet));
    m_device->retire(std::move(old.image));
    old = std::move(*entry);
    return {};
}

std::expected<Draw2d::ImageEntry, std::string> Draw2d::makeEntry(gx::Image image) try {
    const auto& dev = m_device->device();
    const vk::DescriptorSetLayout layout = *m_setLayout;
    ImageEntry entry{.image = std::move(image), .set = {nullptr}, .repeatSet = {nullptr}};
    for (const bool repeat : {false, true}) {
        auto& set = repeat ? entry.repeatSet : entry.set;
        set = std::move(vk::raii::DescriptorSets(
            dev, {.descriptorPool = *m_imagePool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);
        const vk::DescriptorImageInfo info{
            .sampler = repeat ? *m_repeatSampler : *m_sampler,
            .imageView = entry.image.view(),
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        dev.updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet = *set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &info,
            },
            {});
    }
    return entry;
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("draw2d: image: {}", e.what()));
}

void Draw2d::release(const gx::Device& device) {
    m_built = false;
    if (!m_atlas) {
        return; // never built
    }
    device.retire(std::move(m_set)); // refers to the pool and the layout: first
    for (auto& entry : m_images) {
        device.retire(std::move(entry));
    }
    m_images.clear();
    device.retire(std::move(m_pool));
    device.retire(std::move(m_imagePool));
    device.retire(std::move(m_pipeline)); // refers to the layout
    device.retire(std::move(m_additivePipeline));
    device.retire(std::move(m_layout));
    device.retire(std::move(m_setLayout));
    device.retire(std::move(m_sampler));
    device.retire(std::move(m_repeatSampler));
    for (auto& buffer : m_buffers) {
        device.retire(std::move(buffer));
    }
    device.retire(std::move(m_atlas));
}

void Draw2d::begin(const gx::FrameContext& frame) {
    m_frame = &frame;
    m_vertices.clear();
    m_batches.clear();
    m_recorders.clear();
}

void Draw2d::record(Recorder recorder) {
    Batch batch;
    batch.first = static_cast<std::uint32_t>(m_vertices.size());
    batch.recorder = m_recorders.size();
    m_batches.push_back(batch);
    m_recorders.push_back(std::move(recorder));
}

void Draw2d::use(ImageId image, QuadStyle style, ImageId mask) {
    if (image == 0) {
        style.repeat = false; // the atlas is always clamped
    }
    if (m_batches.empty() || m_batches.back().recorder != kNoRecorder || m_batches.back().image != image ||
        m_batches.back().style.additive != style.additive || m_batches.back().style.repeat != style.repeat ||
        m_batches.back().mask != mask) {
        m_batches.push_back(
            {.image = image, .first = static_cast<std::uint32_t>(m_vertices.size()), .style = style, .mask = mask});
    }
}

void Draw2d::rect(Rect r, glm::vec4 color) {
    use(0);
    // A zero-size UV rect samples one texel everywhere: the opaque texel at (0,0) of the atlas.
    quad(r.x, r.y, r.w, r.h, GlyphAtlas::solidUv().x, GlyphAtlas::solidUv().y, 0.0f, 0.0f, pack(color));
}

void Draw2d::border(Rect r, float thickness, glm::vec4 color) {
    rect({.x = r.x, .y = r.y, .w = r.w, .h = thickness}, color);
    rect({.x = r.x, .y = r.y + r.h - thickness, .w = r.w, .h = thickness}, color);
    rect({.x = r.x, .y = r.y + thickness, .w = thickness, .h = r.h - 2 * thickness}, color);
    rect({.x = r.x + r.w - thickness, .y = r.y + thickness, .w = thickness, .h = r.h - 2 * thickness}, color);
}

void Draw2d::fan(std::span<const glm::vec2> points, glm::vec4 color) {
    if (points.size() < 3) {
        return;
    }
    use(0);
    const std::uint32_t packed = pack(color);
    for (std::size_t i = 1; i + 1 < points.size(); ++i) {
        quad({points[0], points[i], points[i + 1], points[i + 1]}, packed); // a triangle: the last corner twice
    }
}

void Draw2d::line(glm::vec2 a, glm::vec2 b, float thickness, glm::vec4 color) {
    const glm::vec2 along = b - a;
    const float length = glm::length(along);
    if (length <= 0.0f) {
        return;
    }
    use(0);
    const glm::vec2 side = glm::vec2(-along.y, along.x) * (thickness * 0.5f / length);
    quad({a + side, b + side, b - side, a - side}, pack(color));
}

void Draw2d::text(const Font& font, float x, float y, std::string_view text, glm::vec4 color, float scale) {
    use(0);
    const std::uint32_t packed = pack(color);
    const float baseline = y + font.m_ascent * scale;
    for (std::size_t at = 0; at < text.size();) {
        const auto c = core::decodeUtf8(text, at);
        at += c.length;
        const Font::Glyph* glyph = font.glyph(c.value);
        if (glyph == nullptr) {
            continue;
        }
        if (glyph->w > 0.0f) {
            quad(x + glyph->x * scale, baseline + glyph->y * scale, glyph->w * scale, glyph->h * scale, glyph->u,
                 glyph->v, glyph->uw, glyph->vh, packed);
        }
        x += glyph->advance * scale;
    }
}

void Draw2d::centred(const Font& font, Rect box, std::string_view text, glm::vec4 color, float scale) {
    const float x = box.x + (box.w - font.width(text, scale)) * 0.5f;
    const float y = box.y + (box.h - font.lineHeight() * scale) * 0.5f;
    this->text(font, x, y, text, color, scale);
}

void Draw2d::image(Rect r, ImageId image, glm::vec4 tint) {
    if (image == 0 || image > m_images.size()) {
        return;
    }
    use(image);
    quad(r.x, r.y, r.w, r.h, 0.0f, 0.0f, 1.0f, 1.0f, pack(tint));
}

void Draw2d::image(Rect r, ImageId image, const std::array<glm::vec2, 4>& uv, glm::vec4 tint, QuadStyle style) {
    if (image > m_images.size()) {
        return;
    }
    use(image, style);
    if (m_vertices.size() + 6 > kMaxVertices) {
        if (!m_overflowed) {
            log::warn("draw2d: over {} quads in one frame; the rest are dropped", kMaxVertices / 6);
        }
        m_overflowed = true;
        return;
    }
    const std::uint32_t color = pack(tint);
    const std::array<glm::vec2, 4> corners{
        glm::vec2{r.x, r.y},
        glm::vec2{r.x + r.w, r.y},
        glm::vec2{r.x + r.w, r.y + r.h},
        glm::vec2{r.x, r.y + r.h},
    };
    const glm::vec2 solid = GlyphAtlas::solidUv();
    for (const std::size_t i : {0u, 1u, 2u, 0u, 2u, 3u}) {
        m_vertices.push_back(Vertex{.position = corners.at(i), .uv = image == 0 ? solid : uv.at(i), .color = color});
    }
}

void Draw2d::maskedImage(Rect r, ImageId image, glm::vec2 uvMin, glm::vec2 uvMax, ImageId mask, glm::vec2 maskMin,
                         glm::vec2 maskMax, glm::vec4 tint) {
    const std::array<glm::vec2, 4> fractions{
        glm::vec2{0.0f, 0.0f},
        glm::vec2{1.0f, 0.0f},
        glm::vec2{1.0f, 1.0f},
        glm::vec2{0.0f, 1.0f},
    };
    std::array<glm::vec2, 4> uv{};
    std::array<glm::vec2, 4> maskUv{};
    std::array<glm::vec2, 4> corners{};
    for (std::size_t i = 0; i < fractions.size(); ++i) {
        uv.at(i) = glm::mix(uvMin, uvMax, fractions.at(i));
        maskUv.at(i) = glm::mix(maskMin, maskMax, fractions.at(i));
        corners.at(i) = {r.x + fractions.at(i).x * r.w, r.y + fractions.at(i).y * r.h};
    }
    maskedImage(corners, image, uv, mask, maskUv, tint);
}

void Draw2d::maskedImage(const std::array<glm::vec2, 4>& corners, ImageId image, const std::array<glm::vec2, 4>& uv,
                         ImageId mask, const std::array<glm::vec2, 4>& maskUv, glm::vec4 tint) {
    if (image == 0 || image > m_images.size() || mask == 0 || mask > m_images.size()) {
        return;
    }
    use(image, QuadStyle(), mask);
    if (m_vertices.size() + 6 > kMaxVertices) {
        if (!m_overflowed) {
            log::warn("draw2d: over {} quads in one frame; the rest are dropped", kMaxVertices / 6);
        }
        m_overflowed = true;
        return;
    }
    const std::uint32_t color = pack(tint);
    for (const std::size_t i : {0u, 1u, 2u, 0u, 2u, 3u}) {
        m_vertices.push_back(Vertex{.position = corners.at(i), .uv = uv.at(i), .color = color, .maskUv = maskUv.at(i)});
    }
}

void Draw2d::glyph(const Font& font, float x, float baselineY, char32_t c, glm::vec4 color) {
    const Font::Glyph* g = font.glyph(c);
    if (g == nullptr || g->w <= 0.0f) {
        return;
    }
    use(0);
    quad(x + g->x, baselineY + g->y, g->w, g->h, g->u, g->v, g->uw, g->vh, pack(color));
}

void Draw2d::quad(float x, float y, float w, float h, float u, float v, float uw, float vh, std::uint32_t color) {
    if (m_vertices.size() + 6 > kMaxVertices) {
        if (!m_overflowed) {
            log::warn("draw2d: over {} quads in one frame; the rest are dropped", kMaxVertices / 6);
        }
        m_overflowed = true;
        return;
    }
    const Vertex a{.position = {x, y}, .uv = {u, v}, .color = color};
    const Vertex b{.position = {x + w, y}, .uv = {u + uw, v}, .color = color};
    const Vertex c{.position = {x + w, y + h}, .uv = {u + uw, v + vh}, .color = color};
    const Vertex d{.position = {x, y + h}, .uv = {u, v + vh}, .color = color};
    for (const Vertex* v4 : {&a, &b, &c, &a, &c, &d}) {
        m_vertices.push_back(*v4);
    }
}

void Draw2d::quad(const std::array<glm::vec2, 4>& corners, std::uint32_t color) {
    if (m_vertices.size() + 6 > kMaxVertices) {
        if (!m_overflowed) {
            log::warn("draw2d: over {} quads in one frame; the rest are dropped", kMaxVertices / 6);
        }
        m_overflowed = true;
        return;
    }
    const glm::vec2 solid = GlyphAtlas::solidUv(); // see rect()
    for (const std::size_t i : {0u, 1u, 2u, 0u, 2u, 3u}) {
        m_vertices.push_back(Vertex{.position = corners[i], .uv = solid, .color = color});
    }
}

void Draw2d::end() {
    if (!m_built || m_frame == nullptr || m_batches.empty()) {
        return;
    }
    const gx::FrameContext& frame = *m_frame;
    auto const& buffer = m_buffers[frame.frameSlot];
    if (buffer.size() < m_vertices.size() * sizeof(Vertex)) {
        return; // create() sizes it; never smaller
    }
    if (!m_vertices.empty()) {
        std::memcpy(buffer.mapped().data(), m_vertices.data(), m_vertices.size() * sizeof(Vertex));
    }

    const auto& cmd = frame.cmd;
    cmd.bindVertexBuffers(0, {buffer.handle()}, {0});
    bool additive = false;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    const glm::vec2 extent(static_cast<float>(frame.extent.width), static_cast<float>(frame.extent.height));
    const auto total = static_cast<std::uint32_t>(m_vertices.size());
    for (std::size_t i = 0; i < m_batches.size(); ++i) {
        const Batch& batch = m_batches[i];
        if (batch.recorder != kNoRecorder) {
            m_recorders[batch.recorder](frame);
            cmd.bindVertexBuffers(0, {buffer.handle()}, {0});
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
            additive = false;
            continue;
        }
        const std::uint32_t last = i + 1 < m_batches.size() ? m_batches[i + 1].first : total;
        if (last == batch.first) {
            continue; // its quads were dropped (over kMaxVertices)
        }
        if (batch.style.additive != additive) {
            additive = batch.style.additive;
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, additive ? *m_additivePipeline : *m_pipeline);
        }
        drawBatch(cmd, batch, last, extent);
    }
}

void Draw2d::drawBatch(const vk::raii::CommandBuffer& cmd, const Batch& batch, std::uint32_t last,
                       glm::vec2 extent) const {
    vk::DescriptorSet set = *m_set;
    if (batch.image != 0) {
        const ImageEntry& entry = m_images[batch.image - 1];
        set = batch.style.repeat ? *entry.repeatSet : *entry.set;
    }
    const vk::DescriptorSet maskSet = batch.mask != 0 ? *m_images[batch.mask - 1].set : *m_set;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0, {set, maskSet}, {});
    std::uint32_t rgba = 0; // the atlas
    if (batch.image != 0) {
        rgba = batch.mask != 0 ? 2u : 1u;
    }
    const PushConstants push{.extent = extent, .rgba = rgba};
    cmd.pushConstants<PushConstants>(*m_layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                     0, push);
    cmd.draw(last - batch.first, 1, batch.first, 0);
}

} // namespace ow::ui
