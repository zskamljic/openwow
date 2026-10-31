#include "ow/net/death.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/update_object.hpp"

#include <cstring>

namespace ow::net {

std::vector<std::uint8_t> buildReleaseSpirit(std::uint8_t confirm) {
    core::ByteWriter w;
    w.put(confirm);
    return std::move(w).data();
}

std::expected<ResurrectRequest, std::string> parseResurrectRequest(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ResurrectRequest out;
    out.resurrector = r.getOr<std::uint64_t>(0); // full u64, not packed (orig: GetGuid64)
    // The name is a length-prefixed string whose u32 counts its terminator
    // (core::ByteReader::sizedString); AzerothCore writes `name.size() + 1`.
    auto name = r.sizedString();
    if (!name) return std::unexpected("truncated resurrect request name");
    out.resurrectorName = std::move(*name);
    out.resurrectionSickness = r.getOr<std::uint8_t>(0);
    // The client reads a second byte here; the server only sends a u32 delay after the sickness byte
    // and only for an instant resurrection, so read what is there and stop.
    if (r.remaining() >= 4) out.delayMs = r.getOr<std::uint32_t>(0);
    if (!r.ok()) return std::unexpected("truncated resurrect request");
    return out;
}

std::expected<DeathReleaseLocation, std::string> parseDeathReleaseLocation(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    DeathReleaseLocation out{
        .map = r.getOr<std::uint32_t>(0),
        .x = r.getOr<float>(0),
        .y = r.getOr<float>(0),
        .z = r.getOr<float>(0),
    };
    if (!r.ok() || r.remaining() != 0) {
        return std::unexpected("invalid death release location");
    }
    return out;
}

std::expected<std::uint32_t, std::string> parseCorpseReclaimDelay(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto delay = r.getOr<std::uint32_t>(0);
    if (!r.ok() || r.remaining() != 0) {
        return std::unexpected("invalid corpse reclaim delay");
    }
    return delay;
}

std::expected<CorpseQueryResponse, std::string> parseCorpseQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    CorpseQueryResponse out;
    const auto found = r.getOr<std::uint8_t>(0);
    if (!r.ok() || found > 1) {
        return std::unexpected("invalid corpse query result flag");
    }
    out.found = found != 0;
    if (out.found) {
        out.map = r.getOr<std::uint32_t>(0);
        out.x = r.getOr<float>(0);
        out.y = r.getOr<float>(0);
        out.z = r.getOr<float>(0);
        out.corpseMap = r.getOr<std::uint32_t>(0);
        out.unused = r.getOr<std::uint32_t>(0);
    }
    if (!r.ok() || r.remaining() != 0) {
        return std::unexpected("invalid corpse query response");
    }
    return out;
}

std::expected<std::uint64_t, std::string> parsePreResurrect(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto guid = readPackedGuid(r);
    if (!r.ok() || r.remaining() != 0) {
        return std::unexpected("invalid pre-resurrect player guid");
    }
    return guid;
}

std::vector<std::uint8_t> buildCorpseQuery() { return {}; }

std::vector<std::uint8_t> buildResurrectResponse(std::uint64_t resurrector, std::uint8_t accept) {
    core::ByteWriter w;
    w.put(resurrector); // the full guid, not a packed one (orig: FUN_006D1D30)
    w.put(accept);
    return std::move(w).data();
}

} // namespace ow::net
