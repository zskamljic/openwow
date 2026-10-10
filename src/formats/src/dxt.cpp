#include "ow/formats/dxt.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace ow::formats {
namespace {

// BC1/2/3 colour endpoints are RGB565 packed little-endian.
struct Color888 {
    std::uint8_t r, g, b;
};

[[nodiscard]] std::uint16_t read16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8));
}

// 5/6 bits to 8 by replicating the high bits into the low ones.
[[nodiscard]] Color888 unpack565(std::uint16_t v) {
    const std::uint8_t r5 = static_cast<std::uint8_t>((v >> 11) & 0x1F);
    const std::uint8_t g6 = static_cast<std::uint8_t>((v >> 5) & 0x3F);
    const std::uint8_t b5 = static_cast<std::uint8_t>(v & 0x1F);
    return Color888{static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2)), static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4)),
                   static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2))};
}

// Builds the four-entry colour ramp shared by BC1/2/3.
//
// BC1 has a "punch-through" alpha mode: when c0 > c1 the ramp is the usual four
// interpolated colours; otherwise colour 3 becomes transparent black and the texture
// only ever uses three. BC2/BC3 store alpha separately, so they always use the plain
// four-colour ramp regardless of how the endpoints compare.
void buildPalette(const std::uint8_t* block, std::array<Color888, 4>& pal, bool punchThrough) {
    const std::uint16_t raw0 = read16(block);
    const std::uint16_t raw1 = read16(block + 2);
    const Color888 c0 = unpack565(raw0);
    const Color888 c1 = unpack565(raw1);
    pal[0] = c0;
    pal[1] = c1;
    punchThrough = raw0 > raw1;
    if (punchThrough) {
        pal[2] = Color888{static_cast<std::uint8_t>((2 * c0.r + c1.r) / 3),
                          static_cast<std::uint8_t>((2 * c0.g + c1.g) / 3),
                          static_cast<std::uint8_t>((2 * c0.b + c1.b) / 3)};
        pal[3] = Color888{static_cast<std::uint8_t>((c0.r + 2 * c1.r) / 3),
                          static_cast<std::uint8_t>((c0.g + 2 * c1.g) / 3),
                          static_cast<std::uint8_t>((c0.b + 2 * c1.b) / 3)};
    } else {
        pal[2] = Color888{static_cast<std::uint8_t>((c0.r + c1.r) / 2),
                          static_cast<std::uint8_t>((c0.g + c1.g) / 2),
                          static_cast<std::uint8_t>((c0.b + c1.b) / 2)};
        pal[3] = Color888{0, 0, 0};
    }
}

void writePixel(std::uint8_t* out, const Color888& c, std::uint8_t a) {
    out[0] = c.r;
    out[1] = c.g;
    out[2] = c.b;
    out[3] = a;
}

// The 16 colour indices of a BC block as one 32-bit little-endian field.
[[nodiscard]] std::uint32_t readColorIndices(const std::uint8_t* block) {
    return static_cast<std::uint32_t>(block[4]) | (static_cast<std::uint32_t>(block[5]) << 8) |
           (static_cast<std::uint32_t>(block[6]) << 16) | (static_cast<std::uint32_t>(block[7]) << 24);
}

// Decodes the 16 colour indices (2 bits each, pixel 0 in the lowest bits) shared by BC1/2/3.
void decodeColorIndices(const std::uint8_t* block, std::uint8_t* out16, const std::array<Color888, 4>& pal) {
    const std::uint32_t bits = readColorIndices(block);
    for (int i = 0; i < 16; ++i) {
        const auto idx = static_cast<std::size_t>((bits >> (i * 2)) & 0x3);
        writePixel(out16 + i * 4, pal[idx], 255);
    }
}

