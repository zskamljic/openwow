#pragma once

#include "ow/formats/image.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>

namespace ow::formats {

enum class PngError {
    BadDimensions,
    EncodeFailed,
    WriteFailed,
};

// Writes an RGBA8 image as a PNG. `level` selects the bit depth (8 or 16).
// Only used by tools and tests, so it stays out of the engine's hot path.
std::expected<void, PngError> writePng(const Image& img, const std::filesystem::path& out);

std::expected<void, PngError> writePng(std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height,
                                       const std::filesystem::path& out);

} // namespace ow::formats