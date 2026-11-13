#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace ow::formats {

// BC1/BC2/BC3 (DXT1/DXT3/DXT5) block decoders. Hand-written so the module keeps the
// compressed blocks for GPU upload; these are only used by the CPU path (tools, tests,
// software mip generation).
//
// **Block layout differs from the textbook S3TC layout.** Blizzard stores the alpha half
// *first* and the colour half second in every 16-byte BC2/BC3 block, so a BLP block is
//   bytes  0..7  alpha, bytes 8..15 colour        (BC2 / BC3)
//   bytes  0..7  colour                           (BC1, no alpha half)
// Verified pixel-for-pixel against every DXT texture in the client credits set
// (docs/formats/blp.md).
//
// Each decoder writes 16 RGBA pixels (4 bytes each, 64 bytes total). Blocks are read
// little-endian, which is how the client stores them.

void decodeBc1Block(std::span<const std::uint8_t, 8> colour8, std::span<std::uint8_t, 64> out16);
void decodeBc2Block(std::span<const std::uint8_t, 8> alpha8, std::span<const std::uint8_t, 8> colour8,
                    std::span<std::uint8_t, 64> out16);
void decodeBc3Block(std::span<const std::uint8_t, 8> alpha8, std::span<const std::uint8_t, 8> colour8,
                    std::span<std::uint8_t, 64> out16);

// BC4/BC5 single-channel block: 8 alpha bytes in, 16 grey RGBA pixels out.
// Not used by BLP; kept because the terrain formats may need it later.
void decodeBc4Block(std::span<const std::uint8_t, 8> alpha8, std::span<std::uint8_t, 64> out16);

// Bytes one BC block occupies.
inline constexpr std::size_t kBc1BlockBytes = 8;
inline constexpr std::size_t kBc2345BlockBytes = 16;

} // namespace ow::formats
