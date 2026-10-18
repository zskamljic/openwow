#include "ow/net/death.hpp"

#include "ow/core/bytes.hpp"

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
    const auto length = r.get<std::uint32_t>();
    if (!length) return std::unexpected("truncated resurrect request");
    const auto name = r.bytes(*length);
    if (!name) return std::unexpected("truncated resurrect request name");
    out.resurrectorName.assign(reinterpret_cast<const char*>(name->data()), name->size());
    // The name carries its own terminator (AzerothCore writes size + 1), so drop it.
    if (!out.resurrectorName.empty() && out.resurrectorName.back() == '\0') out.resurrectorName.pop_back();
    out.resurrectionSickness = r.getOr<std::uint8_t>(0);
    // The client reads a second byte here; the server only sends a u32 delay after the sickness byte
    // and only for an instant resurrection, so read what is there and stop.
    if (r.remaining() >= 4) out.delayMs = r.getOr<std::uint32_t>(0);
    if (!r.ok()) return std::unexpected("truncated resurrect request");
    return out;
}

std::vector<std::uint8_t> buildResurrectResponse(std::uint64_t resurrector, std::uint8_t accept) {
    core::ByteWriter w;
    w.put(resurrector); // the full guid, not a packed one (orig: FUN_006D1D30)
    w.put(accept);
    return std::move(w).data();
}

} // namespace ow::net
