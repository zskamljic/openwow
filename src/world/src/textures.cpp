#include "ow/world/textures.hpp"

#include "ow/core/log.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/decode.hpp"
#include "ow/vfs/filesystem.hpp"

#include <algorithm>
#include <cctype>

namespace ow::world {
namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::ranges::replace(out, '/', '\\');
    return out;
}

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

const gx::Image& TextureCache::fallback(gx::Uploader& uploader) {
    if (!m_fallback) {
        m_fallback = std::make_unique<gx::Image>(m_device, gx::ImageDesc{.format = vk::Format::eR8G8B8A8Unorm});
        static constexpr std::uint8_t magenta[4] = {255, 0, 255, 255};
        const gx::Uploader::Region region{0, 0, 0, 4};
        uploader.upload(*m_fallback, magenta, std::span(&region, 1));
    }
    return *m_fallback;
}

const gx::Image& TextureCache::get(std::string_view path, gx::Uploader& uploader) {
    auto key = lower(path);
    if (auto it = m_textures.find(key); it != m_textures.end()) return *it->second;

    auto bytes = m_fs.read(key);
    if (!bytes) {
        log::warn("texture: {} not found", path);
        return fallback(uploader);
    }
    auto blp = formats::BlpFile::parse(*bytes);
    if (!blp) {
        log::warn("texture: {}: {}", path, blp.error());
        return fallback(uploader);
    }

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
    if (regions.empty()) {
        log::warn("texture: {}: no decodable mip levels", path);
        return fallback(uploader);
    }

    auto image = std::make_unique<gx::Image>(
        m_device, gx::ImageDesc{.format = format,
                                .width = blp->width(),
                                .height = blp->height(),
                                .mipLevels = static_cast<std::uint32_t>(regions.size())});
    uploader.upload(*image, data, regions);
    return *m_textures.emplace(std::move(key), std::move(image)).first->second;
}

} // namespace ow::world
