// Vehicles for our own mover (T-0359; docs/re/vehicles.md): SMSG_CLIENT_CONTROL_UPDATE, the PLAYER_FARSIGHT callback
// that makes a vehicle the active mover (0x006E2880 -> SetActiveMover 0x00729010), our seat from
// SMSG_MONSTER_MOVE_TRANSPORT, forced moves for a unit that is not the mover, and VehicleExit's dismiss. The packets
// are the ones the original client exchanged with AzerothCore entering and leaving Stampy (2026-11-17), our player's
// GUID swapped for the fixture's.
#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/world/vehicle_seat.hpp"
#include "session_fixture.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <numbers>
#include <vector>

using namespace ow;
using test::SessionFixture;
namespace op = net::opcode;
namespace mf = net::movement_flag;

namespace {

constexpr std::uint64_t kVehicle = 0xF150006F34007622ULL; // Stampy in the capture
constexpr std::uint32_t kSeatFlags = 0x6200080B;          // VehicleSeat 1705, Stampy's driver seat

std::vector<std::uint8_t> clientControl(std::uint64_t guid, bool allow) {
    core::ByteWriter w;
    net::writePackedGuid(w, guid);
    w.put(static_cast<std::uint8_t>(allow ? 1 : 0));
    return std::move(w).data();
}

std::vector<std::uint8_t> forced(std::uint64_t guid, std::uint32_t counter) {
    core::ByteWriter w;
    net::writePackedGuid(w, guid);
    w.put(counter);
    return std::move(w).data();
}

std::uint64_t u64At(const std::vector<std::uint8_t>& bytes) {
    core::ByteReader r(bytes);
    return r.getOr<std::uint64_t>(0);
}

std::uint64_t packedGuidAt(const std::vector<std::uint8_t>& bytes) {
    core::ByteReader r(bytes);
    return net::readPackedGuid(r);
}

net::MovementInfo infoOf(const std::vector<std::uint8_t>& bytes) {
    core::ByteReader r(bytes);
    (void)net::readPackedGuid(r);
    return net::readMovementInfo(r);
}

test::Fields farSight(std::uint64_t guid) {
    return {
        {net::uf::PLAYER_FARSIGHT, static_cast<std::uint32_t>(guid)},
        {net::uf::PLAYER_FARSIGHT + 1, static_cast<std::uint32_t>(guid >> 32)},
    };
}

// The captured 1 ms transport spline (below), with a longer duration so a far-sight update can arrive
// while we are still boarding, as it does in the original's packet stream.
std::vector<std::uint8_t> boardingMove(std::uint32_t durationMs) {
    std::vector<std::uint8_t> move{
        0x03, 0xeb, 0x03, 0xdb, 0x22, 0x76, 0x34, 0x6f, 0x50, 0xf1, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xc6, 0xbb, 0x00, 0x04, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    move[37] = static_cast<std::uint8_t>(durationMs);
    move[38] = static_cast<std::uint8_t>(durationMs >> 8);
    move[39] = static_cast<std::uint8_t>(durationMs >> 16);
    move[40] = static_cast<std::uint8_t>(durationMs >> 24);
    return move;
}

// A normal SMSG_MONSTER_MOVE for our player (the server spline that takes us off a vehicle seat).
std::vector<std::uint8_t> playerSpline(std::uint32_t splineId) {
    core::ByteWriter w;
    net::writePackedGuid(w, SessionFixture::kSelf);
    w.put(std::uint8_t{0});
    w.put(0.0f).put(0.0f).put(0.0f);
    w.put(splineId);
    w.put(std::uint8_t{0}).put(std::uint32_t{0}).put(std::uint32_t{450}).put(std::uint32_t{1});
    w.put(10.0f).put(0.0f).put(0.0f);
    return std::move(w).data();
}

// In the vehicle as the original got there: control of the vehicle, then PLAYER_FARSIGHT naming it.
void enter(SessionFixture& f) {
    f.create(kVehicle, net::ObjectTypeId::Unit, {{net::uf::UNIT_FIELD_HEALTH, 100}});
    f.deliver(op::SMSG_CLIENT_CONTROL_UPDATE, clientControl(kVehicle, true));
    f.setValues(SessionFixture::kSelf, farSight(kVehicle));
}

} // namespace

TEST_CASE("vehicles: our player is the active mover from its create block") {
    SessionFixture f;
    CHECK(f.session().activeMover() == SessionFixture::kSelf);
    const auto sent = f.sent(op::CMSG_SET_ACTIVE_MOVER);
    REQUIRE(sent.size() == 1);
    CHECK(u64At(sent[0]) == SessionFixture::kSelf);
    CHECK(f.sent(op::CMSG_FAR_SIGHT).empty());
}

TEST_CASE("vehicles: control alone does not move us into the vehicle; the far sight does") {
    SessionFixture f;
    f.create(kVehicle, net::ObjectTypeId::Unit, {{net::uf::UNIT_FIELD_HEALTH, 100}});
    f.transport().clearSent();
    // orig 0x0072CCA0: the vehicle is neither the camera's unit nor the mover.
    f.deliver(op::SMSG_CLIENT_CONTROL_UPDATE, clientControl(kVehicle, true));
    CHECK(f.session().controls(kVehicle));
    CHECK(f.session().activeMover() == SessionFixture::kSelf);
    CHECK(f.sent(op::CMSG_SET_ACTIVE_MOVER).empty());
    f.setValues(SessionFixture::kSelf, farSight(kVehicle));
    CHECK(f.session().activeMover() == kVehicle);
    // The capture's order: CMSG_FAR_SIGHT 1, CMSG_MOVE_NOT_ACTIVE_MOVER for us, CMSG_SET_ACTIVE_MOVER (u64).
    const auto all = f.transport().sent();
    std::vector<std::uint32_t> order;
    order.reserve(all.size());
    for (const auto& s : all) {
        order.push_back(s.opcode);
    }
    CHECK(order ==
          std::vector<std::uint32_t>{op::CMSG_FAR_SIGHT, op::CMSG_MOVE_NOT_ACTIVE_MOVER, op::CMSG_SET_ACTIVE_MOVER});
    CHECK(all[0].payload == std::vector<std::uint8_t>{1});
    CHECK(packedGuidAt(all[1].payload) == SessionFixture::kSelf);
    CHECK(u64At(all[2].payload) == kVehicle);
}

TEST_CASE("vehicles: a control update before the unit waits for its creation") {
    SessionFixture f;
    f.deliver(op::SMSG_CLIENT_CONTROL_UPDATE, clientControl(kVehicle, true));
    CHECK_FALSE(f.session().controls(kVehicle));
    f.create(kVehicle, net::ObjectTypeId::Unit, {{net::uf::UNIT_FIELD_HEALTH, 100}});
    CHECK(f.session().controls(kVehicle));
}

// orig: CMovement_Jump @ 0x009883F0 (docs/re/vehicles.md): the flag2 the server set on the vehicle's create block
// becomes the mover's when the far sight switch makes it active, and refuses the jump key (T-0462).
TEST_CASE("vehicles: a vehicle's MovementFlags2 NoJumping 0x2 refuses the jump (T-0462)") {
    SessionFixture f;
    f.create(kVehicle, net::ObjectTypeId::Unit, {{net::uf::UNIT_FIELD_HEALTH, 100}}, 0, 0, mf::NoJumping2);
    CHECK_FALSE(f.session().moverNoJumping()); // still on foot
    f.deliver(op::SMSG_CLIENT_CONTROL_UPDATE, clientControl(kVehicle, true));
    f.setValues(SessionFixture::kSelf, farSight(kVehicle));
    REQUIRE(f.session().activeMover() == kVehicle);
    CHECK(f.session().moverFlags2() == mf::NoJumping2);
    CHECK(f.session().moverNoJumping());
}

TEST_CASE("vehicles: the root for our seated player leaves the vehicle we drive free") {
    SessionFixture f;
    enter(f);
    f.transport().clearSent();
    f.deliver(op::SMSG_FORCE_MOVE_ROOT, forced(SessionFixture::kSelf, 22));
    CHECK_FALSE(f.session().moverRooted()); // the vehicle's state
    const auto acks = f.sent(op::CMSG_FORCE_MOVE_ROOT_ACK);
    REQUIRE(acks.size() == 1);
    core::ByteReader r(acks[0]);
    CHECK(net::readPackedGuid(r) == SessionFixture::kSelf);
    CHECK(r.getOr<std::uint32_t>(0) == 22);
    CHECK((net::readMovementInfo(r).flags & mf::Root) != 0);
}

TEST_CASE("vehicles: the transport spline seats us; its end sends CMSG_MOVE_CHNG_TRANSPORT and the spline's done") {
    SessionFixture f;
    // SMSG_MONSTER_MOVE_TRANSPORT as captured: us, Stampy, seat 0, start (0, 0, 0), spline 0x00BBC680, facing angle 0,
    // flags 0x00800000 (TransportEnter), 1 ms, one point (0, 0, 0).
    const std::vector<std::uint8_t> move{
        0x03, 0xeb, 0x03, 0xdb, 0x22, 0x76, 0x34, 0x6f, 0x50, 0xf1, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xc6, 0xbb, 0x00, 0x04, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    f.deliver(op::SMSG_MONSTER_MOVE_TRANSPORT, move);
    CHECK(f.sent(op::CMSG_MOVE_SPLINE_DONE).empty());
    f.advance(std::chrono::milliseconds(1));
    f.session().update();
    const auto change = f.sent(op::CMSG_MOVE_CHNG_TRANSPORT);
    const auto done = f.sent(op::CMSG_MOVE_SPLINE_DONE);
    REQUIRE(change.size() == 1);
    REQUIRE(done.size() == 1);
    const auto info = infoOf(change[0]);
    CHECK((info.flags & mf::OnTransport) != 0);
    REQUIRE(info.transport);
    CHECK(info.transport->guid == kVehicle);
    CHECK(info.transport->seat == 0);
    REQUIRE(f.session().vehicleSeat());
    CHECK(f.session().vehicleSeat()->vehicle == kVehicle);
    CHECK_FALSE(f.session().onServerSpline()); // nothing for the app to follow
}

TEST_CASE("vehicles: the enter acks precede the far-sight switch, then fall to the vehicle (T-0521)") {
    // Original enter (captures/2026-11-23-170059.owpk, 95.231-95.239 s): CHNG_TRANSPORT, SPLINE_DONE,
    // FAR_SIGHT, NOT_ACTIVE_MOVER, SET_ACTIVE_MOVER, HEARTBEAT, FALL_LAND. The far-sight update reaches us
    // while the 1 ms spline is pending, so the switch must wait for the seat's two acks.
    SessionFixture f;
    f.create(kVehicle, net::ObjectTypeId::Unit, {{net::uf::UNIT_FIELD_HEALTH, 100}});
    f.deliver(op::SMSG_CLIENT_CONTROL_UPDATE, clientControl(kVehicle, true));
    f.deliver(op::SMSG_MONSTER_MOVE_TRANSPORT, boardingMove(200));
    f.setValues(SessionFixture::kSelf, farSight(kVehicle));
    CHECK(f.session().activeMover() == SessionFixture::kSelf); // still on foot until the seat acks go out
    f.transport().clearSent();
    f.advance(std::chrono::milliseconds(199));
    f.session().update();
    CHECK(f.sent(op::MSG_MOVE_FALL_LAND).empty());
    CHECK(f.session().activeMover() == SessionFixture::kSelf);
    f.advance(std::chrono::milliseconds(1));
    f.session().update();
    std::vector<std::uint32_t> order;
    for (const auto& s : f.transport().sent()) {
        order.push_back(s.opcode);
    }
    CHECK(order == std::vector<std::uint32_t>{op::CMSG_MOVE_CHNG_TRANSPORT, op::CMSG_MOVE_SPLINE_DONE,
                                              op::CMSG_FAR_SIGHT, op::CMSG_MOVE_NOT_ACTIVE_MOVER,
                                              op::CMSG_SET_ACTIVE_MOVER, op::MSG_MOVE_HEARTBEAT,
                                              op::MSG_MOVE_FALL_LAND});
    CHECK(f.session().activeMover() == kVehicle);
    const auto heartbeat = f.sent(op::MSG_MOVE_HEARTBEAT);
    const auto landing = f.sent(op::MSG_MOVE_FALL_LAND);
    REQUIRE(heartbeat.size() == 1);
    REQUIRE(landing.size() == 1);
    CHECK(packedGuidAt(heartbeat[0]) == kVehicle);
    CHECK(packedGuidAt(landing[0]) == kVehicle);
    // The captured sizes: a packed guid, MovementInfo with a jump block for the heartbeat, none for the landing,
    // and no seat transport block on either (the app's mover state still has ours at this instant).
    CHECK(heartbeat[0].size() == 53);
    CHECK(landing[0].size() == 37);
    CHECK(infoOf(heartbeat[0]).flags == mf::Falling);
    CHECK_FALSE(infoOf(heartbeat[0]).transport);
    CHECK(infoOf(landing[0]).flags == 0);
    CHECK_FALSE(infoOf(landing[0]).transport);
}

TEST_CASE("vehicles: the spline off a seat ends with SPLINE_DONE, not MSG_MOVE_STOP (T-0521)") {
    // Original exit (captures/2026-11-23-170059.owpk, 102.710 s): FAR_SIGHT, SET_ACTIVE_MOVER, SPLINE_DONE,
    // then the movement stream's FALL_LAND. The extra STOP is only for a normal server spline.
    SessionFixture f;
    enter(f);
    f.deliver(op::SMSG_MONSTER_MOVE_TRANSPORT, boardingMove(0));
    f.session().update();
    REQUIRE(f.session().vehicleSeat());
    f.setValues(SessionFixture::kSelf, farSight(0)); // the server's far-sight clear gives us back the mover
    REQUIRE(f.session().activeMover() == SessionFixture::kSelf);
    f.deliver(op::SMSG_MONSTER_MOVE, playerSpline(99));
    REQUIRE(f.session().onServerSpline());
    f.transport().clearSent();

    client::MoverState state;
    state.position = {.x = 10.0f, .y = 0.0f, .z = 0.0f};
    state.airborne = true;
    f.session().finishServerSpline(state);
    CHECK(f.sent(op::CMSG_MOVE_SPLINE_DONE).size() == 1);
    CHECK(f.sent(op::MSG_MOVE_STOP).empty());
    CHECK_FALSE(f.session().vehicleSeat());
}

TEST_CASE("vehicles: the seat transition queue keeps the captured enter and exit times") {
    SessionFixture f;
    // The 0 ms transport spline from the exit test above: the seat is taken on the next update.
    const std::vector<std::uint8_t> move{
        0x03, 0xeb, 0x03, 0xdb, 0x22, 0x76, 0x34, 0x6f, 0x50, 0xf1, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xc6, 0xbb, 0x00, 0x04, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    f.deliver(op::SMSG_MONSTER_MOVE_TRANSPORT, move);
    f.session().update();
    REQUIRE(f.session().vehicleSeat());

    // orig: the 0→1 and 1→3 passenger states signal ENTERING/ENTERED at the spline's start and end.
    auto transitions = f.session().takeVehicleTransitions();
    REQUIRE(transitions.size() == 2);
    using Transition = client::Session::VehicleTransition;
    CHECK(transitions[0].kind == Transition::Entering);
    CHECK(transitions[0].vehicle == kVehicle);
    CHECK(transitions[1].kind == Transition::Entered);
    CHECK(transitions[1].vehicle == kVehicle);
    CHECK(f.session().takeVehicleTransitions().empty());

    // With the vehicle created and our controls on it, VehicleExit asks the server and signals EXITING now;
    // EXITED waits for the seat clear.
    enter(f);
    f.setValues(SessionFixture::kSelf, farSight(0));
    CHECK(f.session().activeMover() == SessionFixture::kSelf);
    f.session().exitVehicle(kSeatFlags);
    transitions = f.session().takeVehicleTransitions();
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].kind == Transition::Exiting);
}

TEST_CASE("vehicles: VehicleExit while driving dismisses the vehicle; the server hands us back") {
    SessionFixture f;
    enter(f);
    const std::vector<std::uint8_t> move{
        0x03, 0xeb, 0x03, 0xdb, 0x22, 0x76, 0x34, 0x6f, 0x50, 0xf1, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xc6, 0xbb, 0x00, 0x04, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    f.deliver(op::SMSG_MONSTER_MOVE_TRANSPORT, move); // 0 ms: seated on the next update
    f.session().update();
    REQUIRE(f.session().vehicleSeat());
    // The vehicle's pet bar: SMSG_PET_SPELLS as captured (60 bytes).
    f.deliver(op::SMSG_PET_SPELLS,
              {
                  0x22, 0x76, 0x00, 0x34, 0x6f, 0x00, 0x50, 0xf1, 0x00, 0x00, 0x78, 0x00, 0x00, 0x00, 0x00,
                  0x00, 0x00, 0x08, 0x2c, 0xca, 0x00, 0x08, 0x27, 0xca, 0x00, 0x09, 0x28, 0xca, 0x00, 0x0a,
                  0x00, 0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x0d, 0x00, 0x00, 0x00,
                  0x0e, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
              });
    REQUIRE(f.session().pet());
    CHECK(f.session().pet()->pet == kVehicle);
    core::ByteWriter data;
    net::writePackedGuid(data, kVehicle);
    data.put(std::uint32_t{121});
    f.deliver(op::SMSG_PLAYER_VEHICLE_DATA, std::move(data).data());
    REQUIRE(f.session().vehicleIdOf(kVehicle) == 121);
    f.transport().clearSent();

    f.session().exitVehicle(kSeatFlags & ~0x02000000u); // a seat that may not be left: nothing
    CHECK(f.transport().sent().empty());
    f.session().exitVehicle(kSeatFlags);
    const auto dismiss = f.sent(op::CMSG_DISMISS_CONTROLLED_VEHICLE);
    REQUIRE(dismiss.size() == 1);
    CHECK(packedGuidAt(dismiss[0]) == kVehicle);
    CHECK(f.sent(op::CMSG_REQUEST_VEHICLE_EXIT).empty());

    // The server's answer, in the capture's order: control of the vehicle taken, ours given, then the far sight gone.
    f.transport().clearSent();
    f.deliver(op::SMSG_CLIENT_CONTROL_UPDATE, clientControl(kVehicle, false));
    CHECK(f.session().activeMover() == 0);
    f.deliver(op::SMSG_CLIENT_CONTROL_UPDATE, clientControl(SessionFixture::kSelf, true));
    CHECK(f.session().activeMover() == 0);
    CHECK(f.sent(op::CMSG_SET_ACTIVE_MOVER).empty());
    f.setValues(SessionFixture::kSelf, farSight(0));
    CHECK(f.session().activeMover() == SessionFixture::kSelf);
    CHECK(f.sent(op::CMSG_FAR_SIGHT) == std::vector<std::vector<std::uint8_t>>{{0}});
    const auto back = f.sent(op::CMSG_SET_ACTIVE_MOVER);
    REQUIRE(back.size() == 1);
    CHECK(u64At(back[0]) == SessionFixture::kSelf);
}

TEST_CASE("vehicles: as a passenger VehicleExit asks the server") {
    SessionFixture f;
    f.create(kVehicle, net::ObjectTypeId::Unit, {{net::uf::UNIT_FIELD_HEALTH, 100}});
    f.transport().clearSent();
    f.session().exitVehicle(kSeatFlags); // our player is the mover, not on the vehicle: the request
    CHECK(f.sent(op::CMSG_REQUEST_VEHICLE_EXIT).size() == 1);
}

TEST_CASE("vehicles: seat attachment ids use the client's 22-entry bone table") {
    using world::vehicleSeatAttachmentId;
    CHECK(vehicleSeatAttachmentId(0) == std::optional<std::uint32_t>{0x14});
    CHECK(vehicleSeatAttachmentId(1) == std::optional<std::uint32_t>{0x22});
    CHECK(vehicleSeatAttachmentId(10) == std::optional<std::uint32_t>{0x10});
    CHECK(vehicleSeatAttachmentId(20) == std::optional<std::uint32_t>{0x2E});
    CHECK(vehicleSeatAttachmentId(21) == std::optional<std::uint32_t>{0});
    CHECK(vehicleSeatAttachmentId(22) == std::nullopt);
    CHECK(vehicleSeatAttachmentId(0xFFFFFFFF) == std::nullopt);
}

TEST_CASE("vehicles: seat rotation applies pitch and roll then relative yaw") {
    world::VehicleSeatPose pose;
    pose.yaw = std::numbers::pi_v<float> / 2.0f;
    const glm::vec3 x = glm::vec3(world::vehicleSeatRotation(pose) * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    CHECK(x.x == doctest::Approx(0.0f).epsilon(1e-5f));
    CHECK(x.y == doctest::Approx(-1.0f).epsilon(1e-5f));
    CHECK(x.z == doctest::Approx(0.0f).epsilon(1e-5f));

    pose.yaw = 0.0f;
    pose.pitch = std::numbers::pi_v<float> / 2.0f;
    const glm::vec3 forward = glm::vec3(world::vehicleSeatRotation(pose) * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    CHECK(forward.z == doctest::Approx(-1.0f).epsilon(1e-5f));
}

TEST_CASE("vehicles: a passenger attachment aligns to the seat by its negated bind position") {
    world::VehicleSeatPose pose;
    pose.offset = glm::vec3(10.0f, 20.0f, 30.0f);
    CHECK(world::vehicleSeatOffset(pose, std::nullopt) == pose.offset);
    CHECK(world::vehicleSeatOffset(pose, glm::vec3(1.0f, 2.0f, 3.0f)) == glm::vec3(9.0f, 18.0f, 27.0f));
}

TEST_CASE("vehicles: seat flags decide which animation column a passenger plays") {
    const world::VehicleSeatAnimations animations{
        .enterStart = 10,
        .enterLoop = 11,
        .rideStart = 12,
        .rideLoop = 13,
        .rideUpperStart = 14,
        .rideUpperLoop = 15,
        .exitStart = 16,
        .exitLoop = 17,
        .exitEnd = 18,
    };
    using world::VehicleSeatPhase;
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Enter, 0, 0, animations) == std::nullopt);
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Enter, world::kSeatFlagLowerEnterAnim, 0, animations) == 10);
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Enter, world::kSeatFlagLowerEnterAnim,
                                      world::kPassengerFlagUseLoopAnim, animations) == 11);
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Ride, world::kSeatFlagLowerRideAnim, 0, animations) == 12);
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Ride, world::kSeatFlagLowerRideAnim,
                                      world::kPassengerFlagUseLoopAnim, animations) == 13);
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Exit, world::kSeatFlagExitOnVoluntaryExit, 0, animations) ==
          std::nullopt);
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Exit, world::kSeatFlagHasVehicleRideAnim, 0, animations) == 16);
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Exit,
                                      world::kSeatFlagHasVehicleRideAnim | world::kSeatFlagExitOnVoluntaryExit,
                                      world::kPassengerFlagUseLoopAnim, animations) == 17);
    CHECK(world::vehicleSeatUpperAnimation(world::kSeatFlagUpperRideAnim, 0, animations) == 14);
    CHECK(world::vehicleSeatUpperAnimation(world::kSeatFlagUpperRideAnim, world::kPassengerFlagUseUpperLoopAnim,
                                           animations) == 15);
    CHECK(world::vehicleSeatAnimation(VehicleSeatPhase::Ride, 0, 0, animations) == std::nullopt);
}

TEST_CASE("vehicles: other units keep the vehicle and seat from their movement") {
    object::Object passenger(0x1234, net::ObjectTypeId::Unit);
    net::MonsterMove move;
    move.transport = kVehicle;
    move.seat = 3;
    passenger.applyMonsterMove(move, 1000);
    REQUIRE(passenger.vehicleSeat().has_value());
    CHECK(passenger.vehicleSeat()->vehicle == kVehicle);
    CHECK(passenger.vehicleSeat()->seat == 3);

    const net::MovementInfo grounded;
    passenger.applyMovement(grounded, 2000);
    CHECK_FALSE(passenger.vehicleSeat().has_value());
}
