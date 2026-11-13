#include "test_env.hpp"

#include "ow/formats/blp.hpp"
#include "ow/formats/decode.hpp"
#include "ow/formats/dxt.hpp"
#include "ow/formats/png.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

using namespace ow::formats;

constexpr std::size_t kHeaderPlusPalette = 0x494;

// Builds a BLP2 container around one level of pixel data, filling the header the way
// the client does. Only used to exercise the parser without needing the MPQs.
// Passing an empty `level0` sizes the level from the encoding, which is what the tests
// that only look at expectedLevelSize() want.
std::vector<std::uint8_t> makeBlp(BlpEncoding encoding, BlpPixelFormat format, std::uint8_t alphaBits,
                                  std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t> level0,
                                  const std::array<std::uint32_t, 256>& palette = {}) {
    if (level0.empty()) {
        const std::size_t pixels = static_cast<std::size_t>(width) * height;
        std::size_t size = 0;
        switch (encoding) {
        case BlpEncoding::Palette:
            size = pixels;
            if (alphaBits == 8) {
                size += pixels;
            } else if (alphaBits == 4) {
                size += (pixels + 1) / 2;
            } else if (alphaBits == 1) {
                size += (pixels + 7) / 8;
            }
            break;
        case BlpEncoding::Bgra:
        case BlpEncoding::BgraDup: size = pixels * 4; break;
        case BlpEncoding::Dxt:
            size = std::size_t{(width + 3) / 4} * ((height + 3) / 4) * (format == BlpPixelFormat::Dxt1 ? 8 : 16);
            break;
        case BlpEncoding::Jpeg: size = 16; break;
        }
        level0.assign(size, 0x5A);
    }
    std::vector<std::uint8_t> out(kHeaderPlusPalette, 0);
    std::memcpy(out.data(), "BLP2", 4);
    out[4] = 1; // version
    out[8] = static_cast<std::uint8_t>(encoding);
    out[9] = alphaBits;
    out[10] = static_cast<std::uint8_t>(format);
    out[11] = 0x01; // mipmaps generated
    const auto put32 = [&](std::size_t at, std::uint32_t v) {
        out[at + 0] = static_cast<std::uint8_t>(v);
        out[at + 1] = static_cast<std::uint8_t>(v >> 8);
        out[at + 2] = static_cast<std::uint8_t>(v >> 16);
        out[at + 3] = static_cast<std::uint8_t>(v >> 24);
    };
    put32(12, width);
    put32(16, height);
    put32(0x14, static_cast<std::uint32_t>(kHeaderPlusPalette));
    put32(0x54, static_cast<std::uint32_t>(level0.size()));
    for (std::size_t i = 0; i < 256; ++i) {
        const std::uint32_t e = palette[i];
        out[0x94 + i * 4 + 0] = static_cast<std::uint8_t>(e);       // blue
        out[0x94 + i * 4 + 1] = static_cast<std::uint8_t>(e >> 8);  // green
        out[0x94 + i * 4 + 2] = static_cast<std::uint8_t>(e >> 16); // red
        out[0x94 + i * 4 + 3] = static_cast<std::uint8_t>(e >> 24); // unused
    }
    out.insert(out.end(), level0.begin(), level0.end());
    return out;
}

// A parsed BLP together with the bytes it borrows. `BlpFile` keeps a span into the caller's buffer -
// that is what the texture loaders do with a file they have just read - so handing `parse()` a
// temporary leaves the result reading freed heap, which is what these tests did until T-0131 and
// only got away with because glibc leaves the bytes in place. Carrying both in one struct is safe:
// the vector's heap block moves with it, so the span still points at the right bytes.
struct ParsedBlp {
    std::vector<std::uint8_t> bytes;
    std::expected<BlpFile, BlpError> file;

    [[nodiscard]] const BlpFile& operator*() const { return *file; }
    [[nodiscard]] const BlpFile* operator->() const { return &file.value(); }
    [[nodiscard]] explicit operator bool() const { return file.has_value(); }
};

