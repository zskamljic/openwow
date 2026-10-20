#include "ow/world/textures.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/decode.hpp"
#include "ow/gx/device.hpp"
#include "ow/vfs/filesystem.hpp"

#include <algorithm>
#include <format>

namespace ow::world {
namespace {

// BC format for a DXT-encoded BLP, or Undefined if it must be decoded on the CPU.
vk::Format bcFormat(const formats::BlpFile& blp) {
    if (blp.encoding() != formats::BlpEncoding::Dxt) return vk::Format::eUndefined;
    switch (blp.dxtFormat()) {
    case formats::BlpPixelFormat::Dxt1: return vk::Format::eBc1RgbaUnormBlock;
    case formats::BlpPixelFormat::Dxt3: return vk::Format::eBc2UnormBlock;
    case formats::BlpPixelFormat::Dxt5: return vk::Format::eBc3UnormBlock;
    default: return vk::Format::eUndefined;
    }
}

} // namespace

std::string specularPath(std::string_view path) {
    constexpr std::string_view kExtension = ".blp";
    if (path.size() >= kExtension.size() &&
        core::toLowerAscii(path.substr(path.size() - kExtension.size())) == kExtension)
        return std::string(path.substr(0, path.size() - kExtension.size())) + "_s.blp";
    return std::string(path) + "_s.blp";
}

std::expected<std::unique_ptr<TextureCache>, std::string> TextureCache::create(const gx::Device& device,
                                                                               const vfs::FileSystem& fs) {
    auto cache = std::unique_ptr<TextureCache>(new TextureCache(device, fs));
    const auto& dev = device.device();
    const bool aniso = device.physicalDevice().getFeatures().samplerAnisotropy;
    for (std::size_t m = 0; m < cache->m_samplers.size(); ++m) {
        const auto u = (m & 1) ? vk::SamplerAddressMode::eClampToEdge : vk::SamplerAddressMode::eRepeat;
        const auto v = (m & 2) ? vk::SamplerAddressMode::eClampToEdge : vk::SamplerAddressMode::eRepeat;
        cache->m_samplers[m] =
            vk::raii::Sampler(dev, vk::SamplerCreateInfo{.magFilter = vk::Filter::eLinear,
                                                         .minFilter = vk::Filter::eLinear,
                                                         .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                                         .addressModeU = u,
                                                         .addressModeV = v,
                                                         .addressModeW = vk::SamplerAddressMode::eRepeat,
                                                         .anisotropyEnable = aniso,
                                                         .maxAnisotropy = aniso ? 16.0f : 1.0f,
                                                         .maxLod = vk::LodClampNone});
    }

    const vk::DescriptorSetLayoutBinding binding{0, vk::DescriptorType::eCombinedImageSampler, kSlots,
                                                 vk::ShaderStageFlagBits::eFragment};
    const vk::DescriptorBindingFlags bindingFlags =
        vk::DescriptorBindingFlagBits::ePartiallyBound | vk::DescriptorBindingFlagBits::eUpdateAfterBind;
    const vk::DescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{.bindingCount = 1, .pBindingFlags = &bindingFlags};
    cache->m_layout =
        vk::raii::DescriptorSetLayout(dev, {.pNext = &flagsInfo,
                                            .flags = vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool,
                                            .bindingCount = 1,
                                            .pBindings = &binding});
    const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler, kSlots};
    cache->m_pool = vk::raii::DescriptorPool(dev, {.flags = vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind |
                                                            vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                   .maxSets = 1,
                                                   .poolSizeCount = 1,
                                                   .pPoolSizes = &size});
    const vk::DescriptorSetLayout layout = *cache->m_layout;
    cache->m_set = std::move(vk::raii::DescriptorSets(
        dev, {.descriptorPool = *cache->m_pool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);

    // Slot 0: 1x1 magenta fallback (uploaded synchronously so slot 0 is always valid).
    auto fallback = gx::Image::create(device, gx::ImageDesc{.format = vk::Format::eR8G8B8A8Unorm});
    if (!fallback) return std::unexpected(std::format("fallback image: {}", fallback.error()));
    auto fallbackOwned = std::make_unique<gx::Image>(std::move(*fallback));
    gx::Uploader uploader(device);
    static constexpr std::uint8_t magenta[4] = {255, 0, 255, 255};
    const gx::Uploader::Region region{0, 0, 0, 4};
    uploader.upload(*fallbackOwned, magenta, std::span(&region, 1));
    if (!uploader.ok()) return std::unexpected(std::format("fallback upload: {}", uploader.error()));
    uploader.flush();
    cache->addSlot(*fallbackOwned, SamplerMode::Repeat);
    cache->m_images.emplace("", std::move(fallbackOwned));
    return cache;
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
TextureCache::~TextureCache() {
    m_set = vk::raii::DescriptorSet(nullptr); // before the pool
}

std::uint32_t TextureCache::addSlot(const gx::Image& image, SamplerMode mode) {
    const std::uint32_t slot = m_nextSlot++;
    const vk::DescriptorImageInfo info{*m_samplers[static_cast<std::size_t>(mode)], image.view(),
                                       vk::ImageLayout::eShaderReadOnlyOptimal};
    m_device.device().updateDescriptorSets(
        vk::WriteDescriptorSet{.dstSet = *m_set,
                               .dstBinding = 0,
                               .dstArrayElement = slot,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                               .pImageInfo = &info},
        {});
    return slot;
}

std::expected<gx::Image, std::string> loadBlpImage(const gx::Device& device, const vfs::FileSystem& fs,
                                                   std::string_view path, gx::Uploader& uploader) {
    auto bytes = fs.read(path);
    if (!bytes) return std::unexpected(std::string("not found"));
    auto blp = formats::BlpFile::parse(*bytes);
    if (!blp) return std::unexpected(std::string(formats::describe(blp.error())));
    const auto levels = static_cast<std::uint32_t>(blp->levelCount());
    std::vector<std::uint8_t> data;
    std::vector<gx::Uploader::Region> regions;
    vk::Format format = bcFormat(*blp);
    if (format != vk::Format::eUndefined) {
        for (std::uint32_t l = 0; l < levels; ++l) {
            auto mip = blp->mipData(l);
            if (!mip) break;
            regions.push_back({l, 0, data.size(), mip->size()});
            data.insert(data.end(), mip->begin(), mip->end());
        }
    } else {
        format = vk::Format::eR8G8B8A8Unorm;
        for (std::uint32_t l = 0; l < levels; ++l) {
            auto img = formats::decodeMip(*blp, l);
            if (!img) break;
            regions.push_back({l, 0, data.size(), img->pixels.size()});
            data.insert(data.end(), img->pixels.begin(), img->pixels.end());
        }
    }
    if (regions.empty()) return std::unexpected(std::string("no decodable mip levels"));
    auto image = gx::Image::create(device, gx::ImageDesc{.format = format,
                                                         .width = blp->width(),
                                                         .height = blp->height(),
                                                         .mipLevels = static_cast<std::uint32_t>(regions.size())});
    if (!image) return std::unexpected("allocation failed: " + image.error());
    uploader.upload(*image, data, regions);
    if (!uploader.ok()) return std::unexpected("upload failed: " + uploader.error());
    return std::move(*image);
}

const gx::Image* TextureCache::load(const std::string& key, gx::Uploader& uploader) {
    if (auto it = m_images.find(key); it != m_images.end()) return it->second.get();
    auto image = loadBlpImage(m_device, m_fs, key, uploader);
    if (!image) {
        log::warn("texture: {}: {}", key, image.error());
        return nullptr;
    }
    auto owned = std::make_unique<gx::Image>(std::move(*image));
    return m_images.emplace(key, std::move(owned)).first->second.get();
}

std::uint32_t TextureCache::slot(std::string_view path, gx::Uploader& uploader, SamplerMode mode) {
    const auto key = core::toLowerAscii(path);
    const auto slotKey = key + '|' + static_cast<char>('0' + static_cast<int>(mode));
    if (auto it = m_slots.find(slotKey); it != m_slots.end()) return it->second;
    return slotFor(slotKey, key.empty() ? nullptr : load(key, uploader), mode);
}

std::uint32_t TextureCache::specularSlot(std::string_view path, gx::Uploader& uploader, SamplerMode mode) {
    const std::string specular = specularPath(path);
    // The client has no fallback: it loads only the _s name (orig: CMapArea_LoadTileTexture
    // 0x007D6980), and a failed load leaves the layer with a null texture, whose look is unmeasured.
    // Ours falls back to the plain texture (DXT1 alpha 1.0, so a full-strength highlight). Unreachable
    // on screen in 12340 (T-0116, `owtool adt textures`): the one playable use, Generic\WaterBlue.blp
    // on Northrend_30_18 chunk (3,10), has an all-zero alpha map; the rest are on EmeraldDream and
    // development_nonweighted. MTXF & 1 (keep the plain texture) is not read: in 12340 it marks only
    // textures with no _s sibling, which this fallback already handles the same way.
    if (specular != path && m_fs.exists(specular)) return slot(specular, uploader, mode);
    return slot(path, uploader, mode);
}

std::uint32_t TextureCache::slot(std::string_view key, const std::function<formats::Image()>& make,
                                 gx::Uploader& uploader, SamplerMode mode) {
    const std::string imageKey = "generated:" + std::string(key);
    const auto slotKey = imageKey + '|' + static_cast<char>('0' + static_cast<int>(mode));
    if (auto it = m_slots.find(slotKey); it != m_slots.end()) return it->second;
    const gx::Image* image = nullptr;
    if (auto it = m_images.find(imageKey); it != m_images.end()) {
        image = it->second.get();
    } else if (auto rgba = make(); !rgba.empty()) {
        // Box-filtered mip chain, level 0 first.
        const std::uint32_t width = rgba.width, height = rgba.height;
        std::vector<std::uint8_t> data;
        std::vector<gx::Uploader::Region> regions;
        formats::Image level = std::move(rgba);
        for (std::uint32_t l = 0;; ++l) {
            regions.push_back({l, 0, data.size(), level.pixels.size()});
            data.insert(data.end(), level.pixels.begin(), level.pixels.end());
            if (level.width == 1 && level.height == 1) break;
            auto next = formats::Image::create(std::max(1u, level.width / 2), std::max(1u, level.height / 2));
            for (std::uint32_t y = 0; y < next.height; ++y) {
                const auto y0 = std::min(y * 2, level.height - 1), y1 = std::min(y * 2 + 1, level.height - 1);
                for (std::uint32_t x = 0; x < next.width; ++x) {
                    const auto x0 = std::min(x * 2, level.width - 1), x1 = std::min(x * 2 + 1, level.width - 1);
                    for (int k = 0; k < 4; ++k) {
                        const unsigned sum = level.pixel(x0, y0)[k] + level.pixel(x1, y0)[k] + level.pixel(x0, y1)[k] +
                                             level.pixel(x1, y1)[k];
                        next.pixel(x, y)[k] = static_cast<std::uint8_t>((sum + 2) / 4);
                    }
                }
            }
            level = std::move(next);
        }
        auto img = gx::Image::create(m_device, gx::ImageDesc{.format = vk::Format::eR8G8B8A8Unorm,
                                                             .width = width,
                                                             .height = height,
                                                             .mipLevels = static_cast<std::uint32_t>(regions.size())});
        if (!img) {
            log::error("texture: {}: mip allocation failed: {}", imageKey, img.error());
            return kFallbackSlot;
        }
        uploader.upload(*img, data, regions);
        if (!uploader.ok()) {
            log::error("texture: {}: upload failed: {}", imageKey, uploader.error());
            return kFallbackSlot;
        }
        auto owned = std::make_unique<gx::Image>(std::move(*img));
        image = m_images.emplace(imageKey, std::move(owned)).first->second.get();
    }
    return slotFor(slotKey, image, mode);
}

std::uint32_t TextureCache::slotFor(const std::string& slotKey, const gx::Image* image, SamplerMode mode) {
    if (!image || m_nextSlot >= kSlots) {
        if (image) log::error("texture: bindless table full ({} slots)", kSlots);
        m_slots.emplace(slotKey, kFallbackSlot);
        return kFallbackSlot;
    }
    const auto s = addSlot(*image, mode);
    m_slots.emplace(slotKey, s);
    return s;
}

} // namespace ow::world
