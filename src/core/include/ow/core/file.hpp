#pragma once

// Writing binary data to streams and files, so that callers don't each cast to `const char*`
// and forget to check the stream.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <span>
#include <string>

namespace ow::core {

// Writes `bytes` to `out`; false when the stream failed.
[[nodiscard]] bool writeBytes(std::ostream& out, std::span<const std::uint8_t> bytes);

// Creates (or truncates) `path` and writes `bytes` to it.
[[nodiscard]] std::expected<void, std::string> writeFile(const std::filesystem::path& path,
                                                         std::span<const std::uint8_t> bytes);

} // namespace ow::core