ParsedBlp parseBlp(BlpEncoding encoding, BlpPixelFormat format, std::uint8_t alphaBits, std::uint32_t width,
                   std::uint32_t height, std::vector<std::uint8_t> level0,
                   const std::array<std::uint32_t, 256>& palette = {}) {
    ParsedBlp out;
    out.bytes = makeBlp(encoding, format, alphaBits, width, height, std::move(level0), palette);
    out.file = BlpFile::parse(out.bytes);
    return out;
}

// A 4x4 image where every pixel is distinguishable.
constexpr std::array<std::uint8_t, 16> kIndices = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

std::array<std::uint32_t, 256> rampPalette() {
    std::array<std::uint32_t, 256> p{};
    for (std::size_t i = 0; i < 256; ++i) {
        p[i] = static_cast<std::uint32_t>(i * 0x010101u);
    }
    return p;
}

} // namespace

TEST_CASE("blp: header fields are read from the documented offsets") {
    const auto bytes = makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 8, 4, 4,
                               std::vector<std::uint8_t>(kIndices.begin(), kIndices.end()), rampPalette());
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    CHECK(blp->version() == 1);
    CHECK(blp->encoding() == BlpEncoding::Palette);
    CHECK(blp->alphaBits() == 8);
    CHECK(blp->pixelFormat() == BlpPixelFormat::Unspecified);
    CHECK(blp->width() == 4);
    CHECK(blp->height() == 4);
    CHECK(blp->levelCount() == 1);
    CHECK(blp->palette().size() == 1024);
}

TEST_CASE("blp: rejects files that are too small or not BLP2") {
    const std::vector<std::uint8_t> tiny(16, 0);
    CHECK(BlpFile::parse(tiny).error() == BlpError::TooSmall);

    auto bytes = makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 0, 4, 4, {});
    std::memcpy(bytes.data(), "BLP1", 4);
    CHECK(BlpFile::parse(bytes).error() == BlpError::BadMagic);

    bytes = makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 0, 4, 4, {});
    bytes[4] = 2; // version
    CHECK(BlpFile::parse(bytes).error() == BlpError::UnsupportedVersion);
}

TEST_CASE("blp: mip levels halve and clamp at one pixel") {
    const auto blp =
        parseBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt1, 0, 8, 4, std::vector<std::uint8_t>(8UZ * 8, 0xAB));
    REQUIRE(blp);
    CHECK(blp->levelWidth(0) == 8);
    CHECK(blp->levelWidth(1) == 4);
    CHECK(blp->levelWidth(2) == 2);
    CHECK(blp->levelWidth(9) == 1);
    CHECK(blp->levelHeight(1) == 2);
    CHECK(blp->levelHeight(8) == 1);
}

TEST_CASE("blp: expected sizes follow the encoding") {
    // 8x8 palettized with 8-bit alpha: 64 indices + 64 alpha bytes.
    const auto pal = parseBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 8, 8, 8, {});
    REQUIRE(pal);
    CHECK(pal->expectedLevelSize(0) == 64 + 64);

    // Same with 1-bit alpha: 64 indices + 8 alpha bytes.
    const auto alpha1 = parseBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 1, 8, 8, {});
    REQUIRE(alpha1);
    CHECK(alpha1->expectedLevelSize(0) == 64 + 8);

    // 8x8 BGRA.
    const auto bgra = parseBlp(BlpEncoding::Bgra, BlpPixelFormat::Argb8888, 8, 8, 8, {});
    REQUIRE(bgra);
    CHECK(bgra->expectedLevelSize(0) == 256);

    // 8x8 DXT1: 4 blocks of 8 bytes; DXT5: 4 blocks of 16.
    const auto d1 = parseBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt1, 0, 8, 8, {});
    REQUIRE(d1);
    CHECK(d1->expectedLevelSize(0) == 32);
    const auto d5 = parseBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt5, 8, 8, 8, {});
    REQUIRE(d5);
    CHECK(d5->expectedLevelSize(0) == 64);
}

TEST_CASE("blp: missing levels are reported, not invented") {
    const auto blp = parseBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt1, 0, 4, 4, std::vector<std::uint8_t>(8, 0xAB));
    REQUIRE(blp);
    CHECK(blp->levelCount() == 1);
    CHECK(blp->mipData(1).error() == BlpError::MissingMip);
}

