#include "ow/net/mirror_timer.hpp"

#include "ow/core/bytes.hpp"

namespace ow::net {

// orig: NetClient_HandleMirrorTimer @ 0x00519A50 reads all three
std::expected<MirrorTimerStart, std::string> parseStartMirrorTimer(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    MirrorTimerStart out;
    out.type = r.getOr<std::uint32_t>(0);
    out.value = r.getOr<std::uint32_t>(0);
    out.max = r.getOr<std::uint32_t>(0);
    out.scale = r.getOr<std::int32_t>(0);
    out.paused = r.getOr<std::uint8_t>(0);
    out.spellId = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated start mirror timer");
    }
    return out;
}

std::expected<MirrorTimerPause, std::string> parsePauseMirrorTimer(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    MirrorTimerPause out;
    out.type = r.getOr<std::uint32_t>(0);
    out.paused = r.getOr<std::uint8_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated pause mirror timer");
    }
    return out;
}

std::expected<std::uint32_t, std::string> parseStopMirrorTimer(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto type = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated stop mirror timer");
    }
    return type;
}

} // namespace ow::net
