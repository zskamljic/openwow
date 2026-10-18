#include "test_env.hpp"

#include "ow/core/bytes.hpp"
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
    core::ByteWriter w;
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
    core::ByteWriter w;
    w.put(static_cast<std::uint8_t>(0xFF));
    for (int i = 0; i < 8; ++i) w.put(static_cast<std::uint8_t>(0x10 + i));
    auto guidOnly = std::move(w).data();

    core::ByteWriter full;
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
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_HEARTBEAT));
    CHECK(opcode::isMoveOpcode(opcode::MSG_MOVE_SET_FACING));
    CHECK_FALSE(opcode::isMoveOpcode(opcode::MSG_MOVE_TELEPORT_ACK)); // needs an ack: a different handler
    // Not moves: the update object family, monster move and destroy are handled separately.
    CHECK_FALSE(opcode::isMoveOpcode(opcode::SMSG_UPDATE_OBJECT));
    CHECK_FALSE(opcode::isMoveOpcode(opcode::SMSG_MONSTER_MOVE));
    CHECK_FALSE(opcode::isMoveOpcode(opcode::SMSG_DESTROY_OBJECT));
    CHECK_FALSE(opcode::isMoveOpcode(0xFFFFFFFF));
}

TEST_CASE("move: destroy object is a full GUID and a died flag") {
    // As the server sent it (captures/2026-10-11-185601.owpk, 349.309 s).
    const std::vector<std::uint8_t> payload = {0xb0, 0x07, 0x00, 0x0d, 0x02, 0x00, 0x30, 0xf1, 0x00};
    auto d = parseDestroyObject(payload);
    REQUIRE(d.has_value());
    CHECK(d->guid == 0xF130'0002'0D00'07B0ull);
    CHECK_FALSE(d->died);

    auto died = payload;
    died.back() = 1;
    CHECK(parseDestroyObject(died)->died);
    CHECK_FALSE(parseDestroyObject(std::span(payload).first(8)).has_value());
}

// A real SMSG_MONSTER_MOVE from AzerothCore (captures/2026-10-11-113542.owpk, 15.196 s): a
// Northshire creature walking a 4-point path, two of them as packed offsets.
const std::vector<std::uint8_t> kMonsterMove = {
    0xdb, 0x51, 0x03, 0x2b, 0x01, 0x30, 0xf1, 0x00, 0xe7, 0xd9, 0x0b, 0xc6, 0x18, 0x2d, 0x58, 0xc2, 0xa2, 0xb9, 0xb7,
    0x42, 0xf8, 0xb4, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x71, 0x12, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0xa5,
    0x03, 0x0c, 0xc6, 0xa9, 0x64, 0x42, 0xc2, 0x99, 0x82, 0xb7, 0x42, 0xfa, 0x1f, 0xc0, 0xff, 0x07, 0xe8, 0xff, 0xff};

TEST_CASE("move: monster move is a spline with packed intermediate points") {
    auto m = parseMonsterMove(kMonsterMove);
    REQUIRE(m.has_value());
    CHECK(m->guid == 0xF130'0001'2B00'0351ull);
    CHECK(m->type == MonsterMoveType::Normal);
    CHECK(m->flags == 0);
    CHECK(m->duration == 4721);
    REQUIRE(m->path.size() == 4); // start, two unpacked offsets, destination
    CHECK(m->path[0].x == doctest::Approx(-8950.4756f));
    CHECK(m->path[1].x == doctest::Approx(-8954.1934f));
    CHECK(m->path[1].y == doctest::Approx(-52.0712f));
    CHECK(m->path[1].z == doctest::Approx(92.0588f));
    CHECK(m->path[2].x == doctest::Approx(-8957.4434f));
    CHECK(m->path[3].x == doctest::Approx(-8960.9111f));
    CHECK(m->path[3].y == doctest::Approx(-48.5983f));

    // Halfway in time is halfway along the path; past the end holds the destination.
    const auto half = evaluatePath(*m, m->duration / 2);
    CHECK_FALSE(half.finished);
    CHECK(half.position.x < m->path[1].x);
    CHECK(half.position.x > m->path[2].x);
    const auto end = evaluatePath(*m, m->duration + 100);
    CHECK(end.finished);
    CHECK(end.position.x == doctest::Approx(m->path[3].x));

    auto truncated = kMonsterMove;
    truncated.pop_back();
    CHECK_FALSE(parseMonsterMove(truncated).has_value());
}

TEST_CASE("move: a stop monster move has nothing after the type") {
    core::ByteWriter w;
    writePackedGuid(w, 0x42);
    w.put(std::uint8_t{0});
    w.put(1.0f).put(2.0f).put(3.0f);
    w.put(std::uint32_t{7});
    w.put(std::uint8_t{1}); // stop
    auto m = parseMonsterMove(std::move(w).data());
    REQUIRE(m.has_value());
    CHECK(m->type == MonsterMoveType::Stop);
    REQUIRE(m->path.size() == 1);
    CHECK(evaluatePath(*m, 0).position.z == doctest::Approx(3.0f));
}

TEST_CASE("move: teleport ack and speed change from the server") {
    // MSG_MOVE_TELEPORT_ACK as the server sent it (captures/2026-10-11-185601.owpk, 332.295 s).
    const std::vector<std::uint8_t> teleport = {0x03, 0xea, 0x03, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                0x00, 0x00, 0x00, 0x4c, 0x31, 0x06, 0x00, 0x00, 0x68, 0x12,
                                                0xc6, 0x00, 0x00, 0x66, 0xc3, 0x00, 0x00, 0x68, 0x42, 0xd0,
                                                0x0f, 0x49, 0x40, 0x00, 0x00, 0x00, 0x00};
    auto t = parseForcedMove(opcode::MSG_MOVE_TELEPORT_ACK, teleport);
    REQUIRE(t.has_value());
    CHECK(t->guid == 0x3EA);
    CHECK(t->counter == 1);
    REQUIRE(t->movement.has_value());
    CHECK(t->movement->position.x == doctest::Approx(-9370.0f));
    CHECK(t->movement->position.z == doctest::Approx(58.0f));

    // ...and the client's answer (338.300 s): guid, counter, time.
    const std::vector<std::uint8_t> ack = {0x03, 0xea, 0x03, 0x01, 0x00, 0x00, 0x00, 0x67, 0x5c, 0x94, 0x02};
    CHECK(buildTeleportAck(0x3EA, 1, 0x02945C67) == ack);

    core::ByteWriter w;
    writePackedGuid(w, 0x3EA);
    w.put(std::uint32_t{5}).put(std::uint8_t{1}).put(14.0f);
    auto s = parseForcedMove(opcode::SMSG_FORCE_RUN_SPEED_CHANGE, std::move(w).data());
    REQUIRE(s.has_value());
    CHECK(s->counter == 5);
    CHECK(s->speed.value() == doctest::Approx(14.0f));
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

    // A heartbeat from the original client while falling (captures/2026-10-11-185601.owpk,
    // 341.301 s) round trips byte for byte.
    const std::vector<std::uint8_t> heartbeat = {
        0x03, 0xea, 0x03, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0xa9, 0x7c, 0x94, 0x02, 0x00, 0x68, 0x12, 0xc6,
        0x00, 0x00, 0x66, 0xc3, 0xbd, 0x5a, 0x5e, 0x42, 0xd0, 0x0f, 0x49, 0x40, 0xf4, 0x01, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xbf, 0x17, 0x22, 0x2a, 0x36, 0x00, 0x00, 0x00, 0x00};
    auto hb = parseMove(heartbeat);
    REQUIRE(hb.has_value());
    CHECK(hb->movement.flags == (movement_flag::Falling | movement_flag::FallingFar));
    CHECK(hb->movement.fallTime == 500);
    REQUIRE(hb->movement.jump.has_value());
    CHECK(hb->movement.jump->cosAngle == doctest::Approx(-1.0f)); // facing pi: cos first, then sin
    CHECK(hb->movement.jump->sinAngle == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(buildMovePacket(hb->guid, hb->movement) == heartbeat);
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
