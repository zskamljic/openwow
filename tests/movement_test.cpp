#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/world_session.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <span>
#include <utility> // std::to_underlying

using namespace ow;
using namespace net;

namespace {

MovementInfo simpleMove(float x, float y, float z, std::uint32_t time) {
    MovementInfo m;
    m.time = time;
    m.position = Vec3{.x = x, .y = y, .z = z};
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
    for (int i = 0; i < 8; ++i) {
        w.put(static_cast<std::uint8_t>(0x10 + i));
    }
    auto guidOnly = std::move(w).data();

    core::ByteWriter full;
    full.bytes(guidOnly);
    MovementInfo const m = simpleMove(0, 0, 0, 0);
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
constexpr std::array<std::uint8_t, 57> kMonsterMove = {
    0xdb, 0x51, 0x03, 0x2b, 0x01, 0x30, 0xf1, 0x00, 0xe7, 0xd9, 0x0b, 0xc6, 0x18, 0x2d, 0x58, 0xc2, 0xa2, 0xb9, 0xb7,
    0x42, 0xf8, 0xb4, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x71, 0x12, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0xa5,
    0x03, 0x0c, 0xc6, 0xa9, 0x64, 0x42, 0xc2, 0x99, 0x82, 0xb7, 0x42, 0xfa, 0x1f, 0xc0, 0xff, 0x07, 0xe8, 0xff, 0xff,
};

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

    CHECK_FALSE(parseMonsterMove(std::span(kMonsterMove).first(kMonsterMove.size() - 1)).has_value()); // one byte short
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
    const std::vector<std::uint8_t> teleport = {
        0x03, 0xea, 0x03, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x4c, 0x31, 0x06, 0x00, 0x00, 0x68, 0x12, 0xc6, 0x00, 0x00, 0x66, 0xc3, 0x00,
        0x00, 0x68, 0x42, 0xd0, 0x0f, 0x49, 0x40, 0x00, 0x00, 0x00, 0x00,
    };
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

TEST_CASE("move: SMSG_MOVE_SET_COLLISION_HGT carries a height, sent back as a speed-style ack") {
    // Stampy's enter (captures/2026-11-23-170059.owpk, 95.230 s): packed guid, counter, f32 height.
    const std::vector<std::uint8_t> set = {0x03, 0x32, 0x04, 0x03, 0x00, 0x00, 0x00, 0xe7, 0xfb, 0x01, 0x40};
    auto forced = parseForcedMove(opcode::SMSG_MOVE_SET_COLLISION_HGT, set);
    REQUIRE(forced.has_value());
    CHECK(forced->guid == 0x432);
    CHECK(forced->counter == 3);
    REQUIRE(forced->height.has_value());
    CHECK(*forced->height == doctest::Approx(2.031f));

    // The captured ack (95.230 s) is exactly the same layout as the forced-speed acks, with the height in
    // place of the speed: packed guid, counter, MovementInfo, f32.
    const std::vector<std::uint8_t> ack = {
        0x03, 0x32, 0x04, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xef,
        0x08, 0x9b, 0x06, 0x00, 0x60, 0x0b, 0xc6, 0x00, 0x00, 0xf0, 0xc2, 0x31, 0x2e, 0xa4,
        0x42, 0xdb, 0x0f, 0xc9, 0x3f, 0x04, 0x00, 0x00, 0x00, 0xe7, 0xfb, 0x01, 0x40,
    };
    core::ByteReader r(ack);
    const auto guid = readPackedGuid(r);
    const auto counter = r.getOr<std::uint32_t>(0);
    const auto movement = readMovementInfo(r);
    const auto height = r.getOr<float>(0);
    CHECK(r.ok());
    CHECK(guid == forced->guid);
    CHECK(counter == forced->counter);
    CHECK(height == *forced->height);
    CHECK(buildSpeedChangeAck(guid, counter, movement, height) == ack);
}

TEST_CASE("move: the forced state packets name one flag change and their own ack") {
    // SMSG_MOVE_SET_CAN_FLY from captures/2026-10-11-185601.owpk (1112.063 s): packed guid,
    // u32 counter, nothing else - the state is the opcode itself.
    const std::vector<std::uint8_t> canFly = {0x03, 0xea, 0x03, 0x1c, 0x00, 0x00, 0x00};
    auto forced = parseForcedMove(opcode::SMSG_MOVE_SET_CAN_FLY, canFly);
    REQUIRE(forced.has_value());
    CHECK(forced->guid == 0x3EA);
    CHECK(forced->counter == 0x1C);
    CHECK_FALSE(forced->speed.has_value());

    const auto set = ow::test::requireValue(forcedFlagChange(opcode::SMSG_MOVE_SET_CAN_FLY));
    CHECK(set.set == movement_flag::CanFly);
    CHECK(set.clear == 0);
    CHECK(set.ackOpcode == opcode::CMSG_MOVE_SET_CAN_FLY_ACK);
    // Unsetting can-fly also drops Flying, which the original's setter (0x0098C240) clears.
    const auto unset = ow::test::requireValue(forcedFlagChange(opcode::SMSG_MOVE_UNSET_CAN_FLY));
    CHECK(unset.set == 0);
    CHECK(unset.clear == (movement_flag::CanFly | movement_flag::Flying));
    CHECK(unset.ackOpcode == opcode::CMSG_MOVE_SET_CAN_FLY_ACK);

    const auto walk = ow::test::requireValue(forcedFlagChange(opcode::SMSG_MOVE_WATER_WALK));
    CHECK(walk.set == movement_flag::WaterWalking);
    CHECK(walk.ackOpcode == opcode::CMSG_MOVE_WATER_WALK_ACK);
    const auto land = ow::test::requireValue(forcedFlagChange(opcode::SMSG_MOVE_LAND_WALK));
    CHECK(land.clear == movement_flag::WaterWalking);
    CHECK(land.ackOpcode == opcode::CMSG_MOVE_WATER_WALK_ACK);

    // Setting hover drops a spline elevation the unit carried (orig 0x00987460).
    const auto hover = ow::test::requireValue(forcedFlagChange(opcode::SMSG_MOVE_SET_HOVER));
    CHECK(hover.set == movement_flag::Hover);
    CHECK(hover.clear == movement_flag::SplineElevation);
    CHECK(hover.ackOpcode == opcode::CMSG_MOVE_HOVER_ACK);
    const auto noHover = ow::test::requireValue(forcedFlagChange(opcode::SMSG_MOVE_UNSET_HOVER));
    CHECK(noHover.clear == movement_flag::Hover);

    // Anything else is not one of ours.
    CHECK_FALSE(forcedFlagChange(opcode::MSG_MOVE_START_FORWARD).has_value());
    // Every opcode Session registers is answered by the table.
    for (const auto op : kForcedFlagOpcodes) {
        CHECK(forcedFlagChange(op).has_value());
    }
}

TEST_CASE("move: 0x33E/0x33F set and clear MovementFlags2 0x4000 (T-0465)") {
    // Static RE only: Unit_HandleForcedMove 0x007307A0 reads the packed guid and u32 counter, then calls
    // 0x006EF150(set) / 0x006EF150(clear), which queue move event 0x38 / 0x39. No other payload.
    // AzerothCore never sends these opcodes, so there is no capture to compare against.
    const std::vector<std::uint8_t> setBytes = {0x03, 0xea, 0x03, 0x2e, 0x00, 0x00, 0x00};
    auto set = parseForcedMove(opcode::SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY, setBytes);
    REQUIRE(set.has_value());
    CHECK(set->guid == 0x3EA);
    CHECK(set->counter == 0x2E);
    CHECK_FALSE(set->speed.has_value());
    CHECK_FALSE(set->knockBack.has_value());
    CHECK_FALSE(set->movement.has_value());
    const auto setChange =
        ow::test::requireValue(forcedFlagChange(opcode::SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY));
    CHECK(setChange.set == 0);
    CHECK(setChange.clear == 0);
    CHECK(setChange.set2 == movement_flag::CanTransitionSwimAndFly2);
    CHECK(setChange.clear2 == 0);
    CHECK(setChange.ackOpcode == opcode::CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK);

    const std::vector<std::uint8_t> clearBytes = {0x03, 0xea, 0x03, 0x2f, 0x00, 0x00, 0x00};
    auto clear = parseForcedMove(opcode::SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY, clearBytes);
    REQUIRE(clear.has_value());
    CHECK(clear->guid == 0x3EA);
    CHECK(clear->counter == 0x2F);
    const auto clearChange =
        ow::test::requireValue(forcedFlagChange(opcode::SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY));
    CHECK(clearChange.set2 == 0);
    CHECK(clearChange.clear2 == movement_flag::CanTransitionSwimAndFly2);
    CHECK(clearChange.ackOpcode == opcode::CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK);
}

TEST_CASE("move: the 0x340 ack is the can-fly ack layout with flags2 set (T-0465)") {
    // CGUnit_ApplyMoveEvent 0x006ED0F0 cases 0x38/0x39 hand opcode 0x340, the applied float 1.0f/0.0f and the
    // counter to CGUnit_C_OnMoveEvent 0x007413F0 -> CGUnit_C_SendMovePacket 0x0071F0C0 ->
    // CGUnit_C_BuildMovePacket 0x0071EF80. 0x340 is in that builder's counter (0x00990370), MovementInfo
    // (0x00990420) and trailing-float (0x007151F0) opcode sets, exactly like 0x345.
    // Bytes below are the captured can-fly ack in the neighbouring test with its flags2 word (bytes 11/12)
    // set to 0x4000; the client writes the new flags2 into the ack before sending it.
    const std::vector<std::uint8_t> ack = {
        0x03, 0xea, 0x03, 0x1c, 0x00, 0x00, 0x00, // packed guid, counter
        0x00, 0x00, 0x00, 0x01,                   // MovementFlags CanFly
        0x00, 0x40,                               // MovementFlags2 0x4000
        0x5c, 0x42, 0xa0, 0x02,                   // time
        0xf6, 0x72, 0x15, 0xc6,                   // x
        0x73, 0x78, 0x17, 0xc4,                   // y
        0x7b, 0xc3, 0x69, 0x42,                   // z
        0xd0, 0x0f, 0x49, 0x40,                   // orientation
        0x00, 0x00, 0x00, 0x00,                   // fall time
        0x00, 0x00, 0x80, 0x3f,                   // applied float 1.0
    };
    core::ByteReader r(ack);
    CHECK(readPackedGuid(r) == 0x3EA);
    CHECK(r.get<std::uint32_t>() == 0x1C);
    const auto info = readMovementInfo(r);
    CHECK(info.flags2 == movement_flag::CanTransitionSwimAndFly2);
    CHECK(r.get<float>() == 1.0f);
    CHECK(r.remaining() == 0);
    CHECK(buildMoveFlagAck(0x3EA, 0x1C, info, true) == ack);

    // Clearing it writes 0.0f and the mover's flags2 without the bit.
    auto clearedInfo = info;
    clearedInfo.flags2 = 0;
    auto cleared = ack;
    cleared[11] = cleared[12] = 0;
    cleared[ack.size() - 4] = 0;
    cleared[ack.size() - 3] = 0;
    cleared[ack.size() - 2] = 0;
    cleared[ack.size() - 1] = 0;
    CHECK(buildMoveFlagAck(0x3EA, 0x1C, clearedInfo, false) == cleared);
}

TEST_CASE("move: buildMoveFlagAck reproduces the captured can-fly ack byte for byte") {
    // The client's answer to SMSG_MOVE_SET_CAN_FLY (captures/2026-10-11-185601.owpk, 1113.058 s):
    // packed guid, counter, the full MovementInfo, then a float - 1.0 when the state was applied,
    // 0.0 when it was cleared (the 45 clear acks in that capture all end 00 00 00 00).
    const std::vector<std::uint8_t> captured = {
        0x03, 0xea, 0x03, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x5c,
        0x42, 0xa0, 0x02, 0xf6, 0x72, 0x15, 0xc6, 0x73, 0x78, 0x17, 0xc4, 0x7b, 0xc3, 0x69,
        0x42, 0xd0, 0x0f, 0x49, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3f,
    };
    core::ByteReader r(captured);
    CHECK(readPackedGuid(r) == 0x3EA);
    CHECK(r.get<std::uint32_t>() == 0x1C);
    const auto info = readMovementInfo(r);
    CHECK(info.flags == movement_flag::CanFly);
    CHECK(buildMoveFlagAck(0x3EA, 0x1C, info, true) == captured);

    // Clearing writes the same layout with 0.0f at the end.
    const auto cleared = buildMoveFlagAck(0x3EA, 0x1C, info, false);
    REQUIRE(cleared.size() == captured.size());
    CHECK(cleared.back() == 0x00);
    CHECK(cleared[captured.size() - 2] == 0x00);
}

TEST_CASE("move: SMSG_SPLINE_MOVE_* is the unit's guid") {
    // captures/2026-10-11-185601.owpk (358.321 s): SMSG_SPLINE_MOVE_ROOT for a creature.
    const std::vector<std::uint8_t> root = {0xdb, 0xad, 0x07, 0x0d, 0x02, 0x30, 0xf1};
    auto state = parseSplineMove(opcode::SMSG_SPLINE_MOVE_ROOT, root);
    REQUIRE(state.has_value());
    CHECK(state->guid == 0xF130'0002'0D00'07ADull);
    CHECK(state->opcode == opcode::SMSG_SPLINE_MOVE_ROOT);

    // A non-spline opcode, and a payload with a byte too many, are both refused.
    CHECK_FALSE(parseSplineMove(opcode::MSG_MOVE_START_FORWARD, root).has_value());
    auto trailing = root;
    trailing.push_back(0);
    CHECK_FALSE(parseSplineMove(opcode::SMSG_SPLINE_MOVE_ROOT, trailing).has_value());
    for (const auto op : kSplineMoveStateOpcodes) {
        CHECK(parseSplineMove(op, root).has_value());
    }
}

TEST_CASE("move: splineMoveFlags is the client's CMovement setter for each opcode") {
    using namespace movement_flag;
    // Root (0x0098C4F0): drops the keys and the pending key changes; a falling unit only gets
    // PendingRoot, and an already rooted one is left as it is.
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_ROOT, Forward | TurnLeft | PendingStop | Walking, 0) ==
          (Root | Walking));
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_ROOT, Falling | Forward, 0) == (Falling | Forward | PendingRoot));
    // T-0297: OnTransport here is our proxy for the client's CMovement +0xBC active-spline test, not that test.
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_ROOT, Falling | OnTransport, 0) == (Falling | OnTransport | Root));
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_ROOT, Root | Forward, 0) == (Root | Forward));
    // Unroot (0x0098C550) clears both.
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_UNROOT, Root | PendingRoot | Walking, 0) == Walking);

    // Set flying (0x00989890): only with CanFly and no pending root; Root stays.
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_SET_FLYING, Swimming, 0) == Swimming);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_SET_FLYING, CanFly | PendingRoot, 0) == (CanFly | PendingRoot));
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_SET_FLYING, CanFly | Root | Swimming | Falling | SplineElevation,
                          0) == (CanFly | Root | Flying));
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_UNSET_FLYING, CanFly | Flying | Ascending | PitchUp, 0) == CanFly);

    // Stop swimming (0x0098BFF0) keeps the pitch keys when pitching is always allowed (flags2 0x20).
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_STOP_SWIM, Swimming | Ascending | PitchUp, 0) == 0);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_STOP_SWIM, Swimming | PitchUp, AlwaysAllowPitching2) == PitchUp);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_START_SWIM, Flying | SplineElevation, 0) == Swimming);

    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_SET_HOVER, SplineElevation, 0) == Hover);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_UNSET_HOVER, Hover, 0) == 0);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_WATER_WALK, 0, 0) == WaterWalking);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_LAND_WALK, WaterWalking, 0) == 0);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_FEATHER_FALL, 0, 0) == FallingSlow);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_NORMAL_FALL, FallingSlow, 0) == 0);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_SET_WALK_MODE, 0, 0) == Walking);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_SET_RUN_MODE, Walking, 0) == 0);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_GRAVITY_DISABLE, 0, 0) == DisableGravity);
    CHECK(splineMoveFlags(opcode::SMSG_SPLINE_MOVE_GRAVITY_ENABLE, DisableGravity, 0) == 0);
    // Any other opcode leaves the flags alone.
    CHECK(splineMoveFlags(opcode::MSG_MOVE_START_FORWARD, Forward, 0) == Forward);
}

