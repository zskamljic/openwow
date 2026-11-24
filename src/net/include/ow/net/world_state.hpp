#pragma once

// World-state, weather, clock and instance packets received in-world. Layouts were read from the
// 3.3.5a client handlers; see docs/protocol/world-state.md.

#include <chrono>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

struct WorldStateValue {
    std::uint32_t id = 0, value = 0;
};

struct InitWorldStates {
    std::uint32_t map = 0, zone = 0, area = 0;
    std::vector<WorldStateValue> states;
};
[[nodiscard]] std::expected<InitWorldStates, std::string> parseInitWorldStates(std::span<const std::uint8_t> payload);

[[nodiscard]] std::expected<WorldStateValue, std::string> parseUpdateWorldState(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<std::uint32_t, std::string>
parseWorldStateUiTimerUpdate(std::span<const std::uint8_t> payload);

struct Weather {
    std::uint32_t state = 0;
    float intensity = 0;
    std::uint8_t abrupt = 0;
};
[[nodiscard]] std::expected<Weather, std::string> parseWeather(std::span<const std::uint8_t> payload);

struct GameTimeDate {
    // Calendar fields: month 1..12, day 1..31, weekday 0=Sunday; year is absolute.
    std::uint8_t minute = 0, hour = 0, weekday = 0, day = 0, month = 0;
    std::uint16_t year = 2000;
};
[[nodiscard]] GameTimeDate decodeGameTime(std::uint32_t packed);
/// The server's clock at `elapsed` real seconds after the login packet. The packet's speed is in minutes per
/// real second (AzerothCore always sends 0.01666667f for a 1:1 clock), so 60 * speed is game seconds per second
/// (orig: FUN_0076d900 @ 0x0076d900). Used by GetGameTime.
[[nodiscard]] GameTimeDate advanceGameTime(const GameTimeDate& date, float speed,
                                           std::chrono::duration<double> elapsed);

struct LoginTimeSpeed {
    GameTimeDate date;
    float speed = 0;
    std::uint32_t holidayOffset = 0;
};
[[nodiscard]] std::expected<LoginTimeSpeed, std::string> parseLoginTimeSpeed(std::span<const std::uint8_t> payload);

struct QueryTimeResponse {
    std::uint32_t serverTime = 0, secondsUntilDailyReset = 0;
};
[[nodiscard]] std::expected<QueryTimeResponse, std::string>
parseQueryTimeResponse(std::span<const std::uint8_t> payload);

struct PlayedTime {
    std::uint32_t totalSeconds = 0, levelSeconds = 0;
    std::uint8_t showInChat = 0;
};
[[nodiscard]] std::expected<PlayedTime, std::string> parsePlayedTime(std::span<const std::uint8_t> payload);

struct InstanceDifficulty {
    std::uint32_t difficulty = 0, dynamic = 0;
};
[[nodiscard]] std::expected<InstanceDifficulty, std::string>
parseInstanceDifficulty(std::span<const std::uint8_t> payload);

struct DungeonDifficulty {
    std::uint32_t difficulty = 0, unknown = 0, inGroup = 0;
};
[[nodiscard]] std::expected<DungeonDifficulty, std::string>
parseDungeonDifficulty(std::span<const std::uint8_t> payload);

[[nodiscard]] std::expected<std::uint32_t, std::string> parsePhaseShift(std::span<const std::uint8_t> payload);

struct ObjectSound {
    std::uint32_t soundId = 0;
    std::uint64_t source = 0;
};
[[nodiscard]] std::expected<ObjectSound, std::string> parseObjectSound(std::span<const std::uint8_t> payload);

} // namespace ow::net