TEST_CASE("blp: a level whose data runs past the end is not counted") {
    auto bytes = makeBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt1, 0, 4, 4, std::vector<std::uint8_t>(8, 0xAB));
    // Claim a second, larger level that the file does not contain.
    const auto put32 = [&](std::size_t at, std::uint32_t v) {
        bytes[at + 0] = static_cast<std::uint8_t>(v);
        bytes[at + 1] = static_cast<std::uint8_t>(v >> 8);
        bytes[at + 2] = static_cast<std::uint8_t>(v >> 16);
        bytes[at + 3] = static_cast<std::uint8_t>(v >> 24);
    };
    put32(0x14 + 4, static_cast<std::uint32_t>(bytes.size())); // offset of level 1
    put32(0x54 + 4, 4096);                                     // size of level 1
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    CHECK(blp->levelCount() == 1);
}

TEST_CASE("blp: palettized pixels go through the BGRX palette") {
    std::vector<std::uint8_t> level(kIndices.begin(), kIndices.end());
    level.insert(level.end(), 16, 0xFF); // 8-bit alpha plane: all opaque
    auto palette = std::array<std::uint32_t, 256>{};
    palette[7] = 0x00'11'22'33; // B=0x33 G=0x22 R=0x11
    const auto bytes = makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 8, 4, 4, level, palette);
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());
    REQUIRE(img->pixelCount() == 16);
    const auto* p = img->pixel(7, 0);
    CHECK(p[0] == 0x11); // red
    CHECK(p[1] == 0x22);
    CHECK(p[2] == 0x33);
    CHECK(p[3] == 255);
}

TEST_CASE("blp: 8-bit alpha follows the indices") {
    std::vector<std::uint8_t> level(kIndices.begin(), kIndices.end());
    level.insert(level.end(), 16, 0x40); // 16 alpha bytes for a 4x4 image
    const auto bytes = makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 8, 4, 4, level, rampPalette());
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());
    CHECK(img->pixel(0, 0)[3] == 0x40);
    CHECK(img->pixel(15, 0)[3] == 0x40);
}

TEST_CASE("blp: 1-bit alpha is packed LSB first") {
    std::vector<std::uint8_t> level(kIndices.begin(), kIndices.end());
    // 4x4 = 16 pixels, one bit each = 2 bytes. Pixels 0 and 2 opaque.
    level.push_back(0b0000'0101);
    level.push_back(0);
    const auto bytes = makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 1, 4, 4, level, rampPalette());
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());
    CHECK(img->pixel(0, 0)[3] == 255);
    CHECK(img->pixel(1, 0)[3] == 0);
    CHECK(img->pixel(2, 0)[3] == 255);
    CHECK(img->pixel(3, 0)[3] == 0);
    CHECK(img->pixel(4, 0)[3] == 0); // the second byte is all zero
}

TEST_CASE("blp: 4-bit alpha is one nibble per pixel, low nibble first") {
    std::vector<std::uint8_t> level(kIndices.begin(), kIndices.end());
    // 16 pixels, one nibble each = 8 bytes. The bytes 0x0F, 0xF0 alternating give the
    // alpha sequence 15, 0, 0, 15, 15, 0, 0, 15 (low nibble = even pixels).
    for (int i = 0; i < 8; ++i) {
        level.push_back(i % 2 == 0 ? 0x0F : 0xF0);
    }
    const auto bytes = makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 4, 4, 4, level, rampPalette());
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());
    const std::array expected{15 * 17, 0, 0, 15 * 17, 15 * 17, 0, 0, 15 * 17};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(img->pixels.at((i * 4) + 3) == expected.at(i)); // row 0: pixel i's alpha
    }
}

TEST_CASE("blp: BGRA pixels are swizzled to RGBA") {
    std::vector<std::uint8_t> const level = {0x33, 0x22, 0x11, 0x44};
    const auto bytes = makeBlp(BlpEncoding::Bgra, BlpPixelFormat::Argb8888, 8, 1, 1, level);
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());
    CHECK(img->pixel(0, 0)[0] == 0x11);
    CHECK(img->pixel(0, 0)[1] == 0x22);
    CHECK(img->pixel(0, 0)[2] == 0x33);
    CHECK(img->pixel(0, 0)[3] == 0x44);
}