// BC4/BC5 alpha block: 8 interpolated values from two 8-bit endpoints, 3 bits per pixel,
// again most-significant-first: pixel 0 takes the top three bits of the 48-bit field.
void decodeAlphaBlock(const std::uint8_t* block, std::uint8_t* out16) {
    const std::uint8_t a0 = block[0];
    const std::uint8_t a1 = block[1];
    std::array<std::uint8_t, 8> pal{};
    pal[0] = a0;
    pal[1] = a1;
    if (a0 > a1) {
        // Six interpolated values, stepping over 7 intervals.
        for (int i = 1; i < 7; ++i) {
            pal[static_cast<std::size_t>(i + 1)] =
                static_cast<std::uint8_t>((static_cast<unsigned>(7 - i) * a0 + static_cast<unsigned>(i) * a1) / 7);
        }
    } else {
        // Four interpolated values over 5 intervals, then the explicit 0 and 255.
        for (int i = 1; i < 5; ++i) {
            pal[static_cast<std::size_t>(i + 1)] =
                static_cast<std::uint8_t>((static_cast<unsigned>(5 - i) * a0 + static_cast<unsigned>(i) * a1) / 5);
        }
        pal[6] = 0;
        pal[7] = 255;
    }
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= static_cast<std::uint64_t>(block[2 + i]) << (i * 8);
    for (int i = 0; i < 16; ++i) out16[i] = pal[(bits >> (45 - i * 3)) & 0x7];
}

} // namespace

void decodeBc1Block(const std::uint8_t* block, std::uint8_t* out16) {
    std::array<Color888, 4> pal{};
    bool punchThrough = false;
    buildPalette(block, pal, punchThrough);
    decodeColorIndices(block, out16, pal);
    // In the three-colour mode colour 3 is the transparent entry, so alpha follows it.
    if (!punchThrough) {
        const std::uint32_t bits = readColorIndices(block);
        for (int i = 0; i < 16; ++i) {
            if (((bits >> (i * 2)) & 0x3) == 3) out16[i * 4 + 3] = 0;
        }
    }
}

void decodeBc2Block(const std::uint8_t* block, std::uint8_t* out16) {
    std::array<Color888, 4> pal{};
    buildPalette(block, pal, /*punchThrough=*/true); // BC2 always uses all four colours
    decodeColorIndices(block, out16, pal);
    // Bytes 8..15 hold eight pairs of 4-bit alpha values. Unlike the colour indices,
    // these are stored most-significant-nibble first, two pixels per byte.
    for (std::size_t row = 0; row < 4; ++row) {
        const std::uint8_t b0 = block[8 + row * 2 + 0];
        const std::uint8_t b1 = block[8 + row * 2 + 1];
        out16[(row * 4 + 0) * 4 + 3] = static_cast<std::uint8_t>((b0 >> 4) * 17);
        out16[(row * 4 + 1) * 4 + 3] = static_cast<std::uint8_t>((b0 & 0x0F) * 17);
        out16[(row * 4 + 2) * 4 + 3] = static_cast<std::uint8_t>((b1 >> 4) * 17);
        out16[(row * 4 + 3) * 4 + 3] = static_cast<std::uint8_t>((b1 & 0x0F) * 17);
    }
}

void decodeBc3Block(const std::uint8_t* block, std::uint8_t* out16) {
    std::array<Color888, 4> pal{};
    buildPalette(block, pal, /*punchThrough=*/true); // BC3 always uses all four colours
    decodeColorIndices(block, out16, pal);
    std::uint8_t alpha[16]{};
    decodeAlphaBlock(block + 8, alpha);
    for (int i = 0; i < 16; ++i) out16[i * 4 + 3] = alpha[static_cast<std::size_t>(i)];
}

void decodeBc4Block(const std::uint8_t* block, std::uint8_t* out16) {
    std::uint8_t alpha[16]{};
    decodeAlphaBlock(block, alpha);
    for (int i = 0; i < 16; ++i) {
        const std::uint8_t a = alpha[static_cast<std::size_t>(i)];
        out16[i * 4 + 0] = a;
        out16[i * 4 + 1] = a;
        out16[i * 4 + 2] = a;
        out16[i * 4 + 3] = 255;
    }
}

} // namespace ow::formats