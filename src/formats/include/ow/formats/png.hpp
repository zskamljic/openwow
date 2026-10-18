#pragma once

#include "ow/formats/image.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>

namespace ow::formats {

// Writes an RGBA8 image as a PNG. `level` selects the bit depth (8 or 16). The error is the message to
// show the user: the one caller reports it, so nothing here logs as well.
// Only used by tools and tests, so it stays out of the engine's hot path.
std::expected<void, std::string> writePng(const Image& img, const std::filesystem::path& out);

std::expected<void, std::string> writePng(std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height,
                                          const std::filesystem::path& out);

} // namespace ow::formats
