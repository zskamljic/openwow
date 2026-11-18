#include "ow/net/compression.hpp"

#include <zlib.h>

#include <format>

namespace ow::net {

std::expected<std::vector<std::uint8_t>, std::string> inflateExact(std::span<const std::uint8_t> compressed,
                                                                   std::size_t size, std::size_t limit) {
    if (size > limit) {
        return std::unexpected(std::format("uncompressed size {} is over {}", size, limit));
    }
    std::vector<std::uint8_t> out(size);
    auto destLen = static_cast<uLongf>(size);
    const int rc = uncompress(out.data(), &destLen, compressed.data(), static_cast<uLong>(compressed.size()));
    if (rc != Z_OK || destLen != size) {
        return std::unexpected(std::format("zlib inflate failed ({})", rc));
    }
    return out;
}

std::expected<std::vector<std::uint8_t>, std::string> deflateZlib(std::span<const std::uint8_t> data, int level) {
    uLongf size = compressBound(static_cast<uLong>(data.size()));
    std::vector<std::uint8_t> out(size);
    if (const int rc = compress2(out.data(), &size, data.data(), static_cast<uLong>(data.size()), level); rc != Z_OK) {
        return std::unexpected(std::format("zlib deflate failed ({})", rc));
    }
    out.resize(size);
    return out;
}

} // namespace ow::net
