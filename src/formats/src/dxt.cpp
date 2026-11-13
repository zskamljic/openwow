#include "ow/formats/dxt.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace ow::formats {
namespace {

struct Rgb888 {
    std::uint8_t r, g, b;
};

[[nodiscard]] std::uint16_t read16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8));
}

// 5/6 bits to 8 by replicating the high bits, per the S3TC specification. This is also
// what the GPU's fixed-function decoder does, so the CPU path matches texture upload.
[[nodiscard]] Rgb888 unpack565(std::uint16_t v) {
    const std::uint8_t r5 = static_cast<std::uint8_t>((v >> 11) & 0x1F);
    const std::uint8_t g6 = static_cast<std::uint8_t>((v >> 5) & 0x3F);
    const std::uint8_t b5 = static_cast<std::uint8_t>(v & 0x1F);
    return Rgb888{
        .r = static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2)),
        .g = static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4)),
        .b = static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2)),
    };
}

// The four interpolated colours of the BC1/2/3 ramp, from the two 565 endpoints.
//
// `punchThrough` selects BC1's three-colour mode: when it is false the endpoints
// compared in the "c0 <= c1" order and colour 3 becomes transparent black, leaving only
// three usable colours. BC2 and BC3 store alpha separately and always use the plain
// four-colour ramp, so callers pass punchThrough = true unconditionally there.
void buildPalette(const std::uint8_t* colour8, std::array<Rgb888, 4>& pal, bool punchThrough) {
    const Rgb888 c0 = unpack565(read16(colour8));
    const Rgb888 c1 = unpack565(read16(colour8 + 2));
    pal[0] = c0;
    pal[1] = c1;
    if (punchThrough) {
        pal[2] = Rgb888{
            .r = static_cast<std::uint8_t>((2 * c0.r + c1.r) / 3),
            .g = static_cast<std::uint8_t>((2 * c0.g + c1.g) / 3),
            .b = static_cast<std::uint8_t>((2 * c0.b + c1.b) / 3),
        };
        pal[3] = Rgb888{
            .r = static_cast<std::uint8_t>((c0.r + 2 * c1.r) / 3),
            .g = static_cast<std::uint8_t>((c0.g + 2 * c1.g) / 3),
            .b = static_cast<std::uint8_t>((c0.b + 2 * c1.b) / 3),
        };
    } else {
        pal[2] = Rgb888{
            .r = static_cast<std::uint8_t>((c0.r + c1.r) / 2),
            .g = static_cast<std::uint8_t>((c0.g + c1.g) / 2),
            .b = static_cast<std::uint8_t>((c0.b + c1.b) / 2),
        };
        pal[3] = Rgb888{.r = 0, .g = 0, .b = 0};
    }
}

// The 16 colour indices occupy colour8[4..7] as a little-endian u32, pixel 0 in the
// lowest two bits.
[[nodiscard]] std::uint32_t colourIndices(const std::uint8_t* colour8) {
    return static_cast<std::uint32_t>(colour8[4]) | (static_cast<std::uint32_t>(colour8[5]) << 8) |
           (static_cast<std::uint32_t>(colour8[6]) << 16) | (static_cast<std::uint32_t>(colour8[7]) << 24);
}

void writePixel(std::uint8_t* out, const Rgb888& c, std::uint8_t a) {
    out[0] = c.r;
    out[1] = c.g;
    out[2] = c.b;
    out[3] = a;
}

