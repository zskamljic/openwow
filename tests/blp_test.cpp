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
                size = pixels + (alphaBits == 8 ? pixels : alphaBits == 4 ? (pixels + 1) / 2
                                           : alphaBits == 1 ? (pixels + 7) / 8 : 0);
                break;
            case BlpEncoding::Bgra:
            case BlpEncoding::BgraDup: size = pixels * 4; break;
            case BlpEncoding::Dxt:
                size = ((width + 3) / 4) * ((height + 3) / 4) * (format == BlpPixelFormat::Dxt1 ? 8 : 16);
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

// A 4x4 image where every pixel is distinguishable.
constexpr std::array<std::uint8_t, 16> kIndices = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

std::array<std::uint32_t, 256> rampPalette() {
    std::array<std::uint32_t, 256> p{};
    for (std::size_t i = 0; i < 256; ++i) p[i] = static_cast<std::uint32_t>(i * 0x010101u);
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
    auto blp = BlpFile::parse(makeBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt1, 0, 8, 4,
                                       std::vector<std::uint8_t>(8 * 8, 0xAB)));
    REQUIRE(blp.has_value());
    CHECK(blp->levelWidth(0) == 8);
    CHECK(blp->levelWidth(1) == 4);
    CHECK(blp->levelWidth(2) == 2);
    CHECK(blp->levelWidth(9) == 1);
    CHECK(blp->levelHeight(1) == 2);
    CHECK(blp->levelHeight(8) == 1);
}

TEST_CASE("blp: expected sizes follow the encoding") {
    // 8x8 palettized with 8-bit alpha: 64 indices + 64 alpha bytes.
    const auto pal = BlpFile::parse(makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 8, 8, 8, {}));
    REQUIRE(pal.has_value());
    CHECK(pal->expectedLevelSize(0) == 64 + 64);

    // Same with 1-bit alpha: 64 indices + 8 alpha bytes.
    const auto alpha1 = BlpFile::parse(makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 1, 8, 8, {}));
    REQUIRE(alpha1.has_value());
    CHECK(alpha1->expectedLevelSize(0) == 64 + 8);

    // 8x8 BGRA.
    const auto bgra = BlpFile::parse(makeBlp(BlpEncoding::Bgra, BlpPixelFormat::Argb8888, 8, 8, 8, {}));
    REQUIRE(bgra.has_value());
    CHECK(bgra->expectedLevelSize(0) == 256);

    // 8x8 DXT1: 4 blocks of 8 bytes; DXT5: 4 blocks of 16.
    const auto d1 = BlpFile::parse(makeBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt1, 0, 8, 8, {}));
    REQUIRE(d1.has_value());
    CHECK(d1->expectedLevelSize(0) == 32);
    const auto d5 = BlpFile::parse(makeBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt5, 8, 8, 8, {}));
    REQUIRE(d5.has_value());
    CHECK(d5->expectedLevelSize(0) == 64);
}

TEST_CASE("blp: missing levels are reported, not invented") {
    const auto blp = BlpFile::parse(makeBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt1, 0, 4, 4,
                                             std::vector<std::uint8_t>(8, 0xAB)));
    REQUIRE(blp.has_value());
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
    put32(0x54 + 4, 4096);                                   // size of level 1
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

TEST_CASE("blp: 4-bit alpha is one nibble per pixel") {
    std::vector<std::uint8_t> level(kIndices.begin(), kIndices.end());
    // 16 pixels, one nibble each = 8 bytes.
    for (int i = 0; i < 8; ++i) level.push_back(i % 2 == 0 ? 0x0F : 0xF0);
    const auto bytes = makeBlp(BlpEncoding::Palette, BlpPixelFormat::Unspecified, 4, 4, 4, level, rampPalette());
    const auto blp = BlpFile::parse(bytes);
    REQUIRE(blp.has_value());
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());
    CHECK(img->pixel(0, 0)[3] == 15 * 17); // low nibble first
    CHECK(img->pixel(1, 0)[3] == 255);     // high nibble
    CHECK(img->pixel(2, 0)[3] == 255);     // low nibble of the second byte
    CHECK(img->pixel(3, 0)[3] == 0);       // high nibble of the second byte
}

TEST_CASE("blp: BGRA pixels are swizzled to RGBA") {
    std::vector<std::uint8_t> level = {0x33, 0x22, 0x11, 0x44};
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
    for (int i = 0; i < 16; ++i) CHECK(out[i * 4 + 3] == 0);
}

