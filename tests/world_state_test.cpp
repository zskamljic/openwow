#include "ow/core/bytes.hpp"
#include "ow/net/world_state.hpp"

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

using ow::core::ByteWriter;

TEST_CASE("world-state parsers read init and update payloads") {
    ByteWriter init;
    init.put(std::uint32_t{571}).put(std::uint32_t{4395}).put(std::uint32_t{67}).put(std::uint16_t{2});
    init.put(std::uint32_t{42}).put(std::uint32_t{1}).put(std::uint32_t{43}).put(std::uint32_t{900});
    const auto states = ow::net::parseInitWorldStates(init.data());
    REQUIRE(states);
    CHECK(states->map == 571);
    CHECK(states->zone == 4395);
    CHECK(states->area == 67);
    REQUIRE(states->states.size() == 2);
    CHECK(states->states[0].id == 42);
    CHECK(states->states[0].value == 1);
    CHECK(states->states[1].id == 43);
    CHECK(states->states[1].value == 900);

    ByteWriter update;
    update.put(std::uint32_t{42}).put(std::uint32_t{0});
    const auto state = ow::net::parseUpdateWorldState(update.data());
    REQUIRE(state);
    CHECK(state->id == 42);
    CHECK(state->value == 0);
    CHECK_FALSE(ow::net::parseInitWorldStates(std::span<const std::uint8_t>{}));

    ByteWriter truncated;
    truncated.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint16_t{1});
    CHECK_FALSE(ow::net::parseInitWorldStates(truncated.data()));
}

