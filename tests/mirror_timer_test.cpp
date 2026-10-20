#include "ow/core/bytes.hpp"
#include "ow/net/mirror_timer.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <utility>

using namespace ow::net;

// Payloads as AzerothCore's WorldPackets::Misc::StartMirrorTimer / StopMirrorTimer write them, which
// is the order NetClient_HandleMirrorTimer (0x00519A50) reads: type, value, max, scale, paused, spell.
TEST_CASE("net: SMSG_START_MIRROR_TIMER - breath running out") {
    ow::core::ByteWriter w;
    w.put(std::uint32_t{1}).put(std::uint32_t{180000}).put(std::uint32_t{180000}).put(std::int32_t{-1});
    w.put(std::uint8_t{0}).put(std::uint32_t{0});
    const auto start = parseStartMirrorTimer(std::move(w).data());
    REQUIRE(start);
    CHECK(start->type == std::to_underlying(MirrorTimerType::Breath));
    CHECK(start->value == 180000);
    CHECK(start->max == 180000);
    CHECK(start->scale == -1);
    CHECK(start->paused == 0);
    CHECK(start->spellId == 0);
}

TEST_CASE("net: SMSG_START_MIRROR_TIMER - a truncated payload is an error") {
    ow::core::ByteWriter w;
    w.put(std::uint32_t{0}).put(std::uint32_t{60000}).put(std::uint32_t{60000}).put(std::int32_t{-1});
    w.put(std::uint8_t{0}); // no spell id
    CHECK_FALSE(parseStartMirrorTimer(std::move(w).data()));
}

TEST_CASE("net: SMSG_PAUSE_MIRROR_TIMER and SMSG_STOP_MIRROR_TIMER") {
    ow::core::ByteWriter pause;
    pause.put(std::uint32_t{2}).put(std::uint8_t{1});
    const auto p = parsePauseMirrorTimer(std::move(pause).data());
    REQUIRE(p);
    CHECK(p->type == 2);
    CHECK(p->paused == 1);

    ow::core::ByteWriter stop;
    stop.put(std::uint32_t{1});
    const auto s = parseStopMirrorTimer(std::move(stop).data());
    REQUIRE(s);
    CHECK(*s == 1);
    CHECK_FALSE(parseStopMirrorTimer({}));
}
