// Our mover riding a transport (T-0358): boarding by the ground's owner, being carried, leaving, and the packets'
// transport block (docs/re/transports.md "Riding them").

#include "ow/app/passenger.hpp"
#include "ow/client/movement_sender.hpp"
#include "ow/net/movement.hpp"

#include <doctest/doctest.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

using namespace ow;
using app::Passenger;
using world::CollisionTriangle;
using world::PlayerController;
using world::PlayerInput;

namespace {

constexpr std::uint32_t kDeckOwner = 7;
constexpr std::uint64_t kShip = 0x1FC0000000000042ULL;
constexpr float kPi = std::numbers::pi_v<float>;

// A dock (the static world, owner 0) at x < 0 and a ship's deck (kDeckOwner) at x >= 0, both at z 0, the deck
// moving with the ship's frame. The deck is a square of +-10 yards in the ship's frame.
struct Harbour final : Passenger::Transports {
    Passenger::Frame ship{.position = {0.0, 0.0, 0.0}, .rotation = {1.0f, 0.0f, 0.0f, 0.0f}, .time = 1000};
    bool shipShown = true;
    bool dock = true;
    // The ship's MCVP volume: inside up to this height above the deck.
    float volumeTop = 3.0f;

    [[nodiscard]] std::uint64_t guidOf(std::uint32_t owner) const override { return owner == kDeckOwner ? kShip : 0; }
    [[nodiscard]] std::optional<Passenger::Frame> frameOf(std::uint64_t guid) const override {
        return guid == kShip && shipShown ? std::optional(ship) : std::nullopt;
    }
    [[nodiscard]] std::optional<bool> inside(std::uint64_t guid, const glm::vec3& local) const override {
        if (guid != kShip || !shipShown) {
            return std::nullopt;
        }
        return std::abs(local.x) <= 10.0f && std::abs(local.y) <= 10.0f && local.z >= -1.0f && local.z <= volumeTop;
    }

    static void quad(std::vector<CollisionTriangle>& out, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d,
                     std::uint32_t owner) {
        for (auto t : {CollisionTriangle::make(a, b, c), CollisionTriangle::make(a, c, d)}) {
            if (t) {
                t->owner = owner;
                out.push_back(*t);
            }
        }
    }
    [[nodiscard]] PlayerController::CollisionFn collide() const {
        return
            [this](const glm::dvec3& origin, const glm::vec3&, const glm::vec3&, std::vector<CollisionTriangle>& out) {
                const auto at = [&](const glm::dvec3& p) { return glm::vec3(p - origin); };
                if (dock) {
                    quad(out, at({-60, -60, 0}), at({-10, -60, 0}), at({-10, 60, 0}), at({-60, 60, 0}), 0);
                }
                if (shipShown) {
                    const auto deck = [&](float x, float y) { return at(Passenger::toWorld(ship, {x, y, 0.0f})); };
                    quad(out, deck(-10, -10), deck(10, -10), deck(10, 10), deck(-10, 10), kDeckOwner);
                }
                return true;
            };
    }
};

// One frame as the app runs it: the move against the transports where they are, boarding or leaving, then the
// transports move (`sail`, ObjectPresenter::sync) and carry us.
template <typename Sail = void (*)(Harbour&)>
void frame(
    PlayerController& pc, Passenger& passenger, Harbour& harbour, const PlayerInput& in, Sail sail = [](Harbour&) {}) {
    pc.update(1.0f / 60.0f, in, harbour.collide());
    passenger.afterMove(pc, harbour);
    sail(harbour);
    passenger.carry(pc, harbour);
}

} // namespace

TEST_CASE("passenger: frames") {
    const Passenger::Frame f{
        .position = {100.0, 200.0, 5.0},
        .rotation = glm::angleAxis(kPi / 2.0f, glm::vec3(0.0f, 0.0f, 1.0f)),
        .time = 0,
    };
    const auto world = Passenger::toWorld(f, {1.0f, 2.0f, 3.0f});
    CHECK(world.x == doctest::Approx(98.0));
    CHECK(world.y == doctest::Approx(201.0));
    CHECK(world.z == doctest::Approx(8.0));
    const auto back = Passenger::toLocal(f, world);
    CHECK(back.x == doctest::Approx(1.0f));
    CHECK(back.y == doctest::Approx(2.0f));
    CHECK(back.z == doctest::Approx(3.0f));
    CHECK(Passenger::facingToWorld(f, 0.25f) == doctest::Approx(kPi / 2.0f + 0.25f));
    CHECK(Passenger::facingToWorld(f, 2.0f * kPi - 0.1f) == doctest::Approx(kPi / 2.0f - 0.1f)); // into [0, 2pi)
    CHECK(Passenger::facingToLocal(f, 0.0f) == doctest::Approx(1.5f * kPi));
}

TEST_CASE("passenger: walking onto the deck boards, the ship carries us, walking off leaves") {
    Harbour harbour;
    PlayerController pc({-12.0, 0.0, 0.0}, 0.0f); // on the dock, facing +x (the ship)
    Passenger passenger;
    PlayerInput in;
    frame(pc, passenger, harbour, in);
    CHECK(passenger.transport() == 0);
    CHECK_FALSE(passenger.transportInfo());

    in.forward = true;
    for (int i = 0; i < 30 && passenger.transport() == 0; ++i) {
        frame(pc, passenger, harbour, in);
    }
    REQUIRE(passenger.transport() == kShip);
    CHECK(pc.transportContact().ground == kDeckOwner);
    in.forward = false;
    frame(pc, passenger, harbour, in);
    const auto local = passenger.local();
    const float facing = passenger.localFacing();

    // The ship sails 5 yards along y and turns a quarter: we go with it, our facing turned as much.
    frame(pc, passenger, harbour, in, [](Harbour& h) {
        h.ship.position = {0.0, 5.0, 0.0};
        h.ship.rotation = glm::angleAxis(kPi / 2.0f, glm::vec3(0.0f, 0.0f, 1.0f));
        h.ship.time = 1016;
        h.dock = false; // out at sea
    });
    CHECK(passenger.transport() == kShip);
    CHECK(passenger.local().x == doctest::Approx(local.x).epsilon(1e-4));
    CHECK(passenger.local().y == doctest::Approx(local.y).epsilon(1e-4));
    const auto expected = Passenger::toWorld(harbour.ship, local);
    CHECK(pc.position().x == doctest::Approx(expected.x).epsilon(1e-4));
    CHECK(pc.position().y == doctest::Approx(expected.y).epsilon(1e-4));
    CHECK(std::remainder(pc.orientation() - (facing + kPi / 2.0f), 2.0f * kPi) == doctest::Approx(0.0f).epsilon(1e-4));

    const auto info = passenger.transportInfo();
    REQUIRE(info);
    CHECK(info->guid == kShip);
    CHECK(info->offset.x == doctest::Approx(local.x).epsilon(1e-4));
    CHECK(info->orientation == doctest::Approx(facing).epsilon(1e-4));
    CHECK(info->time == 1016);
    CHECK(info->seat == 0xFF);
    CHECK_FALSE(info->time2);

    // Back in harbour where it was; walk back onto the dock: its ground (owner 0) leaves the ship.
    frame(pc, passenger, harbour, in, [](Harbour& h) {
        h.ship = {.position = {0.0, 0.0, 0.0}, .rotation = {1.0f, 0.0f, 0.0f, 0.0f}, .time = 2000};
        h.dock = true;
    });
    REQUIRE(passenger.transport() == kShip);
    pc.faceToward(kPi);
    frame(pc, passenger, harbour, in);
    in.forward = true;
    for (int i = 0; i < 300 && passenger.transport() != 0; ++i) {
        frame(pc, passenger, harbour, in);
    }
    CHECK(passenger.transport() == 0);
    CHECK(pc.position().x < -10.0);

    // A teleport drops the transport too.
    in.forward = false;
    pc.teleport({0.0, 0.0, 0.0}, 0.0f);
    frame(pc, passenger, harbour, in);
    REQUIRE(passenger.transport() == kShip);
    pc.teleport({-30.0, 0.0, 0.0}, 0.0f);
    frame(pc, passenger, harbour, in);
    CHECK(passenger.transport() == 0);
}

TEST_CASE("passenger: a jump on the deck stays aboard inside the ship's volume, a fall outside it leaves") {
    Harbour harbour;
    harbour.dock = false;
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    Passenger passenger;
    PlayerInput in;
    frame(pc, passenger, harbour, in);
    REQUIRE(passenger.transport() == kShip);

    in.jump = true;
    frame(pc, passenger, harbour, in);
    in.jump = false;
    CHECK(pc.airborne());
    CHECK(pc.transportContact().airStep);
    CHECK(passenger.transport() == kShip); // inside the volume: refused
    for (int i = 0; i < 120 && pc.airborne(); ++i) {
        frame(pc, passenger, harbour, in);
        CHECK(passenger.transport() == kShip);
    }
    CHECK_FALSE(pc.airborne());

    // A volume too low to hold a jump: the first air step leaves the ship.
    harbour.volumeTop = 0.01f;
    in.jump = true;
    frame(pc, passenger, harbour, in);
    in.jump = false;
    frame(pc, passenger, harbour, in);
    CHECK(passenger.transport() == 0);
}

TEST_CASE("passenger: a transport no longer shown is left where we are") {
    Harbour harbour;
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f);
    Passenger passenger;
    frame(pc, passenger, harbour, PlayerInput{});
    REQUIRE(passenger.transport() == kShip);
    const auto at = pc.position();
    harbour.shipShown = false;
    passenger.carry(pc, harbour);
    CHECK(passenger.transport() == 0);
    CHECK(pc.position() == at);
}