TEST_CASE("world-state timer parser reads its server timestamp") {
    ByteWriter w;
    w.put(std::uint32_t{1'700'000'000});
    const auto time = ow::net::parseWorldStateUiTimerUpdate(w.data());
    REQUIRE(time);
    CHECK(*time == 1'700'000'000);
    w.put(std::uint8_t{0});
    CHECK_FALSE(ow::net::parseWorldStateUiTimerUpdate(w.data()));
}

TEST_CASE("weather parser reads state, intensity and abrupt flag") {
    ByteWriter w;
    w.put(std::uint32_t{2}).put(0.75f).put(std::uint8_t{1});
    const auto weather = ow::net::parseWeather(w.data());
    REQUIRE(weather);
    CHECK(weather->state == 2);
    CHECK(weather->intensity == doctest::Approx(0.75f));
    CHECK(weather->abrupt == 1);
}

TEST_CASE("login time-speed parser decodes the packed calendar date") {
    constexpr std::uint32_t kPacked = 59 | (23 << 6) | (6 << 11) | (30 << 14) | (11 << 20) | (26 << 24);
    const auto date = ow::net::decodeGameTime(kPacked);
    CHECK(date.minute == 59);
    CHECK(date.hour == 23);
    CHECK(date.weekday == 6);
    CHECK(date.day == 31);
    CHECK(date.month == 12);
    CHECK(date.year == 2026);

    ByteWriter w;
    w.put(kPacked).put(0.01666667f).put(std::uint32_t{1234});
    const auto time = ow::net::parseLoginTimeSpeed(w.data());
    REQUIRE(time);
    CHECK(time->date.year == 2026);
    CHECK(time->date.month == 12);
    CHECK(time->speed == doctest::Approx(0.01666667f));
    CHECK(time->holidayOffset == 1234);
    w.put(std::uint8_t{0});
    CHECK_FALSE(ow::net::parseLoginTimeSpeed(w.data()));
}

TEST_CASE("game time advances at the packet's speed") {
    const ow::net::GameTimeDate start{.minute = 59, .hour = 23, .weekday = 6, .day = 31, .month = 12, .year = 2026};
    // 0.01666667 minutes per real second: one game minute per real minute, as the server sends it.
    const auto after = ow::net::advanceGameTime(start, 0.01666667f, std::chrono::seconds{120});
    CHECK(after.year == 2027);
    CHECK(after.month == 1);
    CHECK(after.day == 1);
    CHECK(after.hour == 0);
    CHECK(after.minute == 1);
    CHECK(after.weekday == 5); // Friday

    CHECK(ow::net::advanceGameTime(start, 0.0f, std::chrono::seconds{120}).minute == 59);
    CHECK(ow::net::advanceGameTime(start, 1.0f, std::chrono::seconds{90}).hour == 1);
    CHECK(ow::net::advanceGameTime(start, 1.0f, std::chrono::seconds{90}).minute == 29);
}

TEST_CASE("query-time parser reads server timestamp and reset interval") {
    ByteWriter w;
    w.put(std::uint32_t{1'700'000'000}).put(std::uint32_t{3600});
    const auto time = ow::net::parseQueryTimeResponse(w.data());
    REQUIRE(time);
    CHECK(time->serverTime == 1'700'000'000);
    CHECK(time->secondsUntilDailyReset == 3600);
}

TEST_CASE("played-time parser reads both counters and the chat flag") {
    ByteWriter w;
    w.put(std::uint32_t{10000}).put(std::uint32_t{2400}).put(std::uint8_t{1});
    const auto time = ow::net::parsePlayedTime(w.data());
    REQUIRE(time);
    CHECK(time->totalSeconds == 10000);
    CHECK(time->levelSeconds == 2400);
    CHECK(time->showInChat == 1);
}

TEST_CASE("instance and dungeon difficulty parsers read their fields") {
    ByteWriter instance;
    instance.put(std::uint32_t{2}).put(std::uint32_t{1});
    const auto parsedInstance = ow::net::parseInstanceDifficulty(instance.data());
    REQUIRE(parsedInstance);
    CHECK(parsedInstance->difficulty == 2);
    CHECK(parsedInstance->dynamic == 1);

    ByteWriter dungeon;
    dungeon.put(std::uint32_t{1}).put(std::uint32_t{1}).put(std::uint32_t{0});
    const auto parsedDungeon = ow::net::parseDungeonDifficulty(dungeon.data());
    REQUIRE(parsedDungeon);
    CHECK(parsedDungeon->difficulty == 1);
    CHECK(parsedDungeon->unknown == 1);
    CHECK(parsedDungeon->inGroup == 0);
}

TEST_CASE("phase-shift parser reads one phase mask") {
    ByteWriter w;
    w.put(std::uint32_t{0x10203040});
    const auto mask = ow::net::parsePhaseShift(w.data());
    REQUIRE(mask);
    CHECK(*mask == 0x10203040);
}

TEST_CASE("object-sound parser reads sound id and full source guid") {
    ByteWriter w;
    w.put(std::uint32_t{123}).put(std::uint64_t{0xF130000000000123ull});
    const auto sound = ow::net::parseObjectSound(w.data());
    REQUIRE(sound);
    CHECK(sound->soundId == 123);
    CHECK(sound->source == 0xF130000000000123ull);
}

TEST_CASE("world-state parsers accept captured server payloads") {
    // Payloads from captures/2026-10-30-093204.owpk unless noted. Values are copied from
    // `owtool pkt dump <capture> --hex`; the object sound is from captures/owbot-first.owpk.
    constexpr std::array<std::uint8_t, 78> kInitBytes{
        0x00, 0x00, 0x00, 0x00, 0xD9, 0x05, 0x00, 0x00, 0xD9, 0x05, 0x00, 0x00, 0x08, 0x00, 0xD3, 0x08,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xD4, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xD5, 0x08,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xD6, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xD7, 0x08,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xD8, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x77, 0x0C,
        0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3D, 0x0F, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
    };
    const auto init = ow::net::parseInitWorldStates(kInitBytes);
    REQUIRE(init);
    CHECK(init->zone == 1497);
    REQUIRE(init->states.size() == 8);
    CHECK(init->states[6].id == 3191);
    CHECK(init->states[6].value == 1);
    CHECK(init->states[7].id == 3901);
    CHECK(init->states[7].value == 8);

    constexpr std::array<std::uint8_t, 8> kUpdateBytes{0x95, 0x07, 0x00, 0x00, 0, 0, 0, 0};
    const auto update = ow::net::parseUpdateWorldState(kUpdateBytes);
    REQUIRE(update);
    CHECK(update->id == 1941);
    constexpr std::array<std::uint8_t, 4> kTimerBytes{0x1B, 0x56, 0xE4, 0x6A};
    const auto timer = ow::net::parseWorldStateUiTimerUpdate(kTimerBytes);
    REQUIRE(timer);
    CHECK(*timer == 0x6AE4561B);
    constexpr std::array<std::uint8_t, 9> kWeatherBytes{};
    const auto weather = ow::net::parseWeather(kWeatherBytes);
    REQUIRE(weather);
    CHECK(weather->state == 0);

    constexpr std::array<std::uint8_t, 12> kLoginBytes{0x60, 0x6A, 0x97, 0x1A, 0x8A, 0x88, 0x88, 0x3C, 0, 0, 0, 0};
    const auto login = ow::net::parseLoginTimeSpeed(kLoginBytes);
    REQUIRE(login);
    CHECK(login->holidayOffset == 0);
    constexpr std::array<std::uint8_t, 8> kQueryBytes{0x1B, 0x56, 0xE4, 0x6A, 0xB5, 0x1F, 0x01, 0x00};
    const auto query = ow::net::parseQueryTimeResponse(kQueryBytes);
    REQUIRE(query);
    CHECK(query->secondsUntilDailyReset == 0x11FB5);
    constexpr std::array<std::uint8_t, 9> kPlayedBytes{0x24, 0x45, 0, 0, 0xB6, 0x20, 0, 0, 0};
    const auto played = ow::net::parsePlayedTime(kPlayedBytes);
    REQUIRE(played);
    CHECK(played->showInChat == 0);
    constexpr std::array<std::uint8_t, 8> kInstanceBytes{};
    const auto instance = ow::net::parseInstanceDifficulty(kInstanceBytes);
    REQUIRE(instance);
    CHECK(instance->difficulty == 0);
    constexpr std::array<std::uint8_t, 12> kDungeonBytes{0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    const auto dungeon = ow::net::parseDungeonDifficulty(kDungeonBytes);
    REQUIRE(dungeon);
    CHECK(dungeon->unknown == 1);
    constexpr std::array<std::uint8_t, 4> kPhaseBytes{0xFF, 0xFF, 0xFF, 0xFF};
    const auto phase = ow::net::parsePhaseShift(kPhaseBytes);
    REQUIRE(phase);
    CHECK(*phase == 0xFFFFFFFF);
    constexpr std::array<std::uint8_t, 12> kSoundBytes{0x6D, 0x02, 0, 0, 0x4E, 0x01, 0, 0, 0, 0, 0, 0};
    const auto sound = ow::net::parseObjectSound(kSoundBytes);
    REQUIRE(sound);
    CHECK(sound->soundId == 621);
    CHECK(sound->source == 334);
}
