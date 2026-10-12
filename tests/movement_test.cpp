#include "test_env.hpp"

#include "ow/net/byte_buffer.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/world_session.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace ow;
using namespace net;

namespace {

MovementInfo simpleMove(float x, float y, float z, std::uint32_t time) {
    MovementInfo m;
    m.time = time;
    m.position = Vec3{x, y, z};
    m.orientation = 1.5f;
    return m;
}

// A packed GUID for 0x1234, which is two bytes: mask 0b11 then 0x34, 0x12.
std::vector<std::uint8_t> movePayload(std::uint64_t guid, const MovementInfo& m) {
    ByteWriter w;
    w.put(static_cast<std::uint8_t>(0x03));
    w.put(static_cast<std::uint8_t>(guid & 0xFF));
    w.put(static_cast<std::uint8_t>((guid >> 8) & 0xFF));
    w.put(m.flags);
    w.put(m.flags2);
    w.put(m.time);
    w.put(m.position.x);
    w.put(m.position.y);
    w.put(m.position.z);
    w.put(m.orientation);
    w.put(m.fallTime);
    return std::move(w).data();
}

} // namespace

TEST_CASE("move: a MSG_MOVE payload is a packed GUID plus a MovementInfo") {
    const auto m = simpleMove(10.0f, 20.0f, 30.0f, 0x11223344);
    const auto payload = movePayload(0x1234, m);

    auto parsed = parseMove(payload);
    REQUIRE(parsed.has_value());
    CHECK(parsed->guid == 0x1234);
    CHECK(parsed->movement.time == 0x11223344);
    CHECK(parsed->movement.position.x == doctest::Approx(10.0f));
    CHECK(parsed->movement.position.y == doctest::Approx(20.0f));
    CHECK(parsed->movement.position.z == doctest::Approx(30.0f));
    CHECK(parsed->movement.orientation == doctest::Approx(1.5f));
}

TEST_CASE("move: the GUID is read low byte first") {
    // A full 8-byte GUID exercises every mask bit.
    ByteWriter w;
    w.put(static_cast<std::uint8_t>(0xFF));
    for (int i = 0; i < 8; ++i) w.put(static_cast<std::uint8_t>(0x10 + i));
    auto guidOnly = std::move(w).data();

    ByteWriter full;
    full.bytes(guidOnly);
    MovementInfo m = simpleMove(0, 0, 0, 0);
    full.put(m.flags);
    full.put(m.flags2);
    full.put(m.time);
    full.put(0.0f);
    full.put(0.0f);
    full.put(0.0f);
    full.put(0.0f);
    full.put(m.fallTime);

    auto parsed = parseMove(std::move(full).data());
    REQUIRE(parsed.has_value());
    CHECK(parsed->guid == 0x1716151413121110ULL);
}

TEST_CASE("move: trailing bytes are an error, not a silent mismatch") {
    // The client seeks to the end rather than checking, so a layout difference there is invisible.
    // We would rather fail loudly than produce a position that is quietly wrong.
    auto payload = movePayload(0x1234, simpleMove(1, 2, 3, 4));
    payload.push_back(0xAA);
    CHECK_FALSE(parseMove(payload).has_value());
}

TEST_CASE("move: a truncated payload is an error") {
    const auto payload = movePayload(0x1234, simpleMove(1, 2, 3, 4));
    for (std::size_t cut = 1; cut < payload.size(); ++cut) {
        CHECK_MESSAGE(!parseMove(std::span{payload}.first(cut)).has_value(), "accepted a truncated payload at " << cut);
    }
}

TEST_CASE("move: opcode classification") {
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_START_FORWARD));
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_STOP));
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_START_STRAFE_LEFT));
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_SET_RUN_MODE));
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_START_SWIM));
    // Not moves: the update object family, monster move and destroy are handled separately.
    CHECK_FALSE(opcode::isMoveOpcode(opcode::SMSG_UPDATE_OBJECT));
    CHECK_FALSE(opcode::isMoveOpcode(opcode::SMSG_MONSTER_MOVE));
    CHECK_FALSE(opcode::isMoveOpcode(opcode::SMSG_DESTROY_OBJECT));
    CHECK_FALSE(opcode::isMoveOpcode(0xFFFFFFFF));
}

TEST_CASE("move: destroy object carries one packed GUID") {
    ByteWriter w;
    w.put(static_cast<std::uint8_t>(0x07));
    w.put(static_cast<std::uint8_t>(0x01));
    w.put(static_cast<std::uint8_t>(0x02));
    w.put(static_cast<std::uint8_t>(0x03));
    auto guid = parseDestroyObject(std::move(w).data());
    REQUIRE(guid.has_value());
    CHECK(*guid == 0x030201);

    ByteWriter extra;
    extra.put(static_cast<std::uint8_t>(0x00));
    extra.put(static_cast<std::uint8_t>(0xFF));
    CHECK_FALSE(parseDestroyObject(std::move(extra).data()).has_value());
}

TEST_CASE("move: monster move carries the nine speeds") {
    MovementInfo m = simpleMove(5, 6, 7, 100);
    ByteWriter w;
    w.put(static_cast<std::uint8_t>(0x01));
    w.put(static_cast<std::uint8_t>(0x42));
    w.put(m.flags);
    w.put(m.flags2);
    w.put(m.time);
    w.put(m.position.x);
    w.put(m.position.y);
    w.put(m.position.z);
    w.put(m.orientation);
    w.put(m.fallTime);
    for (int i = 0; i < 9; ++i) w.put(2.5f + static_cast<float>(i)); // walk .. pitchRate

    auto parsed = parseMonsterMove(std::move(w).data());
    REQUIRE(parsed.has_value());
    CHECK(parsed->guid == 0x42);
    CHECK(parsed->speeds.size() == 9);
    CHECK(parsed->speeds[0] == doctest::Approx(2.5f));
    CHECK(parsed->speeds[8] == doctest::Approx(10.5f));
    // No spline flag, so no spline follows.
    CHECK_FALSE(parsed->spline.has_value());
}

