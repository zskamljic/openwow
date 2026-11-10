// SMSG_MOVE_KNOCK_BACK for our own mover (T-0205): the client throws its mover (orig FUN_0072D1B0 -> move event
// 0x22 -> FUN_006E9FF0) and acknowledges with the MovementInfo that results (CMSG_MOVE_KNOCK_BACK_ACK;
// docs/protocol/movement.md "Knockback").
#include "session_fixture.hpp"

#include "ow/client/movement_sender.hpp"
#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_object.hpp"
#include "ow/world/player.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <vector>

using namespace ow;
namespace op = net::opcode;
namespace mf = net::movement_flag;

namespace {

// SMSG_MOVE_KNOCK_BACK as AzerothCore's Unit::KnockbackFrom writes it: packed guid, u32 counter, then cos, sin,
// the horizontal speed and the vertical speed (negative is up).
std::vector<std::uint8_t> knockBack(std::uint64_t guid, std::uint32_t counter, float cosAngle, float sinAngle,
                                    float xySpeed, float zSpeed) {
    core::ByteWriter w;
    net::writePackedGuid(w, guid);
    w.put(counter).put(cosAngle).put(sinAngle).put(xySpeed).put(zSpeed);
    return std::move(w).data();
}

bool ground(const glm::dvec3& origin, const glm::vec3&, const glm::vec3&, std::vector<world::CollisionTriangle>& out) {
    const glm::vec3 o(origin);
    const std::array squares{
        std::array{glm::vec3(-500, -500, 0), glm::vec3(500, -500, 0), glm::vec3(500, 500, 0)},
        std::array{glm::vec3(-500, -500, 0), glm::vec3(500, 500, 0), glm::vec3(-500, 500, 0)},
    };
    for (const auto& [a, b, c] : squares) {
        if (auto t = world::CollisionTriangle::make(a - o, b - o, c - o)) {
            out.push_back(*t);
        }
    }
    return true;
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity,bugprone-unchecked-optional-access) doctest CHECK expansions,
// REQUIRE above
TEST_CASE("knockback: the packet's four floats after the counter") {
    const auto bytes = knockBack(0x3EC, 5, 0.6f, -0.8f, 16.0f, -20.0f);
    const auto forced = net::parseForcedMove(op::SMSG_MOVE_KNOCK_BACK, bytes);
    REQUIRE(forced);
    CHECK(forced->guid == 0x3EC);
    CHECK(forced->counter == 5);
    REQUIRE(forced->knockBack);
    CHECK(forced->knockBack->cosAngle == 0.6f);
    CHECK(forced->knockBack->sinAngle == -0.8f);
    CHECK(forced->knockBack->horizontalSpeed == 16.0f);
    CHECK(forced->knockBack->verticalSpeed == -20.0f);
    CHECK_FALSE(net::parseForcedMove(op::SMSG_MOVE_KNOCK_BACK, std::span(bytes).first(bytes.size() - 1)));
}

TEST_CASE("knockback: the controller jumps along the packet's direction, whatever the keys") {
    world::PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    const world::PlayerInput idle;
    pc.update(1.0f / 60.0f, idle, ground);
    REQUIRE_FALSE(pc.airborne());
    pc.knockBack({0.0f, 1.0f}, 16.0f, -20.0f); // north, 16 yards/s, 20 up
    const auto& m = pc.moveState();
    CHECK(m.airborne);
    CHECK(m.jumped);
    CHECK(m.motion.forward);
    CHECK_FALSE(m.forward); // no key: the flags will carry a pending stop
    REQUIRE(m.launch);
    CHECK(m.launch->zSpeed == -20.0f);
    CHECK(m.launch->cosAngle == 0.0f);
    CHECK(m.launch->sinAngle == 1.0f);
    CHECK(m.launch->xySpeed == 16.0f);

    world::PlayerInput back;
    back.backward = true; // noted in the air, not obeyed
    for (int i = 0; i < 30; ++i) {
        pc.update(1.0f / 60.0f, back, ground);
    }
    CHECK(pc.airborne());
    CHECK(pc.position().x == doctest::Approx(0.0));
    CHECK(pc.position().y == doctest::Approx(8.0).epsilon(0.02)); // half a second at 16 yards/s
    CHECK(pc.position().z > 5.0);
    for (int i = 0; i < 240 && pc.airborne(); ++i) {
        pc.update(1.0f / 60.0f, idle, ground);
    }
    CHECK_FALSE(pc.airborne());
    // Our own jump afterwards sends the client's jump speed again.
    world::PlayerInput jump;
    jump.jump = true;
    pc.update(1.0f / 60.0f, jump, ground);
    CHECK(pc.moveState().airborne);
    CHECK_FALSE(pc.moveState().launch);
}

TEST_CASE("knockback: the movement info carries the packet's jump block, Forward and a pending stop") {
    client::MoverState s;
    s.airborne = s.jumped = true;
    s.motionForward = true;
    s.takeoffAngle = 1.0f; // ours would be cos/sin of this; the knockback's are the packet's
    s.launch = net::MovementInfo::Jump{.zSpeed = -20.0f, .cosAngle = 0.6f, .sinAngle = -0.8f, .xySpeed = 16.0f};
    const auto info = client::MovementSender::movementInfo(s, 100);
    CHECK(info.flags == (mf::Forward | mf::PendingStop | mf::Falling));
    REQUIRE(info.jump);
    CHECK(info.jump->zSpeed == -20.0f);
    CHECK(info.jump->cosAngle == 0.6f);
    CHECK(info.jump->sinAngle == -0.8f);
    CHECK(info.jump->xySpeed == 16.0f);
}

TEST_CASE("knockback: the session waits for the app, acks with its state and sends no jump") {
    test::SessionFixture f;
    auto& s = f.session();
    client::MoverState state;
    s.resetMover(state);
    f.deliver(op::SMSG_FORCE_MOVE_ROOT, [] {
        core::ByteWriter w;
        net::writePackedGuid(w, test::SessionFixture::kSelf);
        w.put(std::uint32_t{1});
        return std::move(w).data();
    }());
    REQUIRE(s.moverRooted());
    f.transport().clearSent();

    f.deliver(op::SMSG_MOVE_KNOCK_BACK, knockBack(test::SessionFixture::kSelf, 9, 0.6f, -0.8f, 16.0f, -20.0f));
    CHECK(f.sent(op::CMSG_MOVE_KNOCK_BACK_ACK).empty()); // not before the app has thrown us
    // orig FUN_006E9FF0: unrooted until the landing.
    CHECK_FALSE(s.moverRooted());
    CHECK((s.moverFlags() & mf::PendingRoot) != 0);
    const auto kb = s.takeKnockBack();
    REQUIRE(kb);
    CHECK_FALSE(s.takeKnockBack());

    state.airborne = state.jumped = true;
    state.motionForward = true;
    state.launch = net::MovementInfo::Jump{.zSpeed = -20.0f, .cosAngle = 0.6f, .sinAngle = -0.8f, .xySpeed = 16.0f};
    s.finishKnockBack(state);
    const auto acks = f.sent(op::CMSG_MOVE_KNOCK_BACK_ACK);
    REQUIRE(acks.size() == 1);
    core::ByteReader r(acks[0]);
    CHECK(net::readPackedGuid(r) == test::SessionFixture::kSelf);
    CHECK(r.getOr<std::uint32_t>(0) == 9);
    const auto info = net::readMovementInfo(r);
    CHECK(info.flags == (mf::Forward | mf::PendingStop | mf::Falling | mf::PendingRoot));
    REQUIRE(info.jump);
    CHECK(info.jump->xySpeed == 16.0f);
    CHECK(r.remaining() == 0);
    s.finishKnockBack(state); // once only
    CHECK(f.sent(op::CMSG_MOVE_KNOCK_BACK_ACK).size() == 1);

    // The flight goes on without a MSG_MOVE_JUMP; the landing roots us again.
    f.transport().clearSent();
    s.updateMover(state);
    CHECK(f.sent(op::MSG_MOVE_JUMP).empty());
    state.airborne = state.jumped = false;
    state.motionForward = false;
    s.updateMover(state);
    CHECK(s.moverRooted());
    CHECK((s.moverFlags() & mf::PendingRoot) == 0);

    // Somebody else's knockback is not ours to fly.
    f.deliver(op::SMSG_MOVE_KNOCK_BACK, knockBack(0xF130000000001234ull, 10, 1.0f, 0.0f, 5.0f, -5.0f));
    CHECK_FALSE(s.takeKnockBack());
}

TEST_CASE("knockback: MSG_MOVE_KNOCK_BACK is a MovementInfo and the knockback after it") {
    net::MovementInfo m;
    m.flags = mf::Forward | mf::PendingStop | mf::Falling;
    m.time = 1234;
    m.jump = net::MovementInfo::Jump{.zSpeed = -25.0f, .cosAngle = -0.9996f, .sinAngle = -0.0288f, .xySpeed = 50.0f};
    core::ByteWriter w;
    net::writePackedGuid(w, 0x3EC);
    net::writeMovementInfo(w, m);
    w.put(-0.9996f).put(-0.0288f).put(50.0f).put(-25.0f); // AzerothCore relays the ack's jump block
    const auto bytes = std::move(w).data();
    const auto move = net::parseMove(bytes, op::MSG_MOVE_KNOCK_BACK);
    REQUIRE(move);
    CHECK(move->guid == 0x3EC);
    CHECK(move->movement.flags == m.flags);
    REQUIRE(move->knockBack);
    CHECK(move->knockBack->cosAngle == -0.9996f);
    CHECK(move->knockBack->verticalSpeed == -25.0f);
    CHECK_FALSE(net::parseMove(bytes)); // the trailer is MSG_MOVE_KNOCK_BACK's alone
    CHECK_FALSE(net::parseMove(std::span(bytes).first(bytes.size() - 4), op::MSG_MOVE_KNOCK_BACK));
}
// NOLINTEND(readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
