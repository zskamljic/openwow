#include "ow/net/world_state.hpp"

#include "ow/core/bytes.hpp"
#include "packet_end.hpp"

namespace ow::net {

std::expected<InitWorldStates, std::string> parseInitWorldStates(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    InitWorldStates out;
    out.map = r.getOr<std::uint32_t>(0);
    out.zone = r.getOr<std::uint32_t>(0);
    out.area = r.getOr<std::uint32_t>(0);
    const auto count = r.get<std::uint16_t>();
    if (!count) {
        return std::unexpected("truncated init world states");
    }
    if (*count > r.remaining() / 8) {
        return std::unexpected("truncated init world states");
    }
    out.states.reserve(*count);
    for (std::uint16_t i = 0; i < *count; ++i) {
        out.states.push_back({.id = r.getOr<std::uint32_t>(0), .value = r.getOr<std::uint32_t>(0)});
    }
    return finishPacket(r, std::move(out), "init world states");
}

std::expected<WorldStateValue, std::string> parseUpdateWorldState(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const WorldStateValue out{.id = r.getOr<std::uint32_t>(0), .value = r.getOr<std::uint32_t>(0)};
    return finishPacket(r, out, "update world state");
}

std::expected<std::uint32_t, std::string> parseWorldStateUiTimerUpdate(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto time = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated world state UI timer update");
    }
    if (r.remaining() != 0) {
        return std::unexpected("trailing bytes after world state UI timer update");
    }
    return time;
}

std::expected<Weather, std::string> parseWeather(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const Weather out{
        .state = r.getOr<std::uint32_t>(0),
        .intensity = r.getOr<float>(0),
        .abrupt = r.getOr<std::uint8_t>(0),
    };
    return finishPacket(r, out, "weather");
}

GameTimeDate decodeGameTime(std::uint32_t packed) {
    return {
        .minute = static_cast<std::uint8_t>(packed & 0x3F),
        .hour = static_cast<std::uint8_t>((packed >> 6) & 0x1F),
        .weekday = static_cast<std::uint8_t>((packed >> 11) & 0x07),
        .day = static_cast<std::uint8_t>(((packed >> 14) & 0x3F) + 1),
        .month = static_cast<std::uint8_t>(((packed >> 20) & 0x0F) + 1),
        .year = static_cast<std::uint16_t>(2000 + ((packed >> 24) & 0x1F)),
    };
}

std::expected<LoginTimeSpeed, std::string> parseLoginTimeSpeed(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto packed = r.getOr<std::uint32_t>(0);
    const LoginTimeSpeed out{
        .date = decodeGameTime(packed),
        .speed = r.getOr<float>(0),
        .holidayOffset = r.getOr<std::uint32_t>(0),
    };
    return finishPacket(r, out, "login time speed");
}

std::expected<QueryTimeResponse, std::string> parseQueryTimeResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const QueryTimeResponse out{
        .serverTime = r.getOr<std::uint32_t>(0),
        .secondsUntilDailyReset = r.getOr<std::uint32_t>(0),
    };
    return finishPacket(r, out, "query time response");
}

std::expected<PlayedTime, std::string> parsePlayedTime(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const PlayedTime out{
        .totalSeconds = r.getOr<std::uint32_t>(0),
        .levelSeconds = r.getOr<std::uint32_t>(0),
        .showInChat = r.getOr<std::uint8_t>(0),
    };
    return finishPacket(r, out, "played time");
}

std::expected<InstanceDifficulty, std::string> parseInstanceDifficulty(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const InstanceDifficulty out{
        .difficulty = r.getOr<std::uint32_t>(0),
        .dynamic = r.getOr<std::uint32_t>(0),
    };
    return finishPacket(r, out, "instance difficulty");
}

std::expected<DungeonDifficulty, std::string> parseDungeonDifficulty(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const DungeonDifficulty out{
        .difficulty = r.getOr<std::uint32_t>(0),
        .unknown = r.getOr<std::uint32_t>(0),
        .inGroup = r.getOr<std::uint32_t>(0),
    };
    return finishPacket(r, out, "dungeon difficulty");
}

std::expected<std::uint32_t, std::string> parsePhaseShift(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto mask = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated phase shift");
    }
    if (r.remaining() != 0) {
        return std::unexpected("trailing bytes after phase shift");
    }
    return mask;
}

std::expected<ObjectSound, std::string> parseObjectSound(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const ObjectSound out{.soundId = r.getOr<std::uint32_t>(0), .source = r.getOr<std::uint64_t>(0)};
    return finishPacket(r, out, "object sound");
}

} // namespace ow::net
