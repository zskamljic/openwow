#include "ow/formats/blp.hpp"

#include "ow/formats/dxt.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <span>
#include <utility>

namespace ow::formats {
namespace {

constexpr std::size_t kPaletteOffset = kBlpHeaderSize;             // 0x94
constexpr std::size_t kPaletteBytes = kBlpPaletteEntries * 4;      // 1024
constexpr std::size_t kDataStart = kPaletteOffset + kPaletteBytes; // 0x494

std::uint32_t readU32(std::span<const std::uint8_t> bytes) {
    const auto p = bytes.first(4);
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

} // namespace

std::string_view describe(BlpEncoding e) {
    switch (e) {
    case BlpEncoding::Jpeg: return "jpeg";
    case BlpEncoding::Palette: return "palette";
    case BlpEncoding::Dxt: return "dxt";
    case BlpEncoding::Bgra: return "bgra";
    case BlpEncoding::BgraDup: return "bgra-dup";
    }
    return "unknown";
}

std::string_view describe(BlpPixelFormat f) {
    switch (f) {
    case BlpPixelFormat::Dxt1: return "dxt1";
    case BlpPixelFormat::Dxt3: return "dxt3";
    case BlpPixelFormat::Argb8888: return "argb8888";
    case BlpPixelFormat::Argb1555: return "argb1555";
    case BlpPixelFormat::Argb4444: return "argb4444";
    case BlpPixelFormat::Rgb565: return "rgb565";
    case BlpPixelFormat::A8: return "a8";
    case BlpPixelFormat::Dxt5: return "dxt5";
    case BlpPixelFormat::Unspecified: return "unspecified";
    case BlpPixelFormat::Argb2565: return "argb2565";
    case BlpPixelFormat::Bc5: return "bc5";
    }
    return "unknown";
}

std::string_view describe(BlpError e) {
    switch (e) {
    case BlpError::Empty: return "file is empty";
    case BlpError::TooSmall: return "file shorter than a BLP header";
    case BlpError::BadMagic: return "not a BLP2 file";
    case BlpError::UnsupportedVersion: return "unsupported BLP version";
    case BlpError::UnsupportedEncoding: return "unsupported colour encoding";
    case BlpError::UnsupportedAlpha: return "unsupported alpha bit depth";
    case BlpError::MissingMip: return "mip level not present";
    case BlpError::Truncated: return "mip data extends past end of file";
    case BlpError::BadMipSize: return "mip level has an inconsistent size";
    case BlpError::UnsupportedDxt: return "unsupported DXT pixel format";
    }
    return "unknown error";
}

std::expected<BlpFile, BlpError> BlpFile::parse(std::span<const std::uint8_t> bytes) {
    // The client ships thousands of zero-length minimap tile placeholders under
    // Textures\Minimap; they are listed in the listfiles but have no data.
    if (bytes.empty()) {
        return std::unexpected(BlpError::Empty);
    }
    if (bytes.size() < kDataStart) {
        return std::unexpected(BlpError::TooSmall);
    }
    if (std::memcmp(bytes.data(), "BLP2", 4) != 0) {
        return std::unexpected(BlpError::BadMagic);
    }

    BlpFile blp;
    blp.m_data = bytes;
    blp.m_version = readU32(bytes.subspan(4, 4));
    if (blp.m_version != 1) {
        return std::unexpected(BlpError::UnsupportedVersion);
    }

    const auto enc = bytes[8];
    if (enc > std::to_underlying(BlpEncoding::BgraDup)) {
        return std::unexpected(BlpError::UnsupportedEncoding);
    }
    blp.m_encoding = static_cast<BlpEncoding>(enc);

    blp.m_alphaBits = bytes[9];
    if (blp.m_alphaBits != 0 && blp.m_alphaBits != 1 && blp.m_alphaBits != 4 && blp.m_alphaBits != 8) {
        return std::unexpected(BlpError::UnsupportedAlpha);
    }

    const auto pf = bytes[10];
    if (pf != 2 && pf != 8 && pf <= std::to_underlying(BlpPixelFormat::Bc5)) {
        blp.m_pixelFormat = static_cast<BlpPixelFormat>(pf);
    } else if (pf > std::to_underlying(BlpPixelFormat::Bc5)) {
        return std::unexpected(BlpError::UnsupportedDxt);
    } else {
        blp.m_pixelFormat = BlpPixelFormat::Unspecified;
    }

    blp.m_mipFlags = bytes[11];
    blp.m_width = readU32(bytes.subspan(12, 4));
    blp.m_height = readU32(bytes.subspan(16, 4));
    if (blp.m_width == 0 || blp.m_height == 0 || blp.m_width > 8192 || blp.m_height > 8192) {
        return std::unexpected(BlpError::BadMipSize);
    }

    for (std::size_t i = 0; i < kBlpMipLevels; ++i) {
        blp.m_offsets[i] = readU32(bytes.subspan(0x14 + i * 4, 4));
        blp.m_sizes[i] = readU32(bytes.subspan(0x54 + i * 4, 4));
    }

    // Count levels from the offsets: a level is present when it has a non-zero size and
    // its data lies inside the file. The header flag is only a hint and lies in some files.
    std::size_t levels = 0;
    for (std::size_t i = 0; i < kBlpMipLevels; ++i) {
        if (blp.m_sizes[i] == 0 || blp.m_offsets[i] < kDataStart) {
            break;
        }
        if (static_cast<std::size_t>(blp.m_offsets[i]) + blp.m_sizes[i] > bytes.size()) {
            break;
        }
        levels = i + 1;
    }
    if (levels == 0) {
        return std::unexpected(BlpError::MissingMip);
    }
    blp.m_levelCount = levels;
    return blp;
}

std::span<const std::uint8_t> BlpFile::palette() const {
    if (m_encoding != BlpEncoding::Palette) {
        return {};
    }
    return m_data.subspan(kPaletteOffset, kPaletteBytes);
}

std::span<const std::uint8_t> BlpFile::jpegHeader() const {
    if (m_encoding != BlpEncoding::Jpeg) {
        return {};
    }
    return m_data.subspan(kPaletteOffset, kPaletteBytes);
}

std::uint32_t BlpFile::levelWidth(std::size_t level) const {
    const std::uint32_t shift = static_cast<std::uint32_t>(std::min<std::size_t>(level, 31));
    return std::max(1u, m_width >> shift);
}

std::uint32_t BlpFile::levelHeight(std::size_t level) const {
    const std::uint32_t shift = static_cast<std::uint32_t>(std::min<std::size_t>(level, 31));
    return std::max(1u, m_height >> shift);
}

std::size_t BlpFile::expectedLevelSize(std::size_t level) const {
    if (level >= m_levelCount) {
        return 0;
    }
    const std::size_t w = levelWidth(level);
    const std::size_t h = levelHeight(level);
    switch (m_encoding) {
    case BlpEncoding::Palette: {
        std::size_t size = w * h; // one index per pixel
        if (m_alphaBits == 8) {
            size += w * h; // one alpha byte per pixel
        } else if (m_alphaBits == 1) {
            size += (w * h + 7) / 8; // one bit per pixel
        } else if (m_alphaBits == 4) {
            size += (w * h + 1) / 2; // one nibble per pixel
        }
        return size;
    }
    case BlpEncoding::Bgra:
    case BlpEncoding::BgraDup: return w * h * 4;
    case BlpEncoding::Dxt: {
        const std::size_t blocks = ((w + 3) / 4) * ((h + 3) / 4);
        return blocks * (m_pixelFormat == BlpPixelFormat::Dxt1 ? kBc1BlockBytes : kBc2345BlockBytes);
    }
    case BlpEncoding::Jpeg: return 0; // size depends on the JPEG stream
    }
    return 0;
}

std::size_t BlpFile::storedLevelSize(std::size_t level) const { return level < kBlpMipLevels ? m_sizes[level] : 0; }

std::size_t BlpFile::levelOffset(std::size_t level) const { return level < kBlpMipLevels ? m_offsets[level] : 0; }

std::expected<std::span<const std::uint8_t>, BlpError> BlpFile::mipData(std::size_t level) const {
    if (level >= m_levelCount) {
        return std::unexpected(BlpError::MissingMip);
    }
    const std::size_t offset = m_offsets[level];
    // Some 3.3.5a files record a too-small size for the last levels, so the size we can
    // actually trust is the one the encoding implies; clamp to what the file holds.
    const std::size_t stored = m_sizes[level];
    const std::size_t expected = expectedLevelSize(level);
    std::size_t size = stored;
    if (expected != 0) {
        size = std::min(std::max(stored, expected), m_data.size() - offset);
    }
    if (size < expected) {
        return std::unexpected(BlpError::Truncated);
    }
    return m_data.subspan(offset, size);
}

} // namespace ow::formats
