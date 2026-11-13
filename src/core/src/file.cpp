#include "ow/core/file.hpp"

#include "ow/core/bytes.hpp"

#include <format>
#include <fstream>
#include <iterator>

namespace ow::core {

std::expected<std::vector<std::uint8_t>, std::string> readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::unexpected(std::format("cannot open {}", path.string()));
    }
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (in.bad()) {
        return std::unexpected(std::format("cannot read {}", path.string()));
    }
    return bytes;
}

bool writeBytes(std::ostream& out, std::span<const std::uint8_t> bytes) {
    const auto chars = asChars(bytes);
    out.write(chars.data(), static_cast<std::streamsize>(chars.size()));
    return static_cast<bool>(out);
}

std::expected<void, std::string> writeFile(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return std::unexpected(std::format("cannot create {}", path.string()));
    }
    if (!writeBytes(out, bytes) || !out.flush()) {
        return std::unexpected(std::format("cannot write {}", path.string()));
    }
    return {};
}

} // namespace ow::core
