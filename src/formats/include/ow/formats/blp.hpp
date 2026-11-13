#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace ow::formats {

// BLP — Blizzard Picture, the texture container of the 3.3.5a client (build 12340).
// Layout per wowdev.wiki/BLP; deviations found in the real files are noted inline and
// verified against the client in docs/formats/blp.md.

// Colour encoding of the pixel data (header offset 0x08).
enum class BlpEncoding : std::uint8_t {
    Jpeg = 0,    // RGB data is a JPEG stream; the palette area holds a shared JPEG header. Not supported.
    Palette = 1, // 8-bit indices into the 256-entry palette, followed by the alpha plane.
    Dxt = 2,     // S3TC blocks; which variant comes from PixelFormat.
    Bgra = 3,    // Uncompressed 32-bit BGRA. Used e.g. by Tileset\Terrain Cube Maps.
    BgraDup = 4, // Same decode as Bgra (the client treats both as ARGB8888).
};

// Preferred pixel format (header offset 0x0A). For Dxt encoding it selects the block
// compression; for Palette encoding it describes how alpha is stored.
enum class BlpPixelFormat : std::uint8_t {
    Dxt1 = 0,
    Dxt3 = 1,
    Argb8888 = 2,
    Argb1555 = 3,
    Argb4444 = 4,
    Rgb565 = 5,
    A8 = 6,
    Dxt5 = 7,
    Unspecified = 8,
    Argb2565 = 9,
    Bc5 = 11,
};

inline constexpr std::size_t kBlpMipLevels = 16;
inline constexpr std::size_t kBlpPaletteEntries = 256;
inline constexpr std::size_t kBlpHeaderSize = 0x94; // before the 1024-byte palette/JPEG-header region

// Mipmap level bits of header offset 0x0B. Non-zero means more than the first level exists.
enum class BlpMipFlags : std::uint8_t {
    None = 0x0,
    Generated = 0x1,
    Handmade = 0x2,
    Unknown0x10 = 0x10,
};

enum class BlpError : std::uint8_t {
    Empty, // zero-length placeholder (the client ships thousands under Textures\Minimap)
    TooSmall,
    BadMagic,
    UnsupportedVersion,
    UnsupportedEncoding,
    UnsupportedAlpha,
    MissingMip,
    Truncated,
    BadMipSize,
    UnsupportedDxt,
};

// Human-readable names. Deliberately not called `toString`: doctest finds that name by
// ADL and expects its own return type, which breaks CHECK() on these enums.
std::string_view describe(BlpError e);
std::string_view describe(BlpEncoding e);
std::string_view describe(BlpPixelFormat f);

// A parsed BLP container. Holds a view of the file bytes: the data must outlive it.
// The parsed header is copied out; the palette and the mipmap data stay zero-copy.
class BlpFile {
public:
    // Number of mip levels actually present, derived from the header flag and the offsets.
    [[nodiscard]] std::size_t levelCount() const { return m_levelCount; }

    [[nodiscard]] std::uint32_t width() const { return m_width; }
    [[nodiscard]] std::uint32_t height() const { return m_height; }
    [[nodiscard]] BlpEncoding encoding() const { return m_encoding; }
    [[nodiscard]] std::uint8_t alphaBits() const { return m_alphaBits; }
    [[nodiscard]] BlpPixelFormat pixelFormat() const { return m_pixelFormat; }
    [[nodiscard]] std::uint8_t mipFlags() const { return m_mipFlags; }
    [[nodiscard]] std::uint32_t version() const { return m_version; }

    // Palette entries as stored: 0xAABBGGRR (BGRX byte order). Empty unless the
    // encoding is Palette. `jpegHeader()` is the same region read as raw bytes.
    [[nodiscard]] std::span<const std::uint8_t> palette() const;
    [[nodiscard]] std::span<const std::uint8_t> jpegHeader() const;

    // Raw bytes of one mip level, as stored (indices or DXT blocks or BGRA pixels).
    // The span stays compressed / palettised; nothing is expanded here.
    [[nodiscard]] std::expected<std::span<const std::uint8_t>, BlpError> mipData(std::size_t level) const;

    // Dimensions of a level: halved per step, clamped at 1.
    [[nodiscard]] std::uint32_t levelWidth(std::size_t level) const;
    [[nodiscard]] std::uint32_t levelHeight(std::size_t level) const;

    // Byte size a level *should* have for this encoding and size.
    //
    // Several thousand shipped textures record a too-small size for their small mip
    // levels - never less than one DXT block. `mipData()` prefers this over the recorded
    // size, so callers should too.
    [[nodiscard]] std::size_t expectedLevelSize(std::size_t level) const;

    // Size recorded in the header for a level (0 for levels that are not stored).
    [[nodiscard]] std::size_t storedLevelSize(std::size_t level) const;

    // Byte offset recorded in the header for a level.
    [[nodiscard]] std::size_t levelOffset(std::size_t level) const;

    // DXT variant for Dxt-encoded files.
    [[nodiscard]] BlpPixelFormat dxtFormat() const { return m_pixelFormat; }

    static std::expected<BlpFile, BlpError> parse(std::span<const std::uint8_t> bytes);

private:
    std::span<const std::uint8_t> m_data;
    std::size_t m_levelCount = 1;
    std::uint32_t m_version = 0;
    BlpEncoding m_encoding = BlpEncoding::Palette;
    std::uint8_t m_alphaBits = 0;
    BlpPixelFormat m_pixelFormat = BlpPixelFormat::Unspecified;
    std::uint8_t m_mipFlags = 0;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    std::array<std::uint32_t, kBlpMipLevels> m_offsets{};
    std::array<std::uint32_t, kBlpMipLevels> m_sizes{};
};

} // namespace ow::formats

// std::formatter specialisations must be at global scope. They make std::format,
// std::println and log::error print these enums by name instead of by number.
template <> struct std::formatter<ow::formats::BlpError> : std::formatter<std::string_view> {
    auto format(ow::formats::BlpError e, format_context& ctx) const {
        return std::formatter<std::string_view>::format(ow::formats::describe(e), ctx);
    }
};
template <> struct std::formatter<ow::formats::BlpEncoding> : std::formatter<std::string_view> {
    auto format(ow::formats::BlpEncoding e, format_context& ctx) const {
        return std::formatter<std::string_view>::format(ow::formats::describe(e), ctx);
    }
};
template <> struct std::formatter<ow::formats::BlpPixelFormat> : std::formatter<std::string_view> {
    auto format(ow::formats::BlpPixelFormat f, format_context& ctx) const {
        return std::formatter<std::string_view>::format(ow::formats::describe(f), ctx);
    }
};
