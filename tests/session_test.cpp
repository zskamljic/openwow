// client::Session driven by tests through SessionFixture (tests/session_fixture.hpp): a fake transport
// instead of the world server, the real login steps and network thread. One case per handler group
// shows the pattern; T-0172/T-0173 cover the rest of session.cpp.

#include "session_fixture.hpp"
#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <tuple>
#include <vector>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kWolf = 0xF130000299000123;

std::vector<std::uint8_t> u32(std::uint32_t v) {
    return {
        static_cast<std::uint8_t>(v),
        static_cast<std::uint8_t>(v >> 8),
        static_cast<std::uint8_t>(v >> 16),
        static_cast<std::uint8_t>(v >> 24),
    };
}

} // namespace

TEST_CASE("session: logs in over a transport and places us where our create block says") {
    SessionFixture f;
    auto& s = f.session();
    CHECK(s.playerGuid() == SessionFixture::kSelf);
    CHECK(s.character().name == "Owtwo");
    CHECK(s.mapId() == SessionFixture::kMap);
    CHECK(s.loginPosition().x == doctest::Approx(SessionFixture::kX));
    // What the client sends on the way in: the character list, then the login with our guid.
    REQUIRE(f.sent(opcode::CMSG_CHAR_ENUM).size() == 1);
    const auto login = f.sent(opcode::CMSG_PLAYER_LOGIN);
    REQUIRE(login.size() == 1);
    ow::core::ByteReader r(login[0]);
    CHECK(r.getOr<std::uint64_t>(0) == SessionFixture::kSelf);
    // Our own create block is the placement the app applies.
    const auto placed = s.takeTeleport();
    REQUIRE(placed);
    CHECK(placed->position.y == doctest::Approx(SessionFixture::kY));
    CHECK_FALSE(placed->newMap);
}

TEST_CASE("session: SMSG_ATTACKSTART has us attacking; a swing from a seat stands up first") {
    SessionFixture f;
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    ow::core::ByteWriter w;
    w.put(SessionFixture::kSelf).put(kWolf); // full u64 guids (docs/protocol/combat.md)
    f.deliver(opcode::SMSG_ATTACKSTART, std::move(w).data());
    CHECK(f.session().attacking());
    CHECK(f.session().attackTarget() == kWolf);

    // Sitting: the swing request goes out after the stand-up request (0x006E2610).
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_BYTES_1, 1}});
    f.transport().clearSent();
    f.session().attack(kWolf);
    const auto sent = f.transport().sent();
    const auto at = [&](std::uint32_t op) {
        return std::ranges::find(sent, op, &ow::test::FakeTransport::Sent::opcode) - sent.begin();
    };
    REQUIRE(at(opcode::CMSG_STANDSTATECHANGE) < static_cast<std::ptrdiff_t>(sent.size()));
    CHECK(at(opcode::CMSG_STANDSTATECHANGE) < at(opcode::CMSG_ATTACKSWING));
}

TEST_CASE("session: our health reaching 0 is death, reported once") {
    SessionFixture f;
    (void)f.session().takeLifeEvents();
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_HEALTH, 0}});
    CHECK(f.session().dead());
    const auto events = f.session().takeLifeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ow::client::Session::LifeEvent::Kind::Died);
    CHECK(f.session().takeLifeEvents().empty());
}

