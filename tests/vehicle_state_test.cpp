/// @file vehicle_state_test.cpp
// The mover/vehicle state extracted from Session (T-0484): the per-unit state a destroy or a map change drops,
// the parked mover's flags/speeds that a switch back restores, and the far-sight change held while boarding.
#include "ow/client/vehicle_state.hpp"

#include <doctest/doctest.h>

#include <cstdint>

using ow::client::VehicleState;

namespace {

constexpr std::uint64_t kPlayer = 0x0100000000000001ULL;
constexpr std::uint64_t kVehicle = 0x0200000000000002ULL;
constexpr std::uint64_t kOther = 0x0300000000000003ULL;

VehicleState::Seat seat(std::uint64_t vehicle, std::uint8_t index) {
    VehicleState::Seat out;
    out.vehicle = vehicle;
    out.seat = index;
    return out;
}

} // namespace

TEST_CASE("vehicle state: forget drops only what lives on the unit") {
    VehicleState state;
    state.control(kPlayer, true);
    state.control(kOther, true);
    state.setVehicleId(kPlayer, 1705);
    state.setVehicleId(kOther, 1706);
    state.park(kPlayer, VehicleState::ParkedMover{.flags = 0x100});
    state.park(kOther, VehicleState::ParkedMover{.flags = 0x200});
    state.setActiveMover(kPlayer);
    state.setCameraUnit(kPlayer);
    state.setSeat(seat(kPlayer, 3));
    state.queueTransition(VehicleState::Transition::Entering, *state.seat());

    state.forget(kPlayer);

    CHECK_FALSE(state.controls(kPlayer));
    CHECK(state.controls(kOther));
    CHECK(state.vehicleIdOf(kPlayer) == 0);
    CHECK(state.vehicleIdOf(kOther) == 1706);
    CHECK_FALSE(state.parked(kPlayer));
    REQUIRE(state.parkedMover(kOther) != nullptr);
    CHECK(state.parkedMover(kOther)->flags == 0x200);
    // The mover, camera, seat and queued events are not per-unit state: applyControl owns those transitions.
    CHECK(state.activeMover() == kPlayer);
    CHECK(state.cameraUnit() == kPlayer);
    REQUIRE(state.seat().has_value());
    CHECK(state.seat()->vehicle == kPlayer);
    CHECK(state.takeTransitions().size() == 1);

    state.setVehicleId(kOther, 0); // SMSG_PLAYER_VEHICLE_DATA's "no vehicle kit"
    CHECK(state.vehicleIdOf(kOther) == 0);
}

TEST_CASE("vehicle state: a map change keeps the mover's own movement state") {
    VehicleState state;
    state.control(kPlayer, true);
    state.setVehicleId(kVehicle, 1705);
    state.park(kPlayer, VehicleState::ParkedMover{.flags = 0x100});
    state.setPendingControl(ow::net::ClientControl{.guid = kOther, .allow = true});
    state.setBoarding(VehicleState::Boarding{.splineId = 7, .endsAt = 100, .seat = seat(kVehicle, 1)});
    CHECK(state.deferFarSight(kVehicle)); // held while the seat's acks are still to go
    state.setSeat(seat(kVehicle, 1));
    state.queueTransition(VehicleState::Transition::Entered, *state.seat());
    state.setActiveMover(kVehicle);
    state.setCameraUnit(kVehicle);
    state.setFarSightOn(true);
    state.setMoverFlags(0x400);
    state.setMoverFlags2(0x2);
    state.setMoverSpeeds(ow::net::MoveSpeeds{.walk = 3.0f, .run = 9.0f});

    state.reset();

    CHECK_FALSE(state.controls(kPlayer));
    CHECK(state.vehicleIdOf(kVehicle) == 0);
    CHECK_FALSE(state.parked(kPlayer));
    CHECK_FALSE(state.pendingControl().has_value());
    CHECK_FALSE(state.pendingFarSight().has_value());
    CHECK_FALSE(state.boarding().has_value());
    CHECK_FALSE(state.seat().has_value());
    CHECK(state.takeTransitions().empty());
    // The next create block chooses these again; dropping them here would change the old map's mover behaviour.
    CHECK(state.activeMover() == kVehicle);
    CHECK(state.cameraUnit() == kVehicle);
    CHECK(state.farSightOn());
    CHECK(state.moverFlags() == 0x400);
    CHECK(state.moverFlags2() == 0x2);
    CHECK(state.moverSpeeds().run == doctest::Approx(9.0f));
}