TEST_CASE("move: SMSG_DISMOUNT carries only the unit's guid") {
    CHECK(parseDismount(std::vector<std::uint8_t>{0x03, 0x6c, 0x01}) == std::uint64_t{0x16C});
    CHECK(parseDismount(std::vector<std::uint8_t>{0x01, 0xe7}) == std::uint64_t{0xE7});
    CHECK_FALSE(parseDismount(std::vector<std::uint8_t>{}).has_value());
    CHECK_FALSE(parseDismount(std::vector<std::uint8_t>{0x01, 0xe7, 0x00}).has_value());
}

TEST_CASE("move: the builders round trip through the parsers") {
    MovementInfo m = simpleMove(7.25f, 8.5f, 9.75f, 0xDEADBEEF);
    // Set the flags that make the parser read each optional back. The builder keys off these,
    // so a field without its flag would not survive the round trip - deliberately.
    m.flags = movement_flag::Falling | movement_flag::Flying | movement_flag::SplineElevation;
    m.flags2 = 0;
    m.pitch = 0.5f;
    m.splineElevation = 1.5f;
    m.jump = MovementInfo::Jump{.zSpeed = 1.0f, .cosAngle = 0.0f, .sinAngle = 1.0f, .xySpeed = 2.0f};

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
        0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xbf, 0x17, 0x22, 0x2a, 0x36, 0x00, 0x00, 0x00, 0x00,
    };
    auto hb = parseMove(heartbeat);
    REQUIRE(hb.has_value());
    CHECK(hb->movement.flags == (movement_flag::Falling | movement_flag::FallingFar));
    CHECK(hb->movement.fallTime == 500);
    REQUIRE(hb->movement.jump.has_value());
    CHECK(hb->movement.jump->cosAngle == doctest::Approx(-1.0f));
    CHECK(hb->movement.jump->sinAngle == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(buildMovePacket(hb->guid, hb->movement) == heartbeat);
}