TEST_CASE("session: stand state requests follow the client's rules (docs/re/stand-state.md)") {
    SessionFixture f;
    auto& s = f.session();
    CHECK(s.requestStandState(1)); // standing still: sit down
    REQUIRE(f.sent(opcode::CMSG_STANDSTATECHANGE).size() == 1);
    CHECK(f.sent(opcode::CMSG_STANDSTATECHANGE)[0] == u32(1));

    ow::client::MoverState moving;
    moving.forward = true;
    s.updateMover(moving);
    CHECK_FALSE(s.requestStandState(1)); // not while moving
    s.updateMover({});

    // Seated (the server's field), starting to move asks to stand up.
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_BYTES_1, 1}});
    f.transport().clearSent();
    s.updateMover(moving);
    REQUIRE(f.sent(opcode::CMSG_STANDSTATECHANGE).size() == 1);
    CHECK(f.sent(opcode::CMSG_STANDSTATECHANGE)[0] == u32(0));
    // Only as the move starts: the next tick of the same move asks nothing more.
    s.updateMover(moving);
    CHECK(f.sent(opcode::CMSG_STANDSTATECHANGE).size() == 1);

    // Standing up is allowed on the move; sitting is not.
    CHECK(s.requestStandState(0));
    CHECK_FALSE(s.requestStandState(3));
    s.updateMover({});

    // Dead: no stand-state change at all, and starting to move asks for nothing.
    f.setValues(SessionFixture::kSelf, {{uf::UNIT_FIELD_HEALTH, 0}});
    f.transport().clearSent();
    CHECK_FALSE(s.requestStandState(0));
    s.updateMover(moving);
    CHECK(f.sent(opcode::CMSG_STANDSTATECHANGE).empty());
}

TEST_CASE("session: SMSG_START_MIRROR_TIMER starts the breath bar") {
    SessionFixture f;
    ow::core::ByteWriter w;
    w.put(std::uint32_t{1}).put(std::uint32_t{60000}).put(std::uint32_t{60000}).put(std::int32_t{-1});
    w.put(std::uint8_t{0}).put(std::uint32_t{0}); // not paused, no spell
    f.deliver(opcode::SMSG_START_MIRROR_TIMER, std::move(w).data());
    const auto& breath = f.session().mirrorTimers()[1];
    REQUIRE(breath);
    CHECK(breath->max == 60000);
    CHECK(breath->scale == -1);
}

TEST_CASE("session: a root survives only as long as the server's own view of us says so (T-0074)") {
    SessionFixture f;
    const auto& s = f.session();
    // SMSG_FORCE_MOVE_ROOT: pguid, u32 counter; we ack and are rooted.
    ow::core::ByteWriter root;
    ow::net::writePackedGuid(root, SessionFixture::kSelf);
    root.put(std::uint32_t{7});
    f.deliver(opcode::SMSG_FORCE_MOVE_ROOT, std::move(root).data());
    CHECK(s.moverRooted());
    CHECK(f.sent(opcode::CMSG_FORCE_MOVE_ROOT_ACK).size() == 1);

    // A map change: the server creates us again, without the Root flag - no unroot ever comes, and the
    // player must not stay frozen (it did: killed in Orgrimmar, teleported to Goldshire, never moved again).
    f.create(SessionFixture::kSelf, ow::net::ObjectTypeId::Player, {{uf::UNIT_FIELD_HEALTH, 100}},
             ow::net::update_flag::Self);
    CHECK_FALSE(s.moverRooted());

    // And a create block that does carry it roots us.
    f.create(SessionFixture::kSelf, ow::net::ObjectTypeId::Player, {{uf::UNIT_FIELD_HEALTH, 100}},
             ow::net::update_flag::Self, ow::net::movement_flag::Root);
    CHECK(s.moverRooted());
}

TEST_CASE("session: the server unroots us as it rooted us, ack included") {
    SessionFixture f;
    const auto& s = f.session();
    ow::core::ByteWriter root; // SMSG_FORCE_MOVE_ROOT: packed guid, u32 counter
    ow::net::writePackedGuid(root, SessionFixture::kSelf);
    root.put(std::uint32_t{1});
    f.deliver(opcode::SMSG_FORCE_MOVE_ROOT, std::move(root).data());
    CHECK(s.moverRooted());

    // SMSG_FORCE_MOVE_UNROOT: the same shape, the opposite ack and root off.
    f.transport().clearSent();
    ow::core::ByteWriter unroot;
    ow::net::writePackedGuid(unroot, SessionFixture::kSelf);
    unroot.put(std::uint32_t{2});
    f.deliver(opcode::SMSG_FORCE_MOVE_UNROOT, std::move(unroot).data());
    CHECK_FALSE(s.moverRooted());
    const auto unroots = f.sent(opcode::CMSG_FORCE_MOVE_UNROOT_ACK);
    REQUIRE(unroots.size() == 1);
    ow::core::ByteReader a(unroots[0]);
    CHECK(ow::net::readPackedGuid(a) == SessionFixture::kSelf);
    CHECK(a.get<std::uint32_t>() == 2); // the counter, echoed
    CHECK(ow::net::readMovementInfo(a).flags == 0);
    CHECK(a.remaining() == 0);
}

