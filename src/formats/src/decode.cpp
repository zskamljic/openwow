#include "ow/formats/decode.hpp"

#include "ow/formats/dxt.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ow::formats {
namespace {

using Palette = std::array<std::uint8_t, kBlpPaletteEntries * 4>;

// Palette entries are stored as BGRX; convert once to RGBA so the inner loop is a copy.
Palette readPaletteRgba(std::span<const std::uint8_t> raw) {
    Palette out{};
    for (std::size_t i = 0; i < kBlpPaletteEntries; ++i) {
        const auto e = raw.subspan(i * 4, 4);
        out[i * 4 + 0] = e[2];
        out[i * 4 + 1] = e[1];
        out[i * 4 + 2] = e[0];
        out[i * 4 + 3] = 255;
    }
    return out;
}

// Alpha bits per pixel -> bytes of alpha data following the indices.
std::size_t alphaPlaneSize(const BlpFile& blp, std::size_t pixels) {
    switch (blp.alphaBits()) {
    case 0: return 0;
    case 1: return (pixels + 7) / 8;
    case 4: return (pixels + 1) / 2;
    case 8: return pixels;
    default: return 0;
    }
}

std::uint8_t readAlpha(const std::span<const std::uint8_t>& plane, std::size_t index, std::uint8_t bits) {
    switch (bits) {
    case 0: return 255;
    case 1: return (((plane[index / 8] >> (index % 8)) & 1) != 0) ? 255 : 0;
    case 4:
        return static_cast<std::uint8_t>((((index % 2) != 0) ? plane[index / 2] >> 4 : plane[index / 2] & 0x0F) * 17);
    case 8: return plane[index];
    default: return 255;
    }
}

std::expected<Image, BlpError> decodePalette(const BlpFile& blp, std::size_t level, const Palette& palette) {
    auto raw = blp.mipData(level);
    if (!raw) {
        return std::unexpected(raw.error());
    }

    const std::size_t pixels = blp.levelWidth(level) * static_cast<std::size_t>(blp.levelHeight(level));
    const std::size_t alphaBytes = alphaPlaneSize(blp, pixels);
    if (raw->size() < pixels + alphaBytes) {
        return std::unexpected(BlpError::Truncated);
    }

    Image img = Image::create(blp.levelWidth(level), blp.levelHeight(level));
    const std::span<const std::uint8_t> indices = raw->first(pixels);
    const std::span<const std::uint8_t> alpha = raw->subspan(pixels, alphaBytes);
    for (std::size_t i = 0; i < pixels; ++i) {
        const auto src = std::span<const std::uint8_t>(palette).subspan(static_cast<std::size_t>(indices[i]) * 4, 4);
        const auto dst = std::span(img.pixels).subspan(i * 4, 4);
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
        dst[3] = readAlpha(alpha, i, blp.alphaBits());
    }
    return img;
}

std::expected<Image, BlpError> decodeBgra(const BlpFile& blp, std::size_t level) {
    auto raw = blp.mipData(level);
    if (!raw) {
        return std::unexpected(raw.error());
    }

    const std::size_t pixels = blp.levelWidth(level) * static_cast<std::size_t>(blp.levelHeight(level));
    if (raw->size() < pixels * 4) {
        return std::unexpected(BlpError::Truncated);
    }

    Image img = Image::create(blp.levelWidth(level), blp.levelHeight(level));
    for (std::size_t i = 0; i < pixels; ++i) {
        const auto src = raw->subspan(i * 4, 4);
        const auto dst = std::span(img.pixels).subspan(i * 4, 4);
        dst[0] = src[2];
        dst[1] = src[1];
        dst[2] = src[0];
        dst[3] = src[3];
    }
    return img;
}

std::expected<Image, BlpError> decodeDxt(const BlpFile& blp, std::size_t level) {
    const bool isDxt1 = blp.pixelFormat() == BlpPixelFormat::Dxt1;
    const bool isDxt3 = blp.pixelFormat() == BlpPixelFormat::Dxt3;
    const bool isDxt5 = blp.pixelFormat() == BlpPixelFormat::Dxt5;
    if (!isDxt1 && !isDxt3 && !isDxt5) {
        return std::unexpected(BlpError::UnsupportedDxt);
    }

    auto raw = blp.mipData(level);
    if (!raw) {
        return std::unexpected(raw.error());
    }

    const std::size_t w = blp.levelWidth(level);
    const std::size_t h = blp.levelHeight(level);
    const std::size_t blockBytes = isDxt1 ? kBc1BlockBytes : kBc2345BlockBytes;
    const std::size_t blocksWide = (w + 3) / 4;
    if (raw->size() < blocksWide * ((h + 3) / 4) * blockBytes) {
        return std::unexpected(BlpError::Truncated);
    }

    Image img = Image::create(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
    std::array<std::uint8_t, 64> pixels{};
    for (std::size_t by = 0; by * 4 < h; ++by) {
        for (std::size_t bx = 0; bx * 4 < w; ++bx) {
            const auto block = raw->subspan((by * blocksWide + bx) * blockBytes, blockBytes);
            // Blizzard puts the alpha half first; see ow/formats/dxt.hpp.
            if (isDxt1) {
                decodeBc1Block(std::span<const std::uint8_t, 8>(block), pixels);
            } else if (isDxt3) {
                decodeBc2Block(std::span<const std::uint8_t, 8>(block.first<8>()),
                               std::span<const std::uint8_t, 8>(block.subspan<8, 8>()), pixels);
            } else {
                decodeBc3Block(std::span<const std::uint8_t, 8>(block.first<8>()),
                               std::span<const std::uint8_t, 8>(block.subspan<8, 8>()), pixels);
            }
            // Copy the block's 4x4 pixels, clipping at the image edge.
            for (std::size_t y = 0; y < 4 && by * 4 + y < h; ++y) {
                const auto dst = std::span(img.pixels).subspan(((by * 4 + y) * w + bx * 4) * 4);
                const std::size_t copy = std::min<std::size_t>(4, w - bx * 4);
                std::copy_n(std::span(pixels).subspan(y * 16).begin(), copy * 4, dst.begin());
            }
        }
    }
    return img;
}

} // namespace

std::expected<Image, BlpError> decodeMip(const BlpFile& blp, std::size_t level) {
    switch (blp.encoding()) {
    case BlpEncoding::Palette: {
        const auto palette = readPaletteRgba(blp.palette());
        return decodePalette(blp, level, palette);
    }
    case BlpEncoding::Bgra:
    case BlpEncoding::BgraDup: return decodeBgra(blp, level);
    case BlpEncoding::Dxt: return decodeDxt(blp, level);
    case BlpEncoding::Jpeg: return std::unexpected(BlpError::UnsupportedEncoding);
    }
    return std::unexpected(BlpError::UnsupportedEncoding);
}

std::expected<Image, BlpError> decodeImage(const BlpFile& blp) { return decodeMip(blp, 0); }

} // namespace ow::formats