TEST_CASE("move: interpolation between two updates") {
    MoveInterpolator it;
    CHECK(it.updates() == 0);
    // Before any update there is nothing to say.
    CHECK(it.at(1000).position.x == doctest::Approx(0.0f));

    MovePacket a;
    a.movement = simpleMove(0, 0, 0, 1000);
    it.update(a, 1000);

    // With only one update we hold the last position rather than guessing.
    CHECK(it.at(1100).position.x == doctest::Approx(0.0f));

    MovePacket b;
    b.movement = simpleMove(100, 0, 0, 2000);
    it.update(b, 2000);
    CHECK(it.updates() == 2);

    // Halfway between the two updates.
    auto mid = it.at(1500);
    CHECK(mid.position.x == doctest::Approx(50.0f));
    // At, and past, the newest update we hold the newest position.
    CHECK(it.at(2000).position.x == doctest::Approx(100.0f));
    CHECK(it.at(9999).position.x == doctest::Approx(100.0f));
    // Before the oldest update, hold the oldest - never extrapolate backwards.
    CHECK(it.at(500).position.x == doctest::Approx(0.0f));
    // And exactly at the oldest update we get the older position.
    CHECK(it.at(1000).position.x == doctest::Approx(0.0f));
}

TEST_CASE("move: interpolation survives a clock jump and a long gap") {
    MoveInterpolator it;
    MovePacket a;
    a.movement = simpleMove(0, 0, 0, 1000);
    it.update(a, 1000);
    MovePacket b;
    b.movement = simpleMove(100, 0, 0, 2000);
    it.update(b, 2000);

    // Two updates arriving in the same millisecond: the span is zero, so hold, do not divide.
    CHECK(it.at(2000).position.x == doctest::Approx(100.0f));
    // A clock that jumped backwards: time 10 is before the oldest update, so we hold the
    // oldest position rather than extrapolating into it.
    CHECK(it.at(10).position.x == doctest::Approx(0.0f));
    // A clock that jumped far forwards: hold the newest, do not project past it.
    CHECK(it.at(1000000).position.x == doctest::Approx(100.0f));
}

TEST_CASE("move: reset clears the history") {
    MoveInterpolator it;
    MovePacket a;
    a.movement = simpleMove(5, 5, 5, 1);
    it.update(a, 100);
    it.reset();
    CHECK(it.updates() == 0);
    CHECK(it.at(200).position.x == doctest::Approx(0.0f));
}

TEST_CASE("move: the builders round trip through the parsers") {
    MovementInfo m = simpleMove(7.25f, 8.5f, 9.75f, 0xDEADBEEF);
    // Set the flags that make the parser read each optional back. The builder keys off these,
    // so a field without its flag would not survive the round trip - deliberately.
    m.flags = movement_flag::Falling | movement_flag::Flying | movement_flag::SplineElevation;
    m.flags2 = 0;
    m.pitch = 0.5f;
    m.splineElevation = 1.5f;
    m.jump = MovementInfo::Jump{1.0f, 0.0f, 1.0f, 2.0f};

    const auto payload = buildMovePacket(0xABCDEF, m);
    auto parsed = parseMove(payload);
    REQUIRE(parsed.has_value());
    CHECK(parsed->guid == 0xABCDEF);
    CHECK(parsed->movement.position.x == doctest::Approx(7.25f));
    CHECK(parsed->movement.time == 0xDEADBEEF);
    CHECK(parsed->movement.pitch.value() == doctest::Approx(0.5f));
    CHECK(parsed->movement.splineElevation.value() == doctest::Approx(1.5f));
    CHECK(parsed->movement.flags == m.flags);
    REQUIRE(parsed->movement.jump.has_value());
    CHECK(parsed->movement.jump->xySpeed == doctest::Approx(2.0f));

    const auto hb = buildHeartbeat(0x1234, 1000, 2000);
    ByteReader r(hb);
    CHECK(readPackedGuid(r) == 0x1234);
    CHECK(r.getOr<std::uint32_t>(0) == 1000);
    CHECK(r.getOr<std::uint32_t>(0) == 2000);
    CHECK(r.remaining() == 0);
}

TEST_CASE("move: a builder with a transport survives the round trip") {
    MovementInfo m = simpleMove(1, 2, 3, 4);
    m.flags = movement_flag::OnTransport;
    TransportInfo t;
    t.guid = 0x99;
    t.offset = Vec3{0.5f, 0.25f, 0.125f};
    t.orientation = 1.0f;
    t.time = 555;
    t.seat = 2;
    m.transport = t;

    auto parsed = parseMove(buildMovePacket(0x77, m));
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->movement.transport.has_value());
    CHECK(parsed->movement.transport->guid == 0x99);
    CHECK(parsed->movement.transport->offset.z == doctest::Approx(0.125f));
    CHECK(parsed->movement.transport->time == 555);
    CHECK(parsed->movement.transport->seat == 2);
    CHECK_FALSE(parsed->movement.transport->time2.has_value());
}