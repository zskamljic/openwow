#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <cstdint>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;

// NOLINTNEXTLINE(readability-function-cognitive-complexity) one fixture verifies the complete packet-to-session matrix.
TEST_CASE("session: world-state, weather, clock and instance packets update state") {
    SessionFixture f;
    auto& session = f.session();

    ow::core::ByteWriter init;
    init.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint16_t{2});
    init.put(std::uint32_t{1}).put(std::uint32_t{100}).put(std::uint32_t{2}).put(std::uint32_t{200});
    f.deliver(opcode::SMSG_INIT_WORLD_STATES, std::move(init).data());
    REQUIRE(session.worldStates().size() == 2);
    CHECK(session.worldStates().at(1) == 100);
    CHECK(session.worldStates().at(2) == 200);

    ow::core::ByteWriter update;
    update.put(std::uint32_t{1}).put(std::uint32_t{0});
    f.deliver(opcode::SMSG_UPDATE_WORLD_STATE, std::move(update).data());
    CHECK(session.worldStates().at(1) == 0);

    ow::core::ByteWriter clear;
    clear.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint16_t{0});
    f.deliver(opcode::SMSG_INIT_WORLD_STATES, std::move(clear).data());
    CHECK(session.worldStates().empty());

    ow::core::ByteWriter timer;
    timer.put(std::uint32_t{1'700'000'000});
    f.deliver(opcode::SMSG_WORLD_STATE_UI_TIMER_UPDATE, std::move(timer).data());
    const auto timerTime = session.worldStateUiTimerTime();
    REQUIRE(timerTime.has_value());
    if (!timerTime) {
        return;
    }
    CHECK(*timerTime == 1'700'000'000);

    ow::core::ByteWriter weather;
    weather.put(std::uint32_t{3}).put(0.5f).put(std::uint8_t{0});
    f.deliver(opcode::SMSG_WEATHER, std::move(weather).data());
    const auto currentWeather = session.weather();
    REQUIRE(currentWeather.has_value());
    if (!currentWeather) {
        return;
    }
    CHECK(currentWeather->state == 3);
    CHECK(currentWeather->intensity == doctest::Approx(0.5f));
    CHECK(currentWeather->abrupt == 0);

    constexpr std::uint32_t kPacked = 7 | (8 << 6) | (2 << 11) | (4 << 14) | (5 << 20) | (24 << 24);
    ow::core::ByteWriter gameTime;
    gameTime.put(kPacked).put(0.01666667f).put(std::uint32_t{99});
    f.deliver(opcode::SMSG_LOGIN_SETTIMESPEED, std::move(gameTime).data());
    const auto currentGameTime = session.gameTime();
    REQUIRE(currentGameTime.has_value());
    if (!currentGameTime) {
        return;
    }
    CHECK(currentGameTime->date.year == 2024);
    CHECK(currentGameTime->date.month == 6);
    CHECK(currentGameTime->date.day == 5);
    CHECK(currentGameTime->speed == doctest::Approx(0.01666667f));
    CHECK(currentGameTime->holidayOffset == 99);

    ow::core::ByteWriter queryTime;
    queryTime.put(std::uint32_t{1'700'000'001}).put(std::uint32_t{7200});
    f.deliver(opcode::SMSG_QUERY_TIME_RESPONSE, std::move(queryTime).data());
    const auto currentQueryTime = session.queryTimeResponse();
    REQUIRE(currentQueryTime.has_value());
    if (!currentQueryTime) {
        return;
    }
    CHECK(currentQueryTime->serverTime == 1'700'000'001);
    CHECK(currentQueryTime->secondsUntilDailyReset == 7200);

    ow::core::ByteWriter played;
    played.put(std::uint32_t{50'000}).put(std::uint32_t{10'000}).put(std::uint8_t{1});
    f.deliver(opcode::SMSG_PLAYED_TIME, std::move(played).data());
    const auto currentPlayedTime = session.playedTime();
    REQUIRE(currentPlayedTime.has_value());
    if (!currentPlayedTime) {
        return;
    }
    CHECK(currentPlayedTime->totalSeconds == 50'000);
    CHECK(currentPlayedTime->levelSeconds == 10'000);
    CHECK(currentPlayedTime->showInChat == 1);

    ow::core::ByteWriter instance;
    instance.put(std::uint32_t{2}).put(std::uint32_t{1});
    f.deliver(opcode::SMSG_INSTANCE_DIFFICULTY, std::move(instance).data());
    const auto currentInstanceDifficulty = session.instanceDifficulty();
    REQUIRE(currentInstanceDifficulty.has_value());
    if (!currentInstanceDifficulty) {
        return;
    }
    CHECK(currentInstanceDifficulty->difficulty == 2);
    CHECK(currentInstanceDifficulty->dynamic == 1);

    ow::core::ByteWriter dungeon;
    dungeon.put(std::uint32_t{1}).put(std::uint32_t{1}).put(std::uint32_t{0});
    f.deliver(opcode::MSG_SET_DUNGEON_DIFFICULTY, std::move(dungeon).data());
    const auto currentDungeonDifficulty = session.dungeonDifficulty();
    REQUIRE(currentDungeonDifficulty.has_value());
    if (!currentDungeonDifficulty) {
        return;
    }
    CHECK(currentDungeonDifficulty->difficulty == 1);
    CHECK(currentDungeonDifficulty->inGroup == 0);

    ow::core::ByteWriter phase;
    phase.put(std::uint32_t{0x12345678});
    f.deliver(opcode::SMSG_SET_PHASE_SHIFT, std::move(phase).data());
    CHECK(session.phaseMask() == 0x12345678);

    ow::core::ByteWriter sound;
    sound.put(std::uint32_t{456}).put(std::uint64_t{0xF130000000000123ull});
    f.deliver(opcode::SMSG_PLAY_OBJECT_SOUND, std::move(sound).data());
    const auto sounds = session.takeObjectSounds();
    REQUIRE(sounds.size() == 1);
    CHECK(sounds[0].soundId == 456);
    CHECK(sounds[0].source == 0xF130000000000123ull);
    CHECK(session.takeObjectSounds().empty());
}