TEST_CASE("session: a collision height is stored and answered with the captured ack layout") {
    SessionFixture f;
    const auto& s = f.session();
    CHECK_FALSE(s.collisionHeight().has_value());

    // SMSG_MOVE_SET_COLLISION_HGT: packed guid, u32 counter, f32 height (0x007307A0).
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, SessionFixture::kSelf);
    w.put(std::uint32_t{7}).put(2.031f);
    f.deliver(opcode::SMSG_MOVE_SET_COLLISION_HGT, std::move(w).data());
    REQUIRE(s.collisionHeight().has_value());
    CHECK(*s.collisionHeight() == doctest::Approx(2.031f));

    const auto acks = f.sent(opcode::CMSG_MOVE_SET_COLLISION_HGT_ACK);
    REQUIRE(acks.size() == 1);
    ow::core::ByteReader a(acks[0]);
    CHECK(ow::net::readPackedGuid(a) == SessionFixture::kSelf);
    CHECK(a.get<std::uint32_t>() == 7); // the counter, echoed
    (void)ow::net::readMovementInfo(a);
    CHECK(a.get<float>() == doctest::Approx(2.031f));
    CHECK(a.remaining() == 0);
}

TEST_CASE("session: a forced speed change is applied to our mover and answered") {
    SessionFixture f;
    const auto& s = f.session();
    CHECK(s.moverSpeeds().run == doctest::Approx(7.0f)); // our create block carries the speeds

    // SMSG_FORCE_RUN_SPEED_CHANGE: packed guid, u32 counter, a u8 (the original caches the speed
    // again when non-zero), f32 speed. We apply it, then ack.
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, SessionFixture::kSelf);
    w.put(std::uint32_t{9}).put(std::uint8_t{0}).put(14.0f);
    f.deliver(opcode::SMSG_FORCE_RUN_SPEED_CHANGE, std::move(w).data());
    CHECK(s.moverSpeeds().run == doctest::Approx(14.0f));
    const auto acks = f.sent(opcode::CMSG_FORCE_RUN_SPEED_CHANGE_ACK);
    REQUIRE(acks.size() == 1);
    ow::core::ByteReader a(acks[0]);
    CHECK(ow::net::readPackedGuid(a) == SessionFixture::kSelf);
    CHECK(a.get<std::uint32_t>() == 9); // the counter, echoed
    const auto info = ow::net::readMovementInfo(a);
    CHECK(info.flags == 0);                          // we are not moving
    CHECK(a.get<float>() == doctest::Approx(14.0f)); // the new speed at the end
    CHECK(a.remaining() == 0);

    // The other three forced speeds carry no extra byte, and each answers with its own ack.
    const std::array speedCases{
        std::tuple{opcode::SMSG_FORCE_WALK_SPEED_CHANGE, opcode::CMSG_FORCE_WALK_SPEED_CHANGE_ACK,
                   &ow::net::MoveSpeeds::walk, 3.5f},
        std::tuple{opcode::SMSG_FORCE_RUN_BACK_SPEED_CHANGE, opcode::CMSG_FORCE_RUN_BACK_SPEED_CHANGE_ACK,
                   &ow::net::MoveSpeeds::runBack, 2.5f},
        std::tuple{opcode::SMSG_FORCE_SWIM_SPEED_CHANGE, opcode::CMSG_FORCE_SWIM_SPEED_CHANGE_ACK,
                   &ow::net::MoveSpeeds::swim, 4.5f},
    };
    for (const auto& [op, ackOp, field, value] : speedCases) {
        ow::core::ByteWriter change;
        ow::net::writePackedGuid(change, SessionFixture::kSelf);
        change.put(std::uint32_t{1}).put(value); // counter, speed
        f.deliver(op, std::move(change).data());
        const auto speeds = s.moverSpeeds();
        CHECK(speeds.*field == doctest::Approx(value));
        const auto ack = f.sent(ackOp);
        REQUIRE(ack.size() == 1);
        ow::core::ByteReader r(ack[0]);
        CHECK(ow::net::readPackedGuid(r) == SessionFixture::kSelf);
        CHECK(r.get<std::uint32_t>() == 1);
        CHECK(ow::net::readMovementInfo(r).flags == 0); // our plain MovementInfo between
        CHECK(r.get<float>() == doctest::Approx(value));
        CHECK(r.remaining() == 0);
    }
}

TEST_CASE("session: another unit's speed arrives through the movement opcodes (both layouts)") {
    SessionFixture f;
    auto& s = f.session();
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    const auto& wolf = *s.objects().find(kWolf);
    CHECK(wolf.speeds().run == doctest::Approx(7.0f));

    // MSG_MOVE_SET_RUN_SPEED carries the unit's MovementInfo before the new speed.
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, kWolf);
    ow::net::writeMovementInfo(w, ow::net::MovementInfo{}); // flags 0: nothing optional follows
    w.put(3.5f);
    f.deliver(opcode::MSG_MOVE_SET_RUN_SPEED, std::move(w).data());
    CHECK(wolf.speeds().run == doctest::Approx(3.5f));
    CHECK(wolf.speeds().walk == doctest::Approx(7.0f)); // one field at a time

    // SMSG_SPLINE_SET_RUN_SPEED carries none: guid, speed.
    ow::core::ByteWriter spline;
    ow::net::writePackedGuid(spline, kWolf);
    spline.put(9.0f);
    f.deliver(opcode::SMSG_SPLINE_SET_RUN_SPEED, std::move(spline).data());
    CHECK(wolf.speeds().run == doctest::Approx(9.0f));

    // A guid we do not know (the object is gone): ignored, no crash.
    ow::core::ByteWriter stray;
    ow::net::writePackedGuid(stray, 0x99999);
    stray.put(5.0f);
    f.deliver(opcode::SMSG_SPLINE_SET_RUN_SPEED, std::move(stray).data());
}

TEST_CASE("session: MSG_MOVE_TELEPORT_ACK moves us (and echoes the ack); SMSG_NEW_WORLD clears the world") {
    SessionFixture f;
    auto& s = f.session();
    (void)s.takeTeleport(); // the login placement, tested above

    // A teleport within the map: packed guid, u32 counter, MovementInfo. We answer it with
    // MSG_MOVE_TELEPORT_ACK: guid, counter and our client time.
    ow::core::ByteWriter w;
    ow::net::writePackedGuid(w, SessionFixture::kSelf);
    w.put(std::uint32_t{1});
    ow::net::MovementInfo moved;
    moved.time = 12345;
    moved.position = {.x = SessionFixture::kX + 10, .y = SessionFixture::kY, .z = SessionFixture::kZ};
    moved.orientation = 2.0f;
    ow::net::writeMovementInfo(w, moved);
    f.deliver(opcode::MSG_MOVE_TELEPORT_ACK, std::move(w).data());
    const auto acks = f.sent(opcode::MSG_MOVE_TELEPORT_ACK);
    REQUIRE(acks.size() == 1);
    ow::core::ByteReader a(acks[0]);
    CHECK(ow::net::readPackedGuid(a) == SessionFixture::kSelf);
    CHECK(a.get<std::uint32_t>() == 1); // the counter, echoed
    CHECK(a.get<std::uint32_t>() > 0);  // our client clock
    auto taken = s.takeTeleport();
    REQUIRE(taken);
    auto tp = taken.value_or(ow::client::Teleport{});
    CHECK(tp.position.x == doctest::Approx(SessionFixture::kX + 10));
    CHECK(tp.orientation == doctest::Approx(2.0f));
    CHECK_FALSE(tp.newMap);
    CHECK(s.mapId() == SessionFixture::kMap);
    CHECK(s.takeTeleport() == std::nullopt); // the app applies it once

    // A map change (SMSG_NEW_WORLD: u32 map, the position, the orientation): everything goes away -
    // the server sends it all again after our worldport ack.
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    f.deliver(opcode::SMSG_NEW_WORLD, [&] {
        ow::core::ByteWriter nw;
        nw.put(std::uint32_t{1}).put(SessionFixture::kX + 30).put(SessionFixture::kY).put(SessionFixture::kZ);
        nw.put(0.5f);
        return std::move(nw).data();
    }());
    CHECK(s.mapId() == 1);
    taken = s.takeTeleport();
    REQUIRE(taken);
    tp = taken.value_or(ow::client::Teleport{});
    CHECK(tp.mapId == 1);
    CHECK(tp.position.x == doctest::Approx(SessionFixture::kX + 30));
    CHECK(tp.newMap); // the world is not loaded yet: finishWorldPort() follows
    CHECK(s.objects().find(kWolf) == nullptr);
}

TEST_CASE("session: the server's movement states ride on our mover and are acked") {
    SessionFixture f;
    auto& s = f.session();
    CHECK_FALSE(s.moverCanFly());

    // SMSG_MOVE_SET_CAN_FLY: packed guid, u32 counter, nothing else (captures/2026-10-11-185601.owpk).
    // We apply it, then ack with our MovementInfo carrying the flag and a trailing 1.0f.
    ow::core::ByteWriter fly;
    ow::net::writePackedGuid(fly, SessionFixture::kSelf);
    fly.put(std::uint32_t{0x1C});
    f.deliver(opcode::SMSG_MOVE_SET_CAN_FLY, std::move(fly).data());
    CHECK(s.moverCanFly());
    CHECK(s.moverFlags() == ow::net::movement_flag::CanFly);
    auto acks = f.sent(opcode::CMSG_MOVE_SET_CAN_FLY_ACK);
    REQUIRE(acks.size() == 1);
    {
        ow::core::ByteReader a(acks[0]);
        CHECK(ow::net::readPackedGuid(a) == SessionFixture::kSelf);
        CHECK(a.get<std::uint32_t>() == 0x1C);
        CHECK(ow::net::readMovementInfo(a).flags == ow::net::movement_flag::CanFly);
        CHECK(a.get<float>() == 1.0f); // the state was applied
        CHECK(a.remaining() == 0);
    }

    // Unsetting it clears the flag and answers 0.0f in the same ack opcode.
    f.transport().clearSent();
    ow::core::ByteWriter land;
    ow::net::writePackedGuid(land, SessionFixture::kSelf);
    land.put(std::uint32_t{0x1D});
    f.deliver(opcode::SMSG_MOVE_UNSET_CAN_FLY, std::move(land).data());
    CHECK_FALSE(s.moverCanFly());
    acks = f.sent(opcode::CMSG_MOVE_SET_CAN_FLY_ACK);
    REQUIRE(acks.size() == 1);
    {
        ow::core::ByteReader a(acks[0]);
        CHECK(ow::net::readPackedGuid(a) == SessionFixture::kSelf);
        CHECK(a.get<std::uint32_t>() == 0x1D);
        CHECK(ow::net::readMovementInfo(a).flags == 0);
        CHECK(a.get<float>() == 0.0f);
        CHECK(a.remaining() == 0);
    }

    // Water walk and hover keep their own flags and their own ack opcodes.
    for (const auto& [op, ackOp, mask] : std::array{
             std::tuple{opcode::SMSG_MOVE_WATER_WALK, opcode::CMSG_MOVE_WATER_WALK_ACK,
                        ow::net::movement_flag::WaterWalking},
             std::tuple{opcode::SMSG_MOVE_SET_HOVER, opcode::CMSG_MOVE_HOVER_ACK, ow::net::movement_flag::Hover},
         }) {
        f.transport().clearSent();
        ow::core::ByteWriter w;
        ow::net::writePackedGuid(w, SessionFixture::kSelf);
        w.put(std::uint32_t{3});
        f.deliver(op, std::move(w).data());
        CHECK((s.moverFlags() & mask) != 0);
        const auto ack = f.sent(ackOp);
        REQUIRE(ack.size() == 1);
        ow::core::ByteReader r(ack[0]);
        CHECK(ow::net::readPackedGuid(r) == SessionFixture::kSelf);
        CHECK(r.get<std::uint32_t>() == 3);
        CHECK((ow::net::readMovementInfo(r).flags & mask) != 0);
        CHECK(r.get<float>() == 1.0f);
        CHECK(r.remaining() == 0);
    }

    // Our own movement carries what the server imposed: the next MSG_MOVE_* has both flags. The first
    // updateMover only primes the sender (it has no previous state to compare against).
    ow::client::MoverState moving;
    moving.forward = true;
    s.updateMover({});
    f.transport().clearSent();
    s.updateMover(moving);
    const auto moves = f.sent(opcode::MSG_MOVE_START_FORWARD);
    REQUIRE(moves.size() == 1);
    ow::core::ByteReader m(moves[0]);
    CHECK(ow::net::readPackedGuid(m) == SessionFixture::kSelf);
    const auto flags = ow::net::readMovementInfo(m).flags;
    CHECK((flags & ow::net::movement_flag::WaterWalking) != 0);
    CHECK((flags & ow::net::movement_flag::Hover) != 0);
    CHECK((flags & ow::net::movement_flag::Forward) != 0);

    // A create block after a map change replaces the whole set, not just the root.
    f.create(SessionFixture::kSelf, ow::net::ObjectTypeId::Player, {{uf::UNIT_FIELD_HEALTH, 100}},
             ow::net::update_flag::Self, ow::net::movement_flag::CanFly);
    CHECK(s.moverCanFly());
    CHECK_FALSE(s.moverWaterWalk());
    CHECK_FALSE(s.moverHover());
}

TEST_CASE("session: 0x33E/0x33F change our mover's flags2 and ack with 0x340 (T-0465)") {
    SessionFixture f;
    const auto& s = f.session();
    CHECK_FALSE(s.moverCanTransitionSwimFly());
    CHECK(s.moverFlags2() == 0);

    ow::core::ByteWriter set;
    ow::net::writePackedGuid(set, SessionFixture::kSelf);
    set.put(std::uint32_t{0x31}); // packed guid + counter, no other payload
    f.deliver(opcode::SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY, std::move(set).data());
    CHECK(s.moverCanTransitionSwimFly());
    CHECK(s.moverFlags2() == ow::net::movement_flag::CanTransitionSwimAndFly2);
    CHECK(s.moverFlags() == 0); // MovementFlags itself is untouched
    auto acks = f.sent(opcode::CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK);
    REQUIRE(acks.size() == 1);
    {
        ow::core::ByteReader a(acks[0]);
        CHECK(ow::net::readPackedGuid(a) == SessionFixture::kSelf);
        CHECK(a.get<std::uint32_t>() == 0x31);
        const auto info = ow::net::readMovementInfo(a);
        CHECK(info.flags2 == ow::net::movement_flag::CanTransitionSwimAndFly2);
        CHECK(a.get<float>() == 1.0f); // applied
        CHECK(a.remaining() == 0);
    }

    f.transport().clearSent();
    ow::core::ByteWriter clear;
    ow::net::writePackedGuid(clear, SessionFixture::kSelf);
    clear.put(std::uint32_t{0x32});
    f.deliver(opcode::SMSG_MOVE_UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY, std::move(clear).data());
    CHECK_FALSE(s.moverCanTransitionSwimFly());
    CHECK(s.moverFlags2() == 0);
    acks = f.sent(opcode::CMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY_ACK);
    REQUIRE(acks.size() == 1);
    {
        ow::core::ByteReader a(acks[0]);
        CHECK(ow::net::readPackedGuid(a) == SessionFixture::kSelf);
        CHECK(a.get<std::uint32_t>() == 0x32);
        const auto info = ow::net::readMovementInfo(a);
        CHECK(info.flags2 == 0);
        CHECK(a.get<float>() == 0.0f); // cleared
        CHECK(a.remaining() == 0);
    }
}

TEST_CASE("session: another unit's spline move states land on that object") {
    SessionFixture f;
    auto& s = f.session();
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    const auto& wolf = *s.objects().find(kWolf);
    const auto wolfFlags = [&] { return ow::test::requireValue(wolf.movement()).flags; };

    ow::core::ByteWriter root;
    ow::net::writePackedGuid(root, kWolf);
    f.deliver(opcode::SMSG_SPLINE_MOVE_ROOT, std::move(root).data());
    REQUIRE(wolf.movement().has_value());
    CHECK((wolfFlags() & ow::net::movement_flag::Root) != 0);

    ow::core::ByteWriter unroot;
    ow::net::writePackedGuid(unroot, kWolf);
    f.deliver(opcode::SMSG_SPLINE_MOVE_UNROOT, std::move(unroot).data());
    CHECK((wolfFlags() & ow::net::movement_flag::Root) == 0);

    // Our own guid: the same state is mirrored into the mover, which is what sends our movement.
    CHECK_FALSE(s.moverRooted());
    ow::core::ByteWriter self;
    ow::net::writePackedGuid(self, SessionFixture::kSelf);
    f.deliver(opcode::SMSG_SPLINE_MOVE_ROOT, std::move(self).data());
    CHECK(s.moverRooted());
    CHECK(s.moverFlags() == ow::net::movement_flag::Root);
    // Only the server-imposed part is mirrored: swimming is the app's to report, not a flag that would
    // then stick to every packet we send.
    ow::core::ByteWriter swim;
    ow::net::writePackedGuid(swim, SessionFixture::kSelf);
    f.deliver(opcode::SMSG_SPLINE_MOVE_START_SWIM, std::move(swim).data());
    CHECK(s.moverFlags() == ow::net::movement_flag::Root);
}

TEST_CASE("session: SMSG_DISMOUNT changes no movement state and is not answered") {
    SessionFixture f;
    auto& s = f.session();
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    const auto& wolf = *s.objects().find(kWolf);

    // The client's handler touches no movement flags (0x00741A40), and an unknown guid is ignored.
    ow::core::ByteWriter mount;
    ow::net::writePackedGuid(mount, kWolf);
    f.transport().clearSent();
    const auto before = wolf.movement();
    f.deliver(opcode::SMSG_DISMOUNT, std::move(mount).data());
    CHECK(wolf.movement().has_value() == before.has_value());
    CHECK(s.stats().parseErrors == 0);
    ow::core::ByteWriter ghost;
    ow::net::writePackedGuid(ghost, 0xDEAD);
    f.deliver(opcode::SMSG_DISMOUNT, std::move(ghost).data());
    CHECK(f.transport().sent().empty()); // the client answers nothing
}

// The auto-repeat spell (orig: 0x00D397D0): stopping it tells the server (0x00807560), a melee swing stops it
// (0x006E2610), and SMSG_CANCEL_AUTO_REPEAT for us stops it without a reply (0x0072D130).
TEST_CASE("session: shooting starts, stops and is cancelled") {
    SessionFixture f;
    f.create(kWolf, ow::net::ObjectTypeId::Unit, {{uf::UNIT_FIELD_HEALTH, 50}});
    CHECK(f.session().autoRepeat() == 0);
    f.transport().clearSent();
    f.session().stopAutoRepeat(true); // nothing to stop: nothing sent
    CHECK(f.sent(opcode::CMSG_CANCEL_AUTO_REPEAT_SPELL).empty());
    f.session().startAutoRepeat(75);
    CHECK(f.session().autoRepeat() == 75);
    f.session().attack(kWolf);
    CHECK(f.session().autoRepeat() == 0);
    CHECK(f.sent(opcode::CMSG_CANCEL_AUTO_REPEAT_SPELL).size() == 1);

    f.session().startAutoRepeat(75);
    f.transport().clearSent();
    ow::core::ByteWriter w;
    w.put(std::uint8_t{0x03}).put(std::uint8_t{0xEB}).put(std::uint8_t{0x03}); // kSelf 0x3EB packed
    f.deliver(opcode::SMSG_CANCEL_AUTO_REPEAT, std::move(w).data());
    CHECK(f.session().autoRepeat() == 0);
    CHECK(f.sent(opcode::CMSG_CANCEL_AUTO_REPEAT_SPELL).empty());
}
