#include "ow/core/file.hpp"

#include "ow/core/bytes.hpp"

#include <format>
#include <fstream>

namespace ow::core {

bool writeBytes(std::ostream& out, std::span<const std::uint8_t> bytes) {
    const auto chars = asChars(bytes);
    out.write(chars.data(), static_cast<std::streamsize>(chars.size()));
    return static_cast<bool>(out);
}

std::expected<void, std::string> writeFile(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return std::unexpected(std::format("cannot create {}", path.string()));
    if (!writeBytes(out, bytes) || !out.flush()) return std::unexpected(std::format("cannot write {}", path.string()));
    return {};
}

} // namespace ow::core
