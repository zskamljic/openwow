#include "ow/net/account_data.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/compression.hpp"

#include <bit>

namespace ow::net {

std::expected<AccountDataTimes, std::string> parseAccountDataTimes(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    AccountDataTimes out;
    out.serverTime = r.getOr<std::uint32_t>(0);
    (void)r.getOr<std::uint8_t>(0); // always 1
    out.mask = r.getOr<std::uint32_t>(0);
    for (std::size_t i = 0; i < account_data::kTypes; ++i) {
        if ((out.mask & (1u << i)) != 0) {
            out.times[i] = r.getOr<std::uint32_t>(0);
        }
    }
    if (!r.ok()) {
        return std::unexpected("truncated SMSG_ACCOUNT_DATA_TIMES");
    }
    return out;
}

std::vector<std::uint8_t> buildRequestAccountData(std::uint32_t type) {
    core::ByteWriter w;
    w.put(type);
    return std::move(w).data();
}

std::expected<std::vector<std::uint8_t>, std::string> buildUpdateAccountData(std::uint32_t type, std::uint32_t time,
                                                                             std::string_view text) {
    core::ByteWriter w;
    w.put(type).put(time).put(static_cast<std::uint32_t>(text.size()));
    if (!text.empty()) {
        constexpr int kLevel = 1; // orig: 0x00778040(..., 1)
        auto deflated = deflateZlib(core::asBytes(text), kLevel);
        if (!deflated) {
            return std::unexpected(deflated.error());
        }
        w.bytes(*deflated);
    }
    return std::move(w).data();
}

std::expected<AccountData, std::string> parseUpdateAccountData(std::span<const std::uint8_t> payload) {
    // A file over 64 KiB is not one the client writes (the macro file holds 54 macros of at most 255 characters).
    constexpr std::size_t kMaxSize = 64UZ * 1024;
    core::ByteReader r(payload);
    AccountData out;
    out.guid = r.getOr<std::uint64_t>(0);
    out.type = r.getOr<std::uint32_t>(0);
    out.time = r.getOr<std::uint32_t>(0);
    const auto size = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated SMSG_UPDATE_ACCOUNT_DATA");
    }
    if (out.type >= account_data::kTypes) {
        return std::unexpected("unknown account data type");
    }
    if (size == 0) {
        return out;
    }
    auto inflated = inflateExact(payload.subspan(payload.size() - r.remaining()), size, kMaxSize);
    if (!inflated) {
        return std::unexpected(inflated.error());
    }
    out.text.assign(inflated->begin(), inflated->end());
    return out;
}

} // namespace ow::net
