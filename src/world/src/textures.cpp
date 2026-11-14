#include "ow/world/textures.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/decode.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/model_prep.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace ow::world {

namespace detail {

// BC format for a DXT-encoded BLP, or Undefined if it must be decoded on the CPU.
vk::Format bcFormat(const formats::BlpFile& blp) {
    if (blp.encoding() != formats::BlpEncoding::Dxt) {
        return vk::Format::eUndefined;
    }
    switch (blp.dxtFormat()) {
    case formats::BlpPixelFormat::Dxt1: return vk::Format::eBc1RgbaUnormBlock;
    case formats::BlpPixelFormat::Dxt3: return vk::Format::eBc2UnormBlock;
    case formats::BlpPixelFormat::Dxt5: return vk::Format::eBc3UnormBlock;
    default: return vk::Format::eUndefined;
    }
}

} // namespace detail

std::string specularPath(std::string_view path) {
    constexpr std::string_view kExtension = ".blp";
    if (path.size() >= kExtension.size() &&
        core::toLowerAscii(path.substr(path.size() - kExtension.size())) == kExtension) {
        return std::string(path.substr(0, path.size() - kExtension.size())) + "_s.blp";
    }
    return std::string(path) + "_s.blp";
}

std::expected<std::unique_ptr<TextureCache>, std::string> TextureCache::create(const gx::Device& device,
                                                                               const vfs::FileSystem& fs) {
    auto cache = std::unique_ptr<TextureCache>(new TextureCache(device, fs));
    const auto& dev = device.device();
    const bool aniso = device.physicalDevice().getFeatures().samplerAnisotropy != 0u;
    for (std::size_t m = 0; m < cache->m_samplers.size(); ++m) {
        const auto u = ((m & 1) != 0u) ? vk::SamplerAddressMode::eClampToEdge : vk::SamplerAddressMode::eRepeat;
        const auto v = ((m & 2) != 0u) ? vk::SamplerAddressMode::eClampToEdge : vk::SamplerAddressMode::eRepeat;
        cache->m_samplers[m] = vk::raii::Sampler(dev, vk::SamplerCreateInfo{
                                                          .magFilter = vk::Filter::eLinear,
                                                          .minFilter = vk::Filter::eLinear,
                                                          .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                                          .addressModeU = u,
                                                          .addressModeV = v,
                                                          .addressModeW = vk::SamplerAddressMode::eRepeat,
                                                          .anisotropyEnable = static_cast<vk::Bool32>(aniso),
                                                          .maxAnisotropy = aniso ? 16.0f : 1.0f,
                                                          .maxLod = vk::LodClampNone,
                                                      });
    }

    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = kSlots,
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
    };
    const vk::DescriptorBindingFlags bindingFlags =
        vk::DescriptorBindingFlagBits::ePartiallyBound | vk::DescriptorBindingFlagBits::eUpdateAfterBind;
    const vk::DescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{.bindingCount = 1, .pBindingFlags = &bindingFlags};
    cache->m_layout =
        vk::raii::DescriptorSetLayout(dev, {
                                               .pNext = &flagsInfo,
                                               .flags = vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool,
                                               .bindingCount = 1,
                                               .pBindings = &binding,
                                           });
    const vk::DescriptorPoolSize size{.type = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = kSlots};
    cache->m_pool = vk::raii::DescriptorPool(dev, {
                                                      .flags = vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind |
                                                               vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                      .maxSets = 1,
                                                      .poolSizeCount = 1,
                                                      .pPoolSizes = &size,
                                                  });
    const vk::DescriptorSetLayout layout = *cache->m_layout;
    cache->m_set = std::move(vk::raii::DescriptorSets(
        dev, {.descriptorPool = *cache->m_pool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);

    // Slot 0: 1x1 magenta fallback (uploaded synchronously so slot 0 is always valid).
    auto fallback = gx::Image::create(device, gx::ImageDesc{.format = vk::Format::eR8G8B8A8Unorm});
    if (!fallback) {
        return std::unexpected(std::format("fallback image: {}", fallback.error()));
    }
    auto fallbackOwned = std::make_unique<gx::Image>(std::move(*fallback));
    gx::Uploader uploader(device);
    static constexpr std::array<std::uint8_t, 4> kMagenta{255, 0, 255, 255};
    const gx::Uploader::Region region{.mip = 0, .layer = 0, .offset = 0, .size = 4};
    uploader.upload(*fallbackOwned, std::span(kMagenta), std::span(&region, 1));
    if (!uploader.ok()) {
        return std::unexpected(std::format("fallback upload: {}", uploader.error()));
    }
    uploader.flush();
    cache->m_nextSlot = 1;
    cache->m_slotKeys.resize(1);
    cache->writeSlot(kFallbackSlot, *fallbackOwned, SamplerMode::Repeat);
    cache->m_images.emplace("", Image{.image = std::move(fallbackOwned), .slots = 1});
    return cache;
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
// NOLINTNEXTLINE(bugprone-exception-escape) only the warning's formatting can throw (out of memory)
TextureCache::~TextureCache() {
    if (const auto held = m_residency.size() - m_residency.idleCount(); held != 0) {
        log::warn("texture: {} slots still held when the cache goes", held);
    }
    m_set = vk::raii::DescriptorSet(nullptr); // before the pool
}

TextureRef& TextureRef::operator=(TextureRef&& other) noexcept {
    if (this != &other) {
        reset();
        m_cache = std::exchange(other.m_cache, nullptr);
        m_slot = std::exchange(other.m_slot, 0);
    }
    return *this;
}

void TextureRef::reset() {
    if (m_cache != nullptr) {
        m_cache->release(m_slot);
    }
    m_cache = nullptr;
    m_slot = 0;
}

void TextureCache::writeSlot(std::uint32_t slot, const gx::Image& image, SamplerMode mode) {
    const vk::DescriptorImageInfo info{
        .sampler = *m_samplers[static_cast<std::size_t>(mode)],
        .imageView = image.view(),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    m_device.device().updateDescriptorSets(
        vk::WriteDescriptorSet{
            .dstSet = *m_set,
            .dstBinding = 0,
            .dstArrayElement = slot,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &info,
        },
        {});
}

std::expected<DecodedTexture, std::string> decodeBlp(const vfs::FileSystem& fs, std::string_view path) {
    auto bytes = fs.read(path);
    if (!bytes) {
        return std::unexpected(std::string("not found"));
    }
    auto blp = formats::BlpFile::parse(*bytes);
    if (!blp) {
        return std::unexpected(std::string(formats::describe(blp.error())));
    }
    const auto levels = static_cast<std::uint32_t>(blp->levelCount());
    DecodedTexture out{
        .format = detail::bcFormat(*blp),
        .width = blp->width(),
        .height = blp->height(),
        .data = {},
        .regions = {},
    };
    if (out.format != vk::Format::eUndefined) {
        for (std::uint32_t l = 0; l < levels; ++l) {
            auto mip = blp->mipData(l);
            if (!mip) {
                break;
            }
            out.regions.push_back({.mip = l, .layer = 0, .offset = out.data.size(), .size = mip->size()});
            out.data.insert(out.data.end(), mip->begin(), mip->end());
        }
    } else {
        out.format = vk::Format::eR8G8B8A8Unorm;
        for (std::uint32_t l = 0; l < levels; ++l) {
            auto img = formats::decodeMip(*blp, l);
            if (!img) {
                break;
            }
            out.regions.push_back({.mip = l, .layer = 0, .offset = out.data.size(), .size = img->pixels.size()});
            out.data.insert(out.data.end(), img->pixels.begin(), img->pixels.end());
        }
    }
    if (out.regions.empty()) {
        return std::unexpected(std::string("no decodable mip levels"));
    }
    return out;
}

namespace {
std::expected<gx::Image, std::string> uploadTexture(const gx::Device& device, const DecodedTexture& texture,
                                                    gx::Uploader& uploader) {
    auto image = gx::Image::create(device, gx::ImageDesc{
                                               .format = texture.format,
                                               .width = texture.width,
                                               .height = texture.height,
                                               .mipLevels = static_cast<std::uint32_t>(texture.regions.size()),
                                           });
    if (!image) {
        return std::unexpected("allocation failed: " + image.error());
    }
    uploader.upload(*image, texture.data, texture.regions);
    if (!uploader.ok()) {
        return std::unexpected("upload failed: " + uploader.error());
    }
    return std::move(*image);
}
} // namespace

std::expected<gx::Image, std::string> loadBlpImage(const gx::Device& device, const vfs::FileSystem& fs,
                                                   std::string_view path, gx::Uploader& uploader) {
    auto texture = decodeBlp(fs, path);
    if (!texture) {
        return std::unexpected(texture.error());
    }
    return uploadTexture(device, *texture, uploader);
}

const gx::Image* TextureCache::load(const std::string& key, gx::Uploader& uploader) {
    if (auto const it = m_images.find(key); it != m_images.end()) {
        return it->second.image.get();
    }
    // The streaming thread may have decoded it already (TileAssets); otherwise decode it here.
    auto decoded = (m_assets != nullptr) ? TileAssets::take(m_assets->textures, key) : std::nullopt;
    if (!decoded) {
        log::debug("texture: {} decoded on the main thread", key);
        decoded = decodeBlp(m_fs, key);
    }
    auto image = *decoded ? uploadTexture(m_device, **decoded, uploader)
                          : std::expected<gx::Image, std::string>(std::unexpected(decoded->error()));
    if (!image) {
        log::warn("texture: {}: {}", key, image.error());
        // acquire() keeps the fallback in this slot for good; streaming stops decoding it too.
        if (m_resident != nullptr) {
            m_resident->fail(key);
        }
        return nullptr;
    }
    auto owned = std::make_unique<gx::Image>(std::move(*image));
    if (m_resident != nullptr) {
        m_resident->add(key);
    }
    return m_images.emplace(key, Image{.image = std::move(owned), .slots = 0}).first->second.image.get();
}

namespace {
std::string slotKeyOf(const std::string& imageKey, SamplerMode mode) {
    return imageKey + '|' + static_cast<char>('0' + static_cast<int>(mode));
}
} // namespace

TextureRef TextureCache::find(const std::string& slotKey) {
    const auto it = m_slots.find(slotKey);
    if (it == m_slots.end() || it->second == kFallbackSlot) {
        return {};
    }
    m_residency.acquire(it->second);
    return {this, it->second};
}

TextureRef TextureCache::acquire(std::string_view path, gx::Uploader& uploader, SamplerMode mode) {
    const auto key = core::toLowerAscii(path);
    const auto slotKey = slotKeyOf(key, mode);
    if (m_slots.contains(slotKey)) {
        return find(slotKey);
    }
    if (key.empty() || (load(key, uploader) == nullptr)) {
        m_slots.emplace(slotKey, kFallbackSlot); // not retried
        return {};
    }
    return slotFor(slotKey, key, mode);
}

TextureRef TextureCache::acquireSpecular(std::string_view path, gx::Uploader& uploader, SamplerMode mode) {
    const std::string specular = specularPath(path);
    // The client has no fallback: it loads only the _s name (orig: CMapArea_LoadTileTexture
    // 0x007D6980), and a failed load leaves the layer with a null texture, whose look is unmeasured.
    // Ours falls back to the plain texture (DXT1 alpha 1.0, so a full-strength highlight). Unreachable
    // on screen in 12340 (T-0116, `owtool adt textures`): the one playable use, Generic\WaterBlue.blp
    // on Northrend_30_18 chunk (3,10), has an all-zero alpha map; the rest are on EmeraldDream and
    // development_nonweighted. MTXF & 1 (keep the plain texture) is not read: in 12340 it marks only
    // textures with no _s sibling, which this fallback already handles the same way.
    if (specular != path && m_fs.exists(specular)) {
        return acquire(specular, uploader, mode);
    }
    return acquire(path, uploader, mode);
}

namespace {

// The next mip level: half the size (at least 1), each texel the rounded mean of a 2x2 box (edges clamped).
formats::Image halved(const formats::Image& level) {
    auto next = formats::Image::create(std::max(1u, level.width / 2), std::max(1u, level.height / 2));
    for (std::uint32_t y = 0; y < next.height; ++y) {
        const auto y0 = std::min(y * 2, level.height - 1);
        const auto y1 = std::min(y * 2 + 1, level.height - 1);
        for (std::uint32_t x = 0; x < next.width; ++x) {
            const auto x0 = std::min(x * 2, level.width - 1);
            const auto x1 = std::min(x * 2 + 1, level.width - 1);
            for (int k = 0; k < 4; ++k) {
                const unsigned sum =
                    level.pixel(x0, y0)[k] + level.pixel(x1, y0)[k] + level.pixel(x0, y1)[k] + level.pixel(x1, y1)[k];
                next.pixel(x, y)[k] = static_cast<std::uint8_t>((sum + 2) / 4);
            }
        }
    }
    return next;
}

} // namespace

TextureRef TextureCache::acquire(std::string_view key, const std::function<formats::Image()>& make,
                                 gx::Uploader& uploader, SamplerMode mode) {
    const std::string imageKey = "generated:" + std::string(key);
    const auto slotKey = slotKeyOf(imageKey, mode);
    if (m_slots.contains(slotKey)) {
        return find(slotKey);
    }
    if (!m_images.contains(imageKey)) {
        // A worker may have made it already (TileAssets::images, World::requestUnit).
        auto made = (m_assets != nullptr) ? TileAssets::take(m_assets->images, std::string(key)) : std::nullopt;
        auto rgba = made ? std::move(*made) : make();
        if (rgba.empty()) {
            m_slots.emplace(slotKey, kFallbackSlot); // not retried
            return {};
        }
        // Box-filtered mip chain, level 0 first.
        const std::uint32_t width = rgba.width;
        const std::uint32_t height = rgba.height;
        std::vector<std::uint8_t> data;
        std::vector<gx::Uploader::Region> regions;
        formats::Image level = std::move(rgba);
        for (std::uint32_t l = 0;; ++l) {
            regions.push_back({.mip = l, .layer = 0, .offset = data.size(), .size = level.pixels.size()});
            data.insert(data.end(), level.pixels.begin(), level.pixels.end());
            if (level.width == 1 && level.height == 1) {
                break;
            }
            level = halved(level);
        }
        auto img = gx::Image::create(m_device, gx::ImageDesc{
                                                   .format = vk::Format::eR8G8B8A8Unorm,
                                                   .width = width,
                                                   .height = height,
                                                   .mipLevels = static_cast<std::uint32_t>(regions.size()),
                                               });
        if (!img) {
            log::error("texture: {}: mip allocation failed: {}", imageKey, img.error());
            return {};
        }
        uploader.upload(*img, data, regions);
        if (!uploader.ok()) {
            log::error("texture: {}: upload failed: {}", imageKey, uploader.error());
            return {};
        }
        m_images.emplace(imageKey, Image{.image = std::make_unique<gx::Image>(std::move(*img)), .slots = 0});
        if (m_resident != nullptr) { // the unit loader makes it only once (T-0398)
            m_resident->add(imageKey);
        }
    }
    return slotFor(slotKey, imageKey, mode);
}

// A new slot for a loaded image. A full table first frees what it can; if nothing is idle, the
// fallback (and the image stays unshown, freed with the next collect if no slot takes it).
TextureRef TextureCache::slotFor(const std::string& slotKey, const std::string& imageKey, SamplerMode mode) {
    if (m_free.empty() && m_nextSlot >= kSlots) {
        collect(kLowWater);
    }
    auto& image = m_images.at(imageKey);
    std::uint32_t slot = 0;
    if (!m_free.empty()) {
        slot = m_free.back();
        m_free.pop_back();
    } else if (m_nextSlot < kSlots) {
        slot = m_nextSlot++;
        m_slotKeys.resize(m_nextSlot);
    } else {
        log::error("texture: bindless table full ({} slots held)", kSlots);
        if (image.slots == 0) {
            if (m_resident != nullptr) {
                m_resident->remove(imageKey);
            }
            m_images.erase(imageKey);
        }
        return {}; // not remembered: a slot may be free next time
    }
    writeSlot(slot, *image.image, mode);
    ++image.slots;
    m_slotKeys[slot] = {.key = slotKey, .imageKey = imageKey};
    m_slots.emplace(slotKey, slot);
    m_residency.acquire(slot);
    return {this, slot};
}

void TextureCache::release(std::uint32_t slot) {
    if (slot != kFallbackSlot) {
        m_residency.release(slot, m_device.frame());
    }
}

void TextureCache::collect() {
    const auto available = kSlots - slotCount();
    collect(available < kLowWater ? kLowWater - available : 0);
}

void TextureCache::collect(std::size_t pressure) {
    const auto slots = m_residency.collect(m_device.frame(), gx::Renderer::kFramesInFlight, kIdleGraceFrames, pressure);
    for (const auto slot : slots) {
        freeSlot(slot);
    }
    if (!slots.empty()) {
        log::debug("texture: freed {} slots, {} in use, {} images", slots.size(), slotCount(), m_images.size());
    }
}

// No frame in flight uses `slot` any more (Residency::collect): it shows the fallback until it is
// reused, so a stale index draws magenta instead of a destroyed image.
void TextureCache::freeSlot(std::uint32_t slot) {
    auto& keys = m_slotKeys[slot];
    m_slots.erase(keys.key);
    if (const auto it = m_images.find(keys.imageKey); it != m_images.end() && --it->second.slots == 0) {
        if (m_resident != nullptr) {
            m_resident->remove(keys.imageKey);
        }
        m_images.erase(it);
    }
    writeSlot(slot, *m_images.at("").image, SamplerMode::Repeat);
    keys = {};
    m_free.push_back(slot);
}

} // namespace ow::world