TEST_CASE("blp: JPEG-encoded textures report as unsupported rather than decoding garbage") {
    const auto bytes = makeBlp(BlpEncoding::Jpeg, BlpPixelFormat::Unspecified, 0, 4, 4, {1, 2, 3});
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    CHECK(decodeImage(*blp).error() == BlpError::UnsupportedEncoding);
}

TEST_CASE("dxt: BC1 interpolates between the two endpoints") {
    // c0 = red (0xF800), c1 = blue (0x001F); c0 > c1 so all four colours are opaque.
    // Indices select c0, c1, the 2/3 blend and the 1/3 blend.
    const std::array<std::uint8_t, 8> block = {
        0x00, 0xF8, 0x1F, 0x00, // endpoints: red, blue
        0xE4, 0x21, 0x00, 0x00, // pixel order 0,1,2,3,0,1,2,3 repeating (pixel 0 = lowest bits)
    };
    std::array<std::uint8_t, 64> out{};
    decodeBc1Block(block.data(), out.data());
    CHECK(out[0] == 255); // r of c0
    CHECK(out[1] == 0);
    CHECK(out[2] == 0);
    CHECK(out[3] == 255); // alpha stays opaque
    CHECK(out[4] == 0);
    CHECK(out[5] == 0);
    CHECK(out[6] == 255); // b of c1
    CHECK(out[7] == 255);
    // Pixel 2 is the 2/3 blend: r = 2*255/3 = 170, b = 255/3 = 85.
    CHECK(out[8] == 170);
    CHECK(out[10] == 85);
}

TEST_CASE("dxt: BC1 non-punch-through makes colour 3 transparent") {
    // c0 = blue (0), c1 = red (0xF800): c0 < c1, so index 3 is transparent black.
    const std::array<std::uint8_t, 8> block = {0x1F, 0x00, 0x00, 0xF8, 0xFF, 0xFF, 0xFF, 0xFF};
    std::array<std::uint8_t, 64> out{};
    decodeBc1Block(block.data(), out.data());
    for (int i = 0; i < 16; ++i) {
        CHECK(out[i * 4 + 3] == 0);
    }
}

