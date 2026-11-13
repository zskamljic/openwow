#include "ow/formats/png.hpp"

#include "ow/core/file.hpp"
#include "ow/core/log.hpp"

#include <zlib.h>

#include <array>
#include <vector>

namespace ow::formats {
namespace {

// CRC-32 as PNG defines it (the zlib crc32() is the same polynomial but a different
// starting convention, so build the table once).
std::array<std::uint32_t, 256> makeCrcTable() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t n = 0; n < 256; ++n) {
        std::uint32_t c = n;
        for (int k = 0; k < 8; ++k) {
            c = ((c & 1) != 0) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        table[n] = c;
    }
    return table;
}

std::uint32_t crc32(std::span<const std::uint8_t> data, const std::array<std::uint32_t, 256>& table) {
    std::uint32_t c = 0xFFFFFFFFu;
    for (const auto byte : data) {
        c = table[(c ^ byte) & 0xFF] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v >> 24));
    out.push_back(static_cast<std::uint8_t>(v >> 16));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v));
}

// Like fourcc: the reference binds the 4-character chunk type at the call site ("IHDR", ...) and
// keeps its length known.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays) a string-literal reference, see the comment above
void writeChunk(std::vector<std::uint8_t>& out, const char (&type)[5], std::span<const std::uint8_t> data,
                const std::array<std::uint32_t, 256>& table) {
    put32(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t crcStart = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    put32(out, crc32(std::span{out}.subspan(crcStart), table));
}

} // namespace

std::expected<void, std::string> writePng(std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height,
                                          const std::filesystem::path& out) {
    if (width == 0 || height == 0 || rgba.size() < static_cast<std::size_t>(width) * height * 4) {
        return std::unexpected("bad image dimensions");
    }

    const auto table = makeCrcTable();
    std::vector<std::uint8_t> png;
    static constexpr std::array<std::uint8_t, 8> kSignature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png.insert(png.end(), kSignature.begin(), kSignature.end());

    std::vector<std::uint8_t> ihdr;
    put32(ihdr, width);
    put32(ihdr, height);
    ihdr.push_back(8); // bit depth
    ihdr.push_back(6); // colour type: RGBA
    ihdr.push_back(0); // deflate
    ihdr.push_back(0); // adaptive filtering
    ihdr.push_back(0); // no interlace
    writeChunk(png, "IHDR", ihdr, table);

    // Raw scanlines, each prefixed with filter type 0 (None).
    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(height) * (1 + static_cast<std::size_t>(width) * 4));
    for (std::uint32_t y = 0; y < height; ++y) {
        raw.push_back(0);
        const auto row = rgba.subspan(static_cast<std::size_t>(y) * width * 4, static_cast<std::size_t>(width) * 4);
        raw.insert(raw.end(), row.begin(), row.end());
    }

    uLongf compressedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<std::uint8_t> compressed(compressedSize);
    const int zlibResult =
        compress2(compressed.data(), &compressedSize, raw.data(), static_cast<uLong>(raw.size()), Z_BEST_SPEED);
    if (zlibResult != Z_OK) {
        return std::unexpected(
            std::format("cannot compress the {}x{} image: zlib returned {}", width, height, zlibResult));
    }
    compressed.resize(compressedSize);
    writeChunk(png, "IDAT", compressed, table);
    writeChunk(png, "IEND", {}, table);

    // The message goes back to the caller, which reports it once: logging here as well would print
    // every failure twice (tools/lint.py's log-and-return).
    if (auto written = core::writeFile(out, png); !written) {
        return std::unexpected(written.error());
    }
    return {};
}

std::expected<void, std::string> writePng(const Image& img, const std::filesystem::path& out) {
    return writePng(img.pixels, img.width, img.height, out);
}

} // namespace ow::formats
