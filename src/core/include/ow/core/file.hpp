#pragma once

// Reading and writing whole binary files, so that callers don't each cast to `const char*`
// and forget to check the stream.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <span>
#include <string>
#include <vector>

namespace ow::core {

// The whole file at `path`.
[[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string> readFile(const std::filesystem::path& path);

// Writes `bytes` to `out`; false when the stream failed.
[[nodiscard]] bool writeBytes(std::ostream& out, std::span<const std::uint8_t> bytes);

// Creates (or truncates) `path` and writes `bytes` to it.
[[nodiscard]] std::expected<void, std::string> writeFile(const std::filesystem::path& path,
                                                         std::span<const std::uint8_t> bytes);

} // namespace ow::core