// BC4/BC5 alpha block: eight interpolated values from two 8-bit endpoints, three bits
// per pixel, pixel 0 in the *lowest* bits. With a0 > a1 there are six interpolated
// entries stepping over 7 intervals; with a0 <= a1 there are four over 5 intervals,
// followed by the explicit 0 and 255 at indices 6 and 7.
// NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic) the 8-byte BC4/BC5 alpha block and the
// 16-pixel alpha plane are bounded by the caller's block decode (bounds checked at the parse boundary)
void decodeAlphaIndices(const std::uint8_t* alpha8, std::uint8_t* out16) {
    const std::uint8_t a0 = alpha8[0];
    const std::uint8_t a1 = alpha8[1];
    std::array<std::uint8_t, 8> pal{};
    pal[0] = a0;
    pal[1] = a1;
    if (a0 > a1) {
        for (unsigned i = 1; i < 7; ++i) {
            pal[i + 1] = static_cast<std::uint8_t>(((7 - i) * a0 + i * a1) / 7);
        }
    } else {
        for (unsigned i = 1; i < 5; ++i) {
            pal[i + 1] = static_cast<std::uint8_t>(((5 - i) * a0 + i * a1) / 5);
        }
        pal[6] = 0;
        pal[7] = 255;
    }
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= static_cast<std::uint64_t>(alpha8[2 + i]) << (i * 8);
    }
    for (int i = 0; i < 16; ++i) {
        out16[i] = pal[static_cast<std::size_t>((bits >> (i * 3)) & 0x7)];
    }
}
// NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)

} // namespace

// NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic) a 4x4 block's 16 RGBA pixels, sized by the caller
void decodeBc1Block(const std::uint8_t* colour8, std::uint8_t* out16) {
    const std::uint16_t c0 = read16(colour8);
    const std::uint16_t c1 = read16(colour8 + 2);
    std::array<Rgb888, 4> pal{};
    buildPalette(colour8, pal, /*punchThrough=*/c0 > c1);
    const std::uint32_t code = colourIndices(colour8);
    const bool threeColours = c0 <= c1;
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t idx = (code >> (i * 2)) & 0x3;
        writePixel(out16 + (static_cast<std::ptrdiff_t>(i) * 4), pal[idx],
                   (threeColours && idx == 3) ? std::uint8_t{0} : std::uint8_t{255});
    }
}

void decodeBc2Block(const std::uint8_t* alpha8, const std::uint8_t* colour8, std::uint8_t* out16) {
    std::array<Rgb888, 4> pal{};
    buildPalette(colour8, pal, /*punchThrough=*/true);
    const std::uint32_t code = colourIndices(colour8);
    for (int i = 0; i < 16; ++i) {
        writePixel(out16 + (static_cast<std::ptrdiff_t>(i) * 4), pal[(code >> (i * 2)) & 0x3], 255);
    }
    // Two pixels per byte, low nibble first; a nibble expands to 8 bits by *17.
    for (int row = 0; row < 4; ++row) {
        const std::uint8_t b0 = alpha8[row * 2 + 0];
        const std::uint8_t b1 = alpha8[row * 2 + 1];
        out16[(row * 4 + 0) * 4 + 3] = static_cast<std::uint8_t>((b0 & 0x0F) * 17);
        out16[(row * 4 + 1) * 4 + 3] = static_cast<std::uint8_t>((b0 >> 4) * 17);
        out16[(row * 4 + 2) * 4 + 3] = static_cast<std::uint8_t>((b1 & 0x0F) * 17);
        out16[(row * 4 + 3) * 4 + 3] = static_cast<std::uint8_t>((b1 >> 4) * 17);
    }
}

void decodeBc3Block(const std::uint8_t* alpha8, const std::uint8_t* colour8, std::uint8_t* out16) {
    std::array<Rgb888, 4> pal{};
    buildPalette(colour8, pal, /*punchThrough=*/true);
    const std::uint32_t code = colourIndices(colour8);
    std::array<std::uint8_t, 16> alpha{};
    decodeAlphaIndices(alpha8, alpha.data());
    for (int i = 0; i < 16; ++i) {
        writePixel(out16 + (static_cast<std::ptrdiff_t>(i) * 4), pal[(code >> (i * 2)) & 0x3], alpha[i]);
    }
}

// NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)

void decodeBc4Block(const std::uint8_t* alpha8, std::uint8_t* out16) {
    std::array<std::uint8_t, 16> alpha{};
    decodeAlphaIndices(alpha8, alpha.data());
    for (int i = 0; i < 16; ++i) {
        out16[i * 4 + 0] = alpha[i];
        out16[i * 4 + 1] = alpha[i];
        out16[i * 4 + 2] = alpha[i];
        out16[i * 4 + 3] = 255;
    }
}

} // namespace ow::formats
