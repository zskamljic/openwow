#include "ow/net/login_state.hpp"

#include "ow/core/bytes.hpp"
#include "packet_end.hpp"

#include <algorithm>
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
    if (*count > kFactionCount) {
        return std::unexpected(
            std::format("initialize factions: {} standings, the client's table holds {}", *count, kFactionCount));
    }
    if (r.remaining() / 5 < *count) {
        return std::unexpected("truncated initialize factions");
    }
    InitializeFactions out;
    out.standings.resize(*count);
    for (auto& standing : out.standings) {
        standing.flags = r.getOr<std::uint8_t>(0);
        standing.standing = r.getOr<std::int32_t>(0);
    }
    return finishPacket(r, std::move(out), "initialize factions");
}

std::expected<SetFactionStanding, std::string> parseSetFactionStanding(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    SetFactionStanding out;
    out.referBonus = r.getOr<float>(0);
    out.showIncrease = r.getOr<std::uint8_t>(0) != 0;
    const auto count = r.get<std::uint32_t>();
    if (!count) {
        return std::unexpected("truncated set faction standing");
    }
    constexpr std::size_t kEntry = 8;
    const std::size_t whole = std::min<std::size_t>(*count, r.remaining() / kEntry);
    out.truncated = whole < *count;
    out.changes.reserve(whole);
    for (std::size_t i = 0; i < whole; ++i) {
        const FactionStandingChange change{.index = r.getOr<std::uint32_t>(0), .standing = r.getOr<std::int32_t>(0)};
        if (change.index < kFactionCount) {
            out.changes.push_back(change);
        } else {
            ++out.refused;
        }
    }
    return out;
}

std::expected<SetFactionAtWar, std::string> parseSetFactionAtWar(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const SetFactionAtWar out{.index = r.getOr<std::uint32_t>(0), .flags = r.getOr<std::uint8_t>(0)};
    if (r.ok() && out.index >= kFactionCount) {
        return std::unexpected(
            std::format("set faction at war: index {}, the client's table holds {}", out.index, kFactionCount));
    }
    return finishPacket(r, out, "set faction at war");
}

std::expected<std::vector<ForcedReaction>, std::string> parseSetForcedReactions(std::span<const std::uint8_t> payload) {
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
    TutorialFlags out{};
    const auto kept = payload.first(std::min(payload.size(), kTutorialFlagBytes));
    for (std::size_t i = 0; i < kept.size(); ++i) {
        out[i / 4] |= std::uint32_t{kept[i]} << (8 * (i % 4));
    }
    return out;
}

std::expected<std::vector<std::string>, std::string> parseMotd(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.get<std::uint32_t>();
    if (!count) {
        return std::unexpected("truncated motd");
    }
    std::vector<std::string> out;
    out.reserve(std::min<std::size_t>(*count, r.remaining())); // a line is at least its terminator
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto line = r.cstring();
        // The client's 100-byte buffer: a line that does not fit, and every later one, reads empty.
        if (!line || line->size() >= kMotdLineLimit) {
            return out;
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
    return finishPacket(r, id, "trigger cinematic");
}

} // namespace ow::net