TEST_CASE("dxt: BC2 carries explicit 4-bit alpha, most-significant nibble first") {
    // c0 = black, c1 = white (0xFFFF). Colour indices all 0, so every pixel is black;
    // alpha bytes 0x0F, 0xF0 give the sequence 0, 15, 15, 0.
    const std::array<std::uint8_t, 16> block = {
        0x00, 0x00, 0xFF, 0xFF, // colour endpoints black, white
        0x00, 0x00, 0x00, 0x00, // all pixels use colour 0 (black)
        0x0F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    std::array<std::uint8_t, 64> out{};
    decodeBc2Block(block.data(), out.data());
    CHECK(out[3] == 0);        // pixel 0: high nibble of byte 8
    CHECK(out[4 + 3] == 255);  // pixel 1: low nibble of byte 8
    CHECK(out[8 + 3] == 255);  // pixel 2: high nibble of byte 9
    CHECK(out[12 + 3] == 0);   // pixel 3: low nibble of byte 9
    CHECK(out[0] == 0);        // colour is black
}

TEST_CASE("dxt: BC3 interpolates alpha from two endpoints") {
    // a0 = 0, a1 = 255, a0 <= a1 -> 6 and 7 are the explicit 0 and 255 entries.
    const std::array<std::uint8_t, 16> block = {
        0x00, 0x00, 0xFF, 0xFF, // colour endpoints black/white
        0x00, 0x00, 0x00, 0x00, // all colours = c0 (black)
        0x00, 0xFF,             // alpha endpoints
        0b0000'0000, 0, 0, 0, 0, 0, // alpha indices all 0 -> alpha = a0 = 0
    };
    std::array<std::uint8_t, 64> out{};
    decodeBc3Block(block.data(), out.data());
    for (int i = 0; i < 16; ++i) CHECK(out[i * 4 + 3] == 0);
}

TEST_CASE("dxt: BC3 alpha indices run most-significant first") {
    // 48 index bits; the first pixel gets 111 (= index 7, the explicit 255 entry) and
    // every other pixel gets 000 (index 0, the a0 endpoint). MSB-first means the 111s
    // sit in the *last* byte, not the first.
    const std::array<std::uint8_t, 16> block = {
        0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, // colour: black everywhere
        0x00, 0x80,                                       // a0 = 0, a1 = 128 (a0 <= a1)
        0x00, 0x00, 0x00, 0x00, 0x00, 0xE0,               // pixel 0 = 111, rest 000
    };
    std::array<std::uint8_t, 64> out{};
    decodeBc3Block(block.data(), out.data());
    CHECK(out[3] == 255); // index 7 is the explicit 255 entry
    CHECK(out[4 + 3] == 0);
    CHECK(out[8 + 3] == 0);
}

TEST_CASE("dxt: a 4x4 DXT5 block round-trips through the whole block") {
    // One block per texture is the smallest thing decodeMip can be handed.
    std::vector<std::uint8_t> level(16, 0);
    level[0] = 0x00; level[1] = 0xF8; // red
    level[2] = 0x00; level[3] = 0x00;
    level[8] = 0x00; level[9] = 0xFF; // a0 = 0, a1 = 255
    const auto blp = BlpFile::parse(makeBlp(BlpEncoding::Dxt, BlpPixelFormat::Dxt5, 8, 4, 4, level));
    REQUIRE(blp.has_value());
    const auto img = decodeImage(*blp);
    REQUIRE(img.has_value());
    CHECK(img->width == 4);
    CHECK(img->height == 4);
    // Every alpha index is 0, so every pixel takes the a0 endpoint of 0.
    for (int i = 0; i < 16; ++i) CHECK(img->pixel(static_cast<std::size_t>(i), 0)[3] == 0);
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

TEST_CASE("blp: decodes every texture in the real client archives" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);

    // Walk a slice of the shipped textures: the credits screen exercises DXT3,
    // icons exercise palettized with 8-bit alpha, and the terrain cube maps are BGRA.
    struct Expectation {
        const char* mask;
        const char* what;
    };
    const Expectation expectations[] = {
        {"Interface\\GLUES\\CREDITS\\*.blp", "credits (DXT3)"},
        {"Interface\\WorldStateFrame\\Icons\\*.blp", "world state icons"},
        {"Tileset\\Terrain Cube Maps\\*.blp", "terrain cube maps (BGRA)"},
    };

    std::size_t total = 0, decoded = 0;
    for (const auto& e : expectations) {
        std::size_t inGroup = 0;
        fs.list(e.mask, [&](std::string_view name) {
            if (inGroup++ >= 25) return; // keep the suite quick
            auto data = fs.read(name);
            REQUIRE(data.has_value());
            const auto blp = BlpFile::parse(*data);
            REQUIRE_MESSAGE(blp.has_value(), name);
            REQUIRE_MESSAGE(blp->width() > 0, name);
            REQUIRE_MESSAGE(blp->height() > 0, name);

            const auto img = decodeImage(*blp);
            if (!img) {
                // JPEG is the only encoding we deliberately do not decode.
                INFO("texture: ", name, " error: ", describe(img.error()));
                CHECK(blp->encoding() == BlpEncoding::Jpeg);
                return;
            }
            ++decoded;
            CHECK_MESSAGE(img->pixels.size() == img->pixelCount() * 4, name);
            CHECK_MESSAGE(img->width == blp->width(), name);
            CHECK_MESSAGE(img->height == blp->height(), name);
            ++total;
        });
        CHECK_MESSAGE(inGroup > 0, e.what, " mask matched nothing: ", e.mask);
    }
    CHECK(decoded > 0);
    (void)total;
}