// Our own mover on a server spline (T-0061): what the original does at the end of a Charge
// (captures/2026-10-21-203621.owpk, Owshield charging a Young Wolf; docs/protocol/movement.md).
#include "session_fixture.hpp"

#include "ow/client/movement_sender.hpp"
#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_object.hpp"
#include "ow/world/player.hpp"

#include <doctest/doctest.h>

#include <bit>
#include <cstdint>
#include <vector>

using namespace ow;
namespace op = net::opcode;
namespace mf = net::movement_flag;

TEST_CASE("server spline: CMSG_MOVE_SPLINE_DONE is laid out as the original sends it") {
    net::MovementInfo m;
    m.flags = mf::Falling;
    m.time = 0x017AF1EC;
    m.position = {
        .x = std::bit_cast<float>(0xC60B6780u),
        .y = std::bit_cast<float>(0xC2ED80DDu),
        .z = std::bit_cast<float>(0x42A4789Du),
    };
    m.orientation = std::bit_cast<float>(0x40B3FBBAu);
    m.fallTime = 0;
    m.jump = net::MovementInfo::Jump{
        .zSpeed = 0.0f,
        .cosAngle = std::bit_cast<float>(0x3F4A70D8u),
        .sinAngle = std::bit_cast<float>(0xBF1CB240u),
        .xySpeed = 0.0f,
    };
    const std::vector<std::uint8_t> captured{
        0x03, 0xec, 0x03, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0xec, 0xf1, 0x7a, 0x01, 0x80, 0x67, 0x0b, 0xc6, 0xdd,
        0x80, 0xed, 0xc2, 0x9d, 0x78, 0xa4, 0x42, 0xba, 0xfb, 0xb3, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xd8, 0x70, 0x4a, 0x3f, 0x40, 0xb2, 0x1c, 0xbf, 0x00, 0x00, 0x00, 0x00, 0xb2, 0xc5, 0x18, 0x00,
    };
    CHECK(net::buildSplineDone(0x3EC, m, 0x18C5B2) == captured);
}

namespace {

// No keys held (a named value: readability-trailing-comma misreads a `{}` argument before a comma).
const world::PlayerInput kNoKeys{};

// A ground spline for `guid` from (0, 0, 0) to (10, 0, 0) in 450 ms, as SMSG_MONSTER_MOVE carries it.
std::vector<std::uint8_t> charge(std::uint64_t guid, std::uint32_t splineId) {
    core::ByteWriter w;
    net::writePackedGuid(w, guid);
    w.put(std::uint8_t{0});
    w.put(0.0f).put(0.0f).put(0.0f); // start
    w.put(splineId);
    w.put(std::uint8_t{0});    // type: normal
    w.put(std::uint32_t{0});   // flags
    w.put(std::uint32_t{450}); // duration
    w.put(std::uint32_t{1});   // one point: the destination
    w.put(10.0f).put(0.0f).put(0.0f);
    return std::move(w).data();
}

} // namespace

TEST_CASE("server spline: the session says nothing while the server moves us, then SPLINE_DONE and STOP") {
    test::SessionFixture f;
    auto& s = f.session();
    client::MoverState state;
    s.resetMover(state);
    f.deliver(op::SMSG_MONSTER_MOVE, charge(test::SessionFixture::kSelf, 7));
    f.deliver(op::SMSG_MONSTER_MOVE, charge(test::SessionFixture::kSelf, 8)); // the second replaces the first
    REQUIRE(s.onServerSpline());
    f.transport().clearSent();
    state.position = {.x = 5, .y = 0, .z = 0};
    state.orientation = 1.0f; // the facing turns along the path: no SET_FACING for it
    s.updateMover(state);
    CHECK(f.transport().sent().empty());

    state.position = {.x = 10, .y = 0, .z = 0};
    state.airborne = true; // the controller starts a fall at the end
    state.takeoffAngle = 1.0f;
    s.finishServerSpline(state);
    CHECK_FALSE(s.onServerSpline());
    const auto done = f.sent(op::CMSG_MOVE_SPLINE_DONE);
    REQUIRE(done.size() == 1);
    core::ByteReader r(done[0]);
    CHECK(net::readPackedGuid(r) == test::SessionFixture::kSelf);
    const auto info = net::readMovementInfo(r);
    CHECK(info.flags == mf::Falling);
    CHECK(info.fallTime == 0);
    CHECK(r.getOr<std::uint32_t>(0) == 8);
    CHECK(f.sent(op::MSG_MOVE_STOP).size() == 1);

    // The landing on the next frame is the movement stream's again.
    f.transport().clearSent();
    state.airborne = false;
    s.updateMover(state);
    CHECK(f.sent(op::MSG_MOVE_FALL_LAND).size() == 1);

    // Somebody else's spline is not ours.
    f.deliver(op::SMSG_MONSTER_MOVE, charge(0xF130000000001234ull, 9));
    CHECK_FALSE(s.onServerSpline());
}

TEST_CASE("server spline: the controller follows it, ignores the keys, and falls at the end") {
    world::PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    const auto ground = [](const glm::dvec3& origin, const glm::vec3&, const glm::vec3&,
                           std::vector<world::CollisionTriangle>& out) {
        const glm::vec3 o(origin);
        for (const auto& [a, b, c] : {
                 std::array{glm::vec3(-50, -50, 0), glm::vec3(50, -50, 0), glm::vec3(50, 50, 0)},
                 std::array{glm::vec3(-50, -50, 0), glm::vec3(50, 50, 0), glm::vec3(-50, 50, 0)},
             }) {
            if (auto t = world::CollisionTriangle::make(a - o, b - o, c - o)) {
                out.push_back(*t);
            }
        }
        return true;
    };
    world::PlayerInput keys;
    keys.forward = true;
    pc.followServerPath({5.0, 0.0, 0.0}, 0.5f);
    pc.update(1.0f / 60.0f, keys, ground);
    CHECK(pc.position().x == doctest::Approx(5.0));
    CHECK_FALSE(pc.moveState().forward);
    CHECK(pc.onServerPath());

    pc.followServerPath({10.0, 0.0, 0.0}, 0.5f);
    pc.endServerPath();
    CHECK_FALSE(pc.onServerPath());
    CHECK(pc.moveState().airborne);
    CHECK_FALSE(pc.moveState().jumped);
    CHECK(pc.moveState().takeoffAngle == doctest::Approx(0.5f));
    pc.update(1.0f / 60.0f, kNoKeys, ground);
    CHECK_FALSE(pc.airborne()); // the ground is right there
    CHECK(pc.position().x == doctest::Approx(10.0));
}