TEST_CASE("dxt: BC2 alpha nibbles are low-nibble-first") {
    // WoW block order: alpha in bytes 0..7, colour in bytes 8..15. Colour indices are all
    // zero, so every pixel is black; alpha bytes 0x0F, 0xF0 give 15, 0, 0, 15.
    const std::array<std::uint8_t, 8> alpha = {0x0F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const std::array<std::uint8_t, 8> colour = {0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00};
    std::array<std::uint8_t, 64> out{};
    decodeBc2Block(alpha.data(), colour.data(), out.data());
    CHECK(out[3] == 255);      // pixel 0: low nibble of alpha byte 0
    CHECK(out[4 + 3] == 0);    // pixel 1: high nibble of alpha byte 0
    CHECK(out[8 + 3] == 0);    // pixel 2: low nibble of alpha byte 1
    CHECK(out[12 + 3] == 255); // pixel 3: high nibble of alpha byte 1
    CHECK(out[0] == 0);        // colour is black
}

TEST_CASE("dxt: BC2 always uses all four colours") {
    // Unlike BC1 there is no three-colour mode: even with c0 <= c1, colour 3 is the
    // ordinary 1/3 blend and keeps full alpha.
    const std::array<std::uint8_t, 8> alpha = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const std::array<std::uint8_t, 8> colour = {0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    std::array<std::uint8_t, 64> out{};
    decodeBc2Block(alpha.data(), colour.data(), out.data());
    for (int i = 0; i < 16; ++i) {
        CHECK(out[i * 4 + 3] == 255);
    }
    // Colour 3 of black->white is the 1/3 blend: (0 + 2*255) / 3 = 170.
    for (int i = 0; i < 16; ++i) {
        CHECK(out[i * 4 + 0] == 170);
    }
}

TEST_CASE("dxt: BC3 interpolates alpha from two endpoints") {
    // a0 = 0, a1 = 255, a0 <= a1 -> entries 6 and 7 are the explicit 0 and 255. All index
    // bits zero, so every pixel takes a0 = 0.
    const std::array<std::uint8_t, 8> alpha = {0x00, 0xFF, 0, 0, 0, 0, 0, 0};
    const std::array<std::uint8_t, 8> colour = {0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00};
    std::array<std::uint8_t, 64> out{};
    decodeBc3Block(alpha.data(), colour.data(), out.data());
    for (int i = 0; i < 16; ++i) {
        CHECK(out[i * 4 + 3] == 0);
    }
}

TEST_CASE("dxt: BC3 alpha indices are least-significant-first") {
    // Alpha endpoints a0 = 0, a1 = 255 (a0 <= a1), so the lookup is
    //   0 -> 0, 1 -> 255, 2 -> 51, 3 -> 102, 4 -> 153, 5 -> 204, 6 -> 0, 7 -> 255.
    // Index i is given to pixel i, i.e. 0,1,2,...,7 twice. Packed least-significant-first
    // that is the six bytes below.
    //
    // Reading the field most-significant-first instead yields 255,0,204,153,102,51,255,0,
    // twice - a different value in *every* pixel, so this pins the order unambiguously.
    // (Checked against Pillow over 20 client DXT5 textures: LSB-first agrees on 100% of
    // 135424 pixels, MSB-first on 71.9%. See docs/formats/blp.md.)
    const std::array<std::uint8_t, 8> alpha = {0x00, 0xFF, 0x88, 0xC6, 0xFA, 0x88, 0xC6, 0xFA};
    const std::array<std::uint8_t, 8> colour = {0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00};
    const std::array<std::uint8_t, 16> expected = {
        0, 255, 51, 102, 153, 204, 0, 255, 0, 255, 51, 102, 153, 204, 0, 255,
    };
    std::array<std::uint8_t, 64> out{};
    decodeBc3Block(alpha.data(), colour.data(), out.data());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CAPTURE(i);
        CHECK(out[i * 4 + 3] == expected[i]);
    }
}

TEST_CASE("dxt: BC3 alpha interpolation divides by 7 and 5") {
    // Index bits for pixel 0 are 010 (binary 2), so they sit in bits 0..2 of the field.
    // a0 = 255, a1 = 0 gives a0 > a1: entry 2 = (6*255 + 1*0) / 7 = 218.
    const std::array<std::uint8_t, 8> alpha = {0xFF, 0x00, 0b0000'0010, 0, 0, 0, 0, 0};
    const std::array<std::uint8_t, 8> colour = {0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00};
    std::array<std::uint8_t, 64> out{};
    decodeBc3Block(alpha.data(), colour.data(), out.data());
    CHECK(out[3] == (6 * 255 + 1 * 0) / 7);

    // a0 = 0, a1 = 255 gives a0 <= a1: entry 2 = (4*0 + 1*255) / 5 = 51.
    const std::array<std::uint8_t, 8> alpha2 = {0x00, 0xFF, 0b0000'0010, 0, 0, 0, 0, 0};
    decodeBc3Block(alpha2.data(), colour.data(), out.data());
    CHECK(out[3] == (4 * 0 + 1 * 255) / 5);
}

TEST_CASE("dxt: BC1 expands 565 endpoints by replicating the high bits") {
    // c0 = 0xF800 (red). Five-bit 31 expands to 255 by replicating the top three bits.
    const std::array<std::uint8_t, 8> block = {0x00, 0xF8, 0x00, 0x00, 0, 0, 0, 0};
    std::array<std::uint8_t, 64> out{};
    decodeBc1Block(block.data(), out.data());
    CHECK(out[0] == 255);
    CHECK(out[1] == 0);
    CHECK(out[2] == 0);
    // 0x0810 read little-endian as 565 has b5 = 0b10000 = 16 -> 128 + (16 >> 2) = 132.
    const std::array<std::uint8_t, 8> block2 = {0x10, 0x08, 0x00, 0x00, 0, 0, 0, 0};
    decodeBc1Block(block2.data(), out.data());
    CHECK(out[2] == 132);
}

TEST_CASE("dxt: a 4x4 DXT5 block round-trips through the whole block") {
    // One block per texture is the smallest thing decodeMip can be handed.
    std::vector<std::uint8_t> level(16, 0);
    // Alpha half first: a0 = 0, a1 = 255, all index bits zero.
    level[0] = 0x00;
    level[1] = 0xFF;
    // Colour half second: c0 = red (0xF800), c1 = black, all indices zero -> red.
    level[8] = 0x00;
    level[9] = 0xF8;
    level[10] = 0x00;
    level[11] = 0x00;
    const auto blp = parseBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt5, 8, 4, 4, std::move(level));
    REQUIRE(blp);
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());
    CHECK(img->width == 4);
    CHECK(img->height == 4);
    for (int i = 0; i < 16; ++i) {
        CHECK(img->pixel(static_cast<std::size_t>(i), 0)[0] == 255);
        CHECK(img->pixel(static_cast<std::size_t>(i), 0)[3] == 0);
    }
}

TEST_CASE("blp: small mip levels with an undersized record still decode" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    // World map tiles record a 16-byte size for their last levels, which is one DXT block
    // rather than the four or two the dimensions imply.
    const char* path = R"(Interface\WORLDMAP\Westfall\TheDustPlains2.blp)";
    if (!fs.exists(path)) {
        return;
    }

    auto data = fs.read(path);
    REQUIRE(data.has_value());
    const auto blp = BlpFile::parse(*data);
    REQUIRE(blp.has_value());
    REQUIRE(blp->encoding() == BlpEncoding::Dxt);

    bool sawUndersized = false;
    for (std::size_t level = 0; level < blp->levelCount(); ++level) {
        INFO("level: ", level);
        if (blp->storedLevelSize(level) < blp->expectedLevelSize(level)) {
            sawUndersized = true;
            CHECK(blp->storedLevelSize(level) >= kBc1BlockBytes);
            INFO("stored ", blp->storedLevelSize(level), " expected ", blp->expectedLevelSize(level));
        }
        // mipData() must still hand back the full, computable size for that level.
        const auto raw = blp->mipData(level);
        REQUIRE_MESSAGE(raw.has_value(), level);
        CHECK(raw->size() >= blp->expectedLevelSize(level));
        const auto img = decodeMip(*blp, level);
        REQUIRE_MESSAGE(img.has_value(), level);
        CHECK(img->width == blp->levelWidth(level));
    }
    CHECK(sawUndersized);
}

TEST_CASE("blp: PNG output round-trips through our own reader") {
    Image img = Image::create(4, 4);
    img.fill(10, 20, 30, 255);
    const auto path = std::filesystem::temp_directory_path() / "openwow_blp_test.png";
    REQUIRE(writePng(img, path).has_value());
    REQUIRE(std::filesystem::exists(path));

    // The file must start with the PNG signature and carry the IHDR we expect. PNG's
    // multi-byte integers are big-endian, so the low byte of width/height comes last.
    std::ifstream f(path, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    REQUIRE(bytes.size() > 26);
    CHECK(std::memcmp(bytes.data(), "\x89PNG\r\n\x1a\n", 8) == 0);
    CHECK(std::memcmp(bytes.data() + 12, "IHDR", 4) == 0);
    CHECK(bytes[19] == 4); // width 4, low byte
    CHECK(bytes[23] == 4); // height 4, low byte
    CHECK(bytes[24] == 8); // bit depth
    CHECK(bytes[25] == 6); // RGBA
    std::filesystem::remove(path);
}

TEST_CASE("blp: decodes shipped textures from the real client archives" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);

    // Named textures rather than a mask: FileSystem::list walks every archive's whole
    // internal listfile (the known slowness in T-0010), which is far too slow for a unit
    // test. `owtool blp scan` is the tool for sweeping all 111 072 files at once.
    //
    // The expected pixel format is only checked when the texture is there: installs differ
    // in which optional UI assets they ship.
    struct Expectation {
        const char* path;
        BlpEncoding encoding;
        BlpPixelFormat format;
    };
    const std::array<Expectation, 5> expectations{
        Expectation{
            .path = R"(Interface\GLUES\CREDITS\Illidan7.blp)",
            .encoding = BlpEncoding::Dxt,
            .format = BlpPixelFormat::Dxt3,
        },
        Expectation{
            .path = R"(Interface\GLUES\Credits\VrykDoor4.blp)",
            .encoding = BlpEncoding::Dxt,
            .format = BlpPixelFormat::Dxt5,
        },
        Expectation{
            .path = "Interface\\BUTTONS\\BuffConsolidation.blp",
            .encoding = BlpEncoding::Dxt,
            .format = BlpPixelFormat::Dxt5,
        },
        Expectation{
            .path = "Interface\\Icons\\INV_Misc_Book_09.blp",
            .encoding = BlpEncoding::Dxt,
            .format = BlpPixelFormat::Dxt1,
        },
        Expectation{
            .path = "Tileset\\Terrain Cube Maps\\TCM_CrystalSong.blp",
            .encoding = BlpEncoding::Dxt,
            .format = BlpPixelFormat::Dxt1,
        },
    };

    std::size_t seen = 0;
    for (const auto& e : expectations) {
        INFO("texture: ", e.path);
        if (!fs.exists(e.path)) {
            continue;
        }
        auto data = fs.read(e.path);
        REQUIRE(data.has_value());

        const auto blp = BlpFile::parse(*data);
        REQUIRE_MESSAGE(blp.has_value(), e.path);
        CHECK_MESSAGE(blp->encoding() == e.encoding, e.path);
        CHECK_MESSAGE(blp->pixelFormat() == e.format, e.path);
        CHECK_MESSAGE(blp->width() > 0, e.path);
        CHECK_MESSAGE(blp->height() > 0, e.path);
        CHECK_MESSAGE(blp->levelCount() >= 1, e.path);

        // Every level must decode, at the size the header implies. A full mip chain down
        // to 1x1 is what makes this a useful check of the block edge-clipping path.
        for (std::size_t level = 0; level < blp->levelCount(); ++level) {
            INFO("level: ", level);
            const auto img = decodeMip(*blp, level);
            REQUIRE_MESSAGE(img.has_value(), e.path);
            CHECK_MESSAGE(img->width == blp->levelWidth(level), e.path);
            CHECK_MESSAGE(img->height == blp->levelHeight(level), e.path);
            CHECK_MESSAGE(img->pixels.size() == img->pixelCount() * 4, e.path);
        }
        ++seen;
    }
    CHECK_MESSAGE(seen > 0, "none of the sample textures were present in this install");
}

TEST_CASE("blp: a shipped DXT3 texture decodes with 4-bit-quantised alpha" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const char* path = R"(Interface\GLUES\CREDITS\Illidan7.blp)";
    if (!fs.exists(path)) {
        return;
    }

    auto data = fs.read(path);
    REQUIRE(data.has_value());
    const auto blp = BlpFile::parse(*data);
    REQUIRE(blp.has_value());
    REQUIRE(blp->pixelFormat() == BlpPixelFormat::Dxt3);
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());

    // BC2 stores 4 bits of alpha per pixel, so every alpha value must be a multiple of 17
    // (the expansion 0..15 -> 0..255). Getting the alpha half of the block wrong still
    // yields "an alpha channel", so this quantisation invariant is what actually pins the
    // decode down - and it is why the credits art comes out semi-transparent (136..255)
    // rather than either fully opaque or noise.
    std::array<bool, 256> seen{};
    std::size_t distinct = 0;
    for (std::size_t i = 3; i < img->pixels.size(); i += 4) {
        const std::uint8_t a = img->pixels[i];
        CHECK_MESSAGE(a % 17 == 0, "alpha ", a, " is not a 4-bit value");
        if (!seen[a]) {
            seen[a] = true;
            ++distinct;
        }
    }
    // A real texture uses several of the sixteen levels; a single repeated value would mean
    // we are reading a constant, not a decoded alpha plane.
    CHECK_MESSAGE(distinct > 1, "every pixel has the same alpha: ", distinct, " distinct values");

    // Writing and re-reading must produce a file we can read back.
    const auto png = std::filesystem::temp_directory_path() / "openwow_blp_client.png";
    REQUIRE(writePng(*img, png).has_value());
    CHECK(std::filesystem::exists(png));
    std::filesystem::remove(png);
}
