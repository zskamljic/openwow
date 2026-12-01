#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;

TEST_CASE("session: world-state, weather, clock and instance packets update state") {
    SessionFixture f;
    const auto& session = f.session();

    ow::core::ByteWriter init;
    init.put(std::uint32_t{0}).put(std::uint32_t{12}).put(std::uint32_t{9}).put(std::uint16_t{2});
    init.put(std::uint32_t{1}).put(std::uint32_t{100}).put(std::uint32_t{2}).put(std::uint32_t{200});
    f.deliver(opcode::SMSG_INIT_WORLD_STATES, std::move(init).data());
    REQUIRE(session.worldStateInfo().init.has_value());
    CHECK(session.worldStateInfo().init->map == 0);
    CHECK(session.worldStateInfo().init->zone == 12); // Elwynn Forest
    CHECK(session.worldStateInfo().init->area == 9);  // Northshire Valley
    REQUIRE(session.worldStateInfo().states.size() == 2);
    CHECK(session.worldStateInfo().states.at(1) == 100);
    CHECK(session.worldStateInfo().states.at(2) == 200);

    ow::core::ByteWriter update;
    update.put(std::uint32_t{1}).put(std::uint32_t{0});
    f.deliver(opcode::SMSG_UPDATE_WORLD_STATE, std::move(update).data());
    CHECK(session.worldStateInfo().states.at(1) == 0);

    ow::core::ByteWriter clear;
    clear.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint16_t{0});
    f.deliver(opcode::SMSG_INIT_WORLD_STATES, std::move(clear).data());
    CHECK(session.worldStateInfo().states.empty());
    CHECK(session.worldStateInfo().init->zone == 0);

    ow::core::ByteWriter timer;
    timer.put(std::uint32_t{1'700'000'000});
    f.deliver(opcode::SMSG_WORLD_STATE_UI_TIMER_UPDATE, std::move(timer).data());
    const auto timerTime = session.worldStateInfo().uiTimerTime;
    REQUIRE(timerTime.has_value());
    CHECK(*timerTime == 1'700'000'000);

    ow::core::ByteWriter weather;
    weather.put(std::uint32_t{3}).put(0.5f).put(std::uint8_t{0});
    f.deliver(opcode::SMSG_WEATHER, std::move(weather).data());
    const auto currentWeather = session.worldStateInfo().weather;
    REQUIRE(currentWeather.has_value());
    CHECK(currentWeather->state == 3);
    CHECK(currentWeather->intensity == doctest::Approx(0.5f));
    CHECK(currentWeather->abrupt == 0);

    constexpr std::uint32_t kPacked = 7 | (8 << 6) | (2 << 11) | (4 << 14) | (5 << 20) | (24 << 24);
    ow::core::ByteWriter gameTime;
    gameTime.put(kPacked).put(0.01666667f).put(std::uint32_t{99});
    f.deliver(opcode::SMSG_LOGIN_SETTIMESPEED, std::move(gameTime).data());
    const auto currentGameTime = session.worldStateInfo().gameTime;
    REQUIRE(currentGameTime.has_value());
    CHECK(currentGameTime->date.year == 2024);
    CHECK(currentGameTime->date.month == 6);
    CHECK(currentGameTime->date.day == 5);
    CHECK(currentGameTime->speed == doctest::Approx(0.01666667f));
    CHECK(currentGameTime->holidayOffset == 99);

    ow::core::ByteWriter queryTime;
    queryTime.put(std::uint32_t{1'700'000'001}).put(std::uint32_t{7200});
    f.deliver(opcode::SMSG_QUERY_TIME_RESPONSE, std::move(queryTime).data());
    const auto currentQueryTime = session.loginState().queryTimeResponse;
    REQUIRE(currentQueryTime.has_value());
    CHECK(currentQueryTime->serverTime == 1'700'000'001);
    CHECK(currentQueryTime->secondsUntilDailyReset == 7200);

    ow::core::ByteWriter played;
    played.put(std::uint32_t{50'000}).put(std::uint32_t{10'000}).put(std::uint8_t{1});
    f.deliver(opcode::SMSG_PLAYED_TIME, std::move(played).data());
    const auto currentPlayedTime = session.loginState().playedTime;
    REQUIRE(currentPlayedTime.has_value());
    CHECK(currentPlayedTime->totalSeconds == 50'000);
    CHECK(currentPlayedTime->levelSeconds == 10'000);
    CHECK(currentPlayedTime->showInChat == 1);

    ow::core::ByteWriter instance;
    instance.put(std::uint32_t{2}).put(std::uint32_t{1});
    f.deliver(opcode::SMSG_INSTANCE_DIFFICULTY, std::move(instance).data());
    const auto currentInstanceDifficulty = session.loginState().instanceDifficulty;
    REQUIRE(currentInstanceDifficulty.has_value());
    CHECK(currentInstanceDifficulty->difficulty == 2);
    CHECK(currentInstanceDifficulty->dynamic == 1);

    ow::core::ByteWriter dungeon;
    dungeon.put(std::uint32_t{1}).put(std::uint32_t{1}).put(std::uint32_t{0});
    f.deliver(opcode::MSG_SET_DUNGEON_DIFFICULTY, std::move(dungeon).data());
    const auto currentDungeonDifficulty = session.loginState().dungeonDifficulty;
    REQUIRE(currentDungeonDifficulty.has_value());
    CHECK(currentDungeonDifficulty->difficulty == 1);
    CHECK(currentDungeonDifficulty->inGroup == 0);

    ow::core::ByteWriter phase;
    phase.put(std::uint32_t{0x12345678});
    f.deliver(opcode::SMSG_SET_PHASE_SHIFT, std::move(phase).data());
    CHECK(session.loginState().phaseMask == 0x12345678);

    ow::core::ByteWriter sound;
    sound.put(std::uint32_t{456}).put(std::uint64_t{0xF130000000000123ull});
    f.deliver(opcode::SMSG_PLAY_OBJECT_SOUND, std::move(sound).data());
    // Sound only and no audio: handled (logged), nothing kept (T-0301).
    CHECK(session.disconnectReason().empty());

    // Advancing the fixture's clock moves Session::now(), playedSeconds(), and clockNow() past gameTimeAt.
    const auto beforeNow = session.now();
    const auto beforeGameTimeAt = session.worldStateInfo().gameTimeAt;
    CHECK(session.playedSeconds() == 50'000);
    f.advance(std::chrono::seconds(5));
    CHECK(session.now() == beforeNow + 5000);
    CHECK(session.playedSeconds() == 50'005);
    CHECK(session.clockNow() - beforeGameTimeAt == std::chrono::seconds(5));
}
