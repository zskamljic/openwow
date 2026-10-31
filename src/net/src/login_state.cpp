#include "ow/net/login_state.hpp"

#include "ow/core/bytes.hpp"
#include "packet_end.hpp"

#include <format>

namespace ow::net {

std::expected<Proficiency, std::string> parseSetProficiency(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const Proficiency out{
        .itemClass = r.getOr<std::uint8_t>(0),
        .subclassMask = r.getOr<std::uint32_t>(0),
    };
    return finishPacket(r, out, "set proficiency");
}

std::expected<InitializeFactions, std::string> parseInitializeFactions(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.get<std::uint32_t>();
    if (!count) {
        return std::unexpected("truncated initialize factions");
    }
    if (*count != kFactionCount) {
        return std::unexpected(std::format("initialize factions: {} standings, the client's table holds {}", *count,
                                           kFactionCount));
    }
    if (r.remaining() / 5 < kFactionCount) {
        return std::unexpected("truncated initialize factions");
    }
    InitializeFactions out;
    for (auto& standing : out.standings) {
        standing.flags = r.getOr<std::uint8_t>(0);
        standing.standing = r.getOr<std::int32_t>(0);
    }
    return finishPacket(r, out, "initialize factions");
}

std::expected<std::vector<ForcedReaction>, std::string>
parseSetForcedReactions(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.get<std::uint32_t>();
    if (!count) {
        return std::unexpected("truncated set forced reactions");
    }
    if (*count > r.remaining() / 8) {
        return std::unexpected("truncated set forced reactions");
    }
    std::vector<ForcedReaction> out;
    out.reserve(*count);
    for (std::uint32_t i = 0; i < *count; ++i) {
        out.push_back({.faction = r.getOr<std::uint32_t>(0), .reaction = r.getOr<std::uint32_t>(0)});
    }
    return finishPacket(r, std::move(out), "set forced reactions");
}

std::expected<BindPoint, std::string> parseBindPointUpdate(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const BindPoint out{
        .x = r.getOr<float>(0),
        .y = r.getOr<float>(0),
        .z = r.getOr<float>(0),
        .map = r.getOr<std::uint32_t>(0),
        .area = r.getOr<std::uint32_t>(0),
    };
    return finishPacket(r, out, "bind point update");
}

std::expected<TutorialFlags, std::string> parseTutorialFlags(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    if (payload.size() != kTutorialFlagBytes) {
        return std::unexpected(std::format("tutorial flags: {} bytes, the client's are {}", payload.size(),
                                           kTutorialFlagBytes));
    }
    TutorialFlags out{};
    for (auto& word : out) {
        word = r.getOr<std::uint32_t>(0);
    }
    return finishPacket(r, out, "tutorial flags");
}

std::expected<std::vector<std::string>, std::string> parseMotd(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.get<std::uint32_t>();
    if (!count) {
        return std::unexpected("truncated motd");
    }
    if (*count > r.remaining()) { // a line is at least its terminator
        return std::unexpected("truncated motd");
    }
    std::vector<std::string> out;
    out.reserve(*count);
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto line = r.cstring();
        if (!line) {
            return std::unexpected("truncated motd");
        }
        // The client reads each line into a 100-byte buffer, so it never takes more than that.
        if (line->size() >= kMotdLineLimit) {
            return std::unexpected(std::format("motd: a line is {} bytes, the client's buffer holds {}", line->size(),
                                               kMotdLineLimit));
        }
        out.push_back(*line);
    }
    return finishPacket(r, std::move(out), "motd");
}

std::expected<FeatureSystemStatus, std::string> parseFeatureSystemStatus(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const FeatureSystemStatus out{
        .complaintSystem = r.getOr<std::uint8_t>(0),
        .voiceChat = r.getOr<std::uint8_t>(0),
    };
    return finishPacket(r, out, "feature system status");
}

std::expected<std::uint32_t, std::string> parseTriggerCinematic(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto id = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated trigger cinematic");
    }
    if (r.remaining() != 0) {
        return std::unexpected("trailing bytes after trigger cinematic");
    }
    return id;
}

} // namespace ow::net