TEST_CASE("passenger: the create block boards us at the server's local position after a map change") {
    Harbour harbour;
    harbour.dock = false;
    harbour.ship.position = {500.0, -100.0, 10.0};
    harbour.ship.rotation = glm::angleAxis(kPi / 2.0f, glm::vec3(0.0f, 0.0f, 1.0f));
    harbour.ship.time = 42000;
    const glm::vec3 local = glm::vec3(-2.0f, 3.0f, 8.5f);
    const net::TransportInfo fromServer{
        .guid = kShip,
        .offset = {.x = local.x, .y = local.y, .z = local.z},
        .orientation = 0.75f,
        .time = 41000,
        .seat = 0xFF,
        .time2 = 40500,
    };
    PlayerController pc({0.0, 0.0, 0.0}, 0.0f); // the world position SMSG_NEW_WORLD put us at
    Passenger passenger;
    harbour.shipShown = false; // the create block arrives before the new map's transport
    CHECK_FALSE(passenger.boardFromServer(fromServer, pc, harbour));
    CHECK(passenger.transport() == 0);
    CHECK(pc.position() == glm::dvec3(0.0, 0.0, 0.0));

    harbour.shipShown = true;
    REQUIRE(passenger.boardFromServer(fromServer, pc, harbour));
    const auto expected = Passenger::toWorld(harbour.ship, local);
    CHECK(pc.position().x == doctest::Approx(expected.x).epsilon(1e-4));
    CHECK(pc.position().y == doctest::Approx(expected.y).epsilon(1e-4));
    CHECK(pc.position().z == doctest::Approx(expected.z).epsilon(1e-4));
    CHECK(pc.orientation() ==
          doctest::Approx(Passenger::facingToWorld(harbour.ship, fromServer.orientation)).epsilon(1e-4));

    const auto info = passenger.transportInfo();
    REQUIRE(info);
    CHECK(info->guid == kShip);
    CHECK(info->offset.x == doctest::Approx(-2.0f));
    CHECK(info->offset.y == doctest::Approx(3.0f));
    CHECK(info->offset.z == doctest::Approx(8.5f));
    CHECK(info->orientation == doctest::Approx(0.75f));
    CHECK(info->time == 42000); // the transport's own time, as the place handler sets it
    CHECK(info->seat == 0xFF);
    REQUIRE(info->time2);
    CHECK(*info->time2 == 40500);
    passenger.sent();
    CHECK_FALSE(passenger.transportInfo()->time2);

    // The ship sails on: we stay at the same local point, which is now a different world position.
    harbour.ship.position += glm::dvec3(0.0, 5.0, 0.0);
    harbour.ship.time = 42016;
    passenger.carry(pc, harbour);
    CHECK(passenger.transport() == kShip);
    CHECK(pc.position().y == doctest::Approx(expected.y + 5.0).epsilon(1e-4));
    CHECK(passenger.transportInfo()->time == 42016);
}

TEST_CASE("movement sender: the transport block and OnTransport; facing judged on the transport") {
    using client::MovementSender;
    using client::MoverState;
    MovementSender sender;
    std::vector<MovementSender::Packet> out;
    MoverState s;
    s.position = {.x = 10, .y = 20, .z = 30};
    s.orientation = 1.0f;
    s.transport = net::TransportInfo{
        .guid = kShip,
        .offset = {.x = 1, .y = 2, .z = 3},
        .orientation = 0.5f,
        .time = 1234,
        .seat = 0xFF,
        .time2 = std::nullopt,
    };
    sender.update(s, 1000, out);
    // The ship turns under us: the world facing changes, the one on the ship does not, so no MSG_MOVE_SET_FACING.
    s.orientation = 2.0f;
    sender.update(s, 1200, out);
    CHECK(out.empty());

    s.forward = true;
    sender.update(s, 1300, out);
    REQUIRE(out.size() == 1);
    const auto& m = out[0].movement;
    CHECK((m.flags & net::movement_flag::OnTransport) != 0);
    REQUIRE(m.transport);
    CHECK(m.transport->guid == kShip);
    CHECK(m.transport->time == 1234);
    CHECK(m.position.x == doctest::Approx(10.0f)); // the world position up front
    CHECK(m.orientation == doctest::Approx(2.0f));
    CHECK(m.flags2 == 0);

    // Written and read back: the 21-byte block after the facing.
    const auto bytes = net::buildMovePacket(0x42, m);
    const auto parsed = net::parseMove(bytes);
    REQUIRE(parsed);
    REQUIRE(parsed->movement.transport);
    CHECK(parsed->movement.transport->offset.y == doctest::Approx(2.0f));
    CHECK(parsed->movement.transport->orientation == doctest::Approx(0.5f));
    CHECK(parsed->movement.transport->seat == 0xFF);

    s.transport->time2 = 1200;
    CHECK((MovementSender::movementInfo(s, 1400).flags2 & net::movement_flag::InterpolatedMovement2) != 0);
}
