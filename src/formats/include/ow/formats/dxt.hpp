#pragma once

#include <cstddef>
#include <cstdint>

namespace ow::formats {

// BC1/BC2/BC3 (DXT1/DXT3/DXT5) block decoders. Hand-written so the module keeps the
// compressed blocks for GPU upload; these are only used by the CPU path (tools, tests,
// software mip generation).
//
// Each decoder writes 16 RGBA pixels (4 bytes each, 64 bytes total) from one block.
// The blocks are read little-endian (the client stores them that way).

void decodeBc1Block(const std::uint8_t* block, std::uint8_t* out16);
void decodeBc2Block(const std::uint8_t* block, std::uint8_t* out16);
void decodeBc3Block(const std::uint8_t* block, std::uint8_t* out16);
void decodeBc4Block(const std::uint8_t* block, std::uint8_t* out16); // single channel, replicated to RGB

// Bytes one BC block occupies.
inline constexpr std::size_t kBc1BlockBytes = 8;
inline constexpr std::size_t kBc2345BlockBytes = 16;

} // namespace ow::formats