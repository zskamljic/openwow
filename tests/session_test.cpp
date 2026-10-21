// client::Session driven by tests through SessionFixture (tests/session_fixture.hpp): a fake transport
// instead of the world server, the real login steps and network thread. One case per handler group
// shows the pattern; T-0172/T-0173 cover the rest of session.cpp.

#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <vector>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kWolf = 0xF130000299000123;

std::vector<std::uint8_t> u32(std::uint32_t v) {
    return {std::uint8_t(v), std::uint8_t(v >> 8), std::uint8_t(v >> 16), std::uint8_t(v >> 24)};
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
    auto& s = f.session();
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