TEST_CASE("move: a builder with a transport survives the round trip") {
    MovementInfo m = simpleMove(1, 2, 3, 4);
    m.flags = movement_flag::OnTransport;
    TransportInfo t;
    t.guid = 0x99;
    t.offset = Vec3{.x = 0.5f, .y = 0.25f, .z = 0.125f};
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

TEST_CASE("move: buildSpeedChangeAck is packed guid, counter, movement info, new speed") {
    // AzerothCore's HandleForceSpeedChangeOpcodes (CMSG_FORCE_RUN_SPEED_CHANGE_ACK and the other
    // five) reads a packed guid, a uint32 counter, the full MovementInfo, then the new speed.
    MovementInfo m;
    m.time = 26;
    m.position = Vec3{.x = 1.0f, .y = 2.0f, .z = 3.0f};
    m.orientation = 1.5f;
    const auto ack = buildSpeedChangeAck(0x1234, 5, m, 7.0f);
    core::ByteWriter expected;
    expected.bytes(std::vector<std::uint8_t>{0x03, 0x34, 0x12}); // packed guid
    expected.put<std::uint32_t>(5);                              // counter
    expected.put<std::uint32_t>(0);                              // flags
    expected.put<std::uint16_t>(0);                              // flags2
    expected.put<std::uint32_t>(26);                             // time
    expected.put(1.0f).put(2.0f).put(3.0f);
    expected.put(1.5f);             // orientation
    expected.put<std::uint32_t>(0); // fallTime
    expected.put(7.0f);             // the new speed
    const auto exp = expected.data();
    REQUIRE(ack.size() == exp.size());
    for (std::size_t i = 0; i < exp.size(); ++i) {
        CHECK_MESSAGE(ack[i] == exp[i], "byte " << i << ": ack " << int(ack[i]) << " != expected " << int(exp[i]));
    }
}

namespace {

// One Movement update block with only the Living flag: a plain MovementInfo whose flags say
// SplineEnabled, the nine move speeds, then the spline itself (AzerothCore's MovementInfo
// WriteSplineData: flags, the facing variant, the timers and modulo floats, effectStartTime, the
// point count, the points, the mode, the final destination).
void writeSplineBlock(core::ByteWriter& w, std::uint32_t splineFlags) {
    w.put<std::uint32_t>(1); // one block
    w.put<std::uint8_t>(std::to_underlying(UpdateType::Movement));
    writePackedGuid(w, 0x1234);
    w.put<std::uint16_t>(update_flag::Living);
    w.put(movement_flag::SplineEnabled); // MovementInfo.flags, u32
    w.put<std::uint16_t>(0);             // flags2
    w.put<std::uint32_t>(26);            // time
    w.put(1.0f).put(2.0f).put(3.0f);     // position
    w.put(1.5f);                         // orientation
    w.put<std::uint32_t>(0);             // fallTime
    for (std::size_t i = 0; i < MoveSpeeds::kCount; ++i) {
        w.put(0.0f);
    }
    w.put(splineFlags);
    if ((splineFlags & 0x00020000) != 0) {
        w.put(1.25f); // kFinalAngle: faces this angle
    } else if ((splineFlags & 0x00010000) != 0) {
        w.put(std::uint64_t{0xF130'0001'2B00'0351}); // kFinalTarget
    } else if ((splineFlags & 0x00008000) != 0) {
        w.put(4.0f).put(5.0f).put(6.0f); // kFinalPoint
    }
    w.put<std::uint32_t>(300).put<std::uint32_t>(1200).put<std::uint32_t>(7);
    w.put(0.5f).put(2.0f).put(0.25f); // durationMod, durationModNext, verticalAcceleration
    w.put<std::uint32_t>(100);        // effectStartTime
    w.put<std::uint32_t>(3);          // three spline points
    w.put(10.0f).put(11.0f).put(12.0f);
    w.put(13.0f).put(14.0f).put(15.0f);
    w.put(16.0f).put(17.0f).put(18.0f);
    w.put<std::uint8_t>(3);             // the spline mode
    w.put(19.0f).put(20.0f).put(21.0f); // the final destination
}

} // namespace

TEST_CASE("move: a living update block with a spline keeps the spline") {
    core::ByteWriter w;
    writeSplineBlock(w, 0x00008000); // kFinalPoint
    const auto parsed = parseUpdateObject(std::move(w).data());
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 1);
    CHECK(parsed->at(0).type == UpdateType::Movement);
    CHECK(parsed->at(0).guid == 0x1234);
    REQUIRE(parsed->at(0).movement.has_value());
    REQUIRE(parsed->at(0).movement->movement.has_value());
    CHECK((parsed->at(0).movement->movement->flags & movement_flag::SplineEnabled) != 0);
    const auto& s = *parsed->at(0).movement->spline;
    CHECK(s.flags == 0x00008000);
    CHECK(s.timePassed == 300);
    CHECK(s.duration == 1200);
    CHECK(s.id == 7);
    CHECK(s.durationMod == doctest::Approx(0.5f));
    CHECK(s.durationModNext == doctest::Approx(2.0f));
    CHECK(s.verticalAcceleration == doctest::Approx(0.25f));
    CHECK(s.effectStartTime == 100);
    REQUIRE(s.points.size() == 3);
    CHECK(s.points[0].x == doctest::Approx(10.0f));
    CHECK(s.points[1].y == doctest::Approx(14.0f));
    CHECK(s.points[2].z == doctest::Approx(18.0f));
    CHECK(s.mode == 3);
    CHECK(s.finalPoint.has_value());
    const auto finalPoint = ow::test::requireValue(s.finalPoint);
    CHECK(finalPoint.x == doctest::Approx(4.0f));
    CHECK(finalPoint.y == doctest::Approx(5.0f));
    CHECK(finalPoint.z == doctest::Approx(6.0f));
    CHECK(s.finalDestination.x == doctest::Approx(19.0f));
    CHECK(s.finalDestination.y == doctest::Approx(20.0f));
    CHECK(s.finalDestination.z == doctest::Approx(21.0f));
}

TEST_CASE("move: the spline flag decides which facing it carries") {
    // 0x00008000 final point, 0x00010000 final target guid, 0x00020000 final angle: exactly one
    // facing field is read, and the spline flags say which.
    // An anonymous struct type cannot be named for std::array; the table is three cases used once.
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays) std::array cannot name it
    const struct {
        std::uint32_t flags{};
        float angle{};
        std::uint64_t target{};
        Vec3 point;
    } cases[] = {
        {.flags = 0x00008000, .angle = 0.0f, .target = 0, .point = Vec3{.x = 4.0f, .y = 5.0f, .z = 6.0f}},
        {.flags = 0x00010000, .angle = 0.0f, .target = 0xF130'0001'2B00'0351, .point = Vec3{}},
        {.flags = 0x00020000, .angle = 1.25f, .target = 0, .point = Vec3{}},
    };
    for (const auto& c : cases) {
        core::ByteWriter w;
        writeSplineBlock(w, c.flags);
        const auto parsed = parseUpdateObject(std::move(w).data());
        REQUIRE(parsed.has_value());
        const auto& s = *parsed->at(0).movement->spline;
        CHECK(s.flags == c.flags);
        if ((c.flags & 0x00020000) != 0) {
            REQUIRE(s.finalAngle.has_value());
            CHECK(ow::test::requireValue(s.finalAngle) == doctest::Approx(c.angle));
        }
        if ((c.flags & 0x00010000) != 0) {
            REQUIRE(s.finalTarget.has_value());
            CHECK(ow::test::requireValue(s.finalTarget) == c.target);
        }
        if ((c.flags & 0x00008000) != 0) {
            REQUIRE(s.finalPoint.has_value());
            CHECK(ow::test::requireValue(s.finalPoint).x == doctest::Approx(c.point.x));
        }
    }
}

TEST_CASE("move: a spline claiming more points than the packet has is refused") {
    // The point count sits before the points; claim 40 of them where the payload ends after the
    // three written ones, and readSpline poisons the reader instead of looping.
    core::ByteWriter w;
    writeSplineBlock(w, 0x00008000);
    std::vector<std::uint8_t> payload = std::move(w).data();
    // Walk back over the tail we wrote: 3 points (36), mode (1), the final destination (12).
    const std::size_t countAt = payload.size() - 36 - 1 - 12 - 4;
    CHECK(payload[countAt] == 3); // the point count, exactly where we expect it
    payload[countAt] = 40;        // 40 points * 12 bytes is far beyond what is left
    const auto parsed = parseUpdateObject(payload);
    CHECK_FALSE(parsed.has_value());
}

// MoveSpeeds by wire position (T-0251): each index is its own field, in wire order, and nothing past the ninth.
// at()/setAt() used to index from &walk, which clang-analyzer flags as an out-of-bounds access (undefined
// behaviour, whatever the layout); they go through member pointers now.
TEST_CASE("movement: MoveSpeeds by wire position") {
    ow::net::MoveSpeeds s;
    for (std::size_t i = 0; i < ow::net::MoveSpeeds::kCount; ++i) {
        s.setAt(i, static_cast<float>(i + 1));
    }
    CHECK(s.walk == 1.0f);
    CHECK(s.run == 2.0f);
    CHECK(s.runBack == 3.0f);
    CHECK(s.swim == 4.0f);
    CHECK(s.swimBack == 5.0f);
    CHECK(s.flight == 6.0f);
    CHECK(s.flightBack == 7.0f);
    CHECK(s.turnRate == 8.0f);
    CHECK(s.pitchRate == 9.0f);
    CHECK(s.at(8) == 9.0f);
    CHECK(s.at(9) == 0.0f);
    s.setAt(9, 42.0f); // dropped
    CHECK(s.pitchRate == 9.0f);
}