TEST_CASE("vehicle state: parked movers keep the flags and speeds we restore") {
    VehicleState state;
    state.setCameraUnit(kPlayer); // our player is the mover until a create block names another camera unit
    state.setActiveMover(kPlayer);
    CHECK(state.moverGuid(kPlayer) == kPlayer);
    state.setMoverFlags(0x100);
    state.setMoverFlags2(0x4000);
    state.setMoverSpeeds(ow::net::MoveSpeeds{.walk = 2.5f, .run = 7.0f});

    state.park(kPlayer,
               VehicleState::ParkedMover{.flags = 0x4, .flags2 = 0x2, .speeds = ow::net::MoveSpeeds{.run = 4.0f}});
    state.setActiveMover(kVehicle);
    CHECK(state.moverGuid(kPlayer) == kVehicle);

    CHECK(state.serverFlagsOf(kPlayer, kPlayer) == 0x4);
    CHECK(state.serverFlags2Of(kPlayer, kPlayer) == 0x2);
    CHECK(state.speedsOf(kPlayer, kPlayer).run == doctest::Approx(4.0f));
    CHECK(state.serverFlagsOf(kVehicle, kPlayer) == 0x100);
    CHECK(state.serverFlags2Of(kVehicle, kPlayer) == 0x4000);
    CHECK(state.speedsOf(kVehicle, kPlayer).run == doctest::Approx(7.0f));

    const auto parked = state.takeParked(kPlayer); // switching back to our player
    REQUIRE(parked.has_value());
    CHECK(parked->flags == 0x4);
    CHECK_FALSE(state.parked(kPlayer));
    CHECK_FALSE(state.takeParked(kPlayer).has_value());

    // A forced speed update for an unknown unit creates its parked entry, with the client's default speeds.
    state.speedsOf(kOther, kPlayer).run = 5.0f;
    REQUIRE(state.parkedMover(kOther) != nullptr);
    CHECK(state.parkedMover(kOther)->speeds.walk == doctest::Approx(2.5f));
    CHECK(state.speedsOf(kOther, kPlayer).run == doctest::Approx(5.0f));
}

TEST_CASE("vehicle state: far sight waits for the boarding acks") {
    VehicleState state;
    CHECK_FALSE(state.deferFarSight(kVehicle));
    CHECK(state.farSight() == kVehicle);
    state.setFarSightOn(true);

    state.setBoarding(VehicleState::Boarding{.splineId = 7, .endsAt = 100, .seat = seat(kVehicle, 1)});
    CHECK(state.deferFarSight(kOther));
    CHECK(state.farSight() == kVehicle);
    const auto pending = state.takePendingFarSight();
    REQUIRE(pending.has_value());
    CHECK(*pending == kOther);
    CHECK_FALSE(state.takePendingFarSight().has_value());
    CHECK(state.farSightOn());

    CHECK(state.deferFarSight(kOther));  // still boarding
    CHECK(state.farSight() == kVehicle); // the later value is held, not applied
    CHECK(state.takeBoarding().has_value());
    const auto after = state.takePendingFarSight();
    REQUIRE(after.has_value());
    CHECK(*after == kOther);
    CHECK_FALSE(state.deferFarSight(kPlayer)); // no boarding now: apply it at once
    CHECK(state.farSight() == kPlayer);
    CHECK(state.farSight() == kPlayer);
}

TEST_CASE("vehicle state: passenger transitions are drained in order") {
    VehicleState state;
    const auto passenger = seat(kVehicle, 2);
    state.queueTransition(VehicleState::Transition::Entering, passenger);
    state.queueTransition(VehicleState::Transition::Entered, passenger);
    state.queueTransition(VehicleState::Transition::Exiting, passenger);
    state.queueTransition(VehicleState::Transition::Exited, passenger);

    const auto transitions = state.takeTransitions();
    REQUIRE(transitions.size() == 4);
    CHECK(transitions[0].kind == VehicleState::Transition::Entering);
    CHECK(transitions[1].kind == VehicleState::Transition::Entered);
    CHECK(transitions[2].kind == VehicleState::Transition::Exiting);
    CHECK(transitions[3].kind == VehicleState::Transition::Exited);
    for (const auto& transition : transitions) {
        CHECK(transition.vehicle == kVehicle);
        CHECK(transition.seat == 2);
    }
    CHECK(state.takeTransitions().empty());
}
