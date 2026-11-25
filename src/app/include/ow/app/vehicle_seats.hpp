#pragma once

// The Vehicle.dbc/VehicleSeat.dbc part of drawing a passenger (T-0461). Kept out of the renderer so
// it takes only the seat's already-read values; the addresses and column meanings are in
// docs/re/vehicles.md.

#include "ow/world/vehicle_seat.hpp"

#include <cstdint>
#include <optional>

namespace ow::db {
class Database;
}

namespace ow::app {

// What the app reads for one seat index of a vehicle id. The animation is the ride animation the
// client's passenger-record state uses while it sits in the seat (0x00747B20/0x007485B0).
struct VehicleSeatVisual {
    world::VehicleSeatPose pose;
    world::VehicleSeatAnimations animations;
    std::optional<std::uint16_t> rideAnimation;
    std::optional<std::uint16_t> rideUpperAnimation;
};

// The Vehicle.dbc flags of a vehicle id (a vehicle kit's row +0xC, flags +4); empty when the id or the table is
// unknown.
[[nodiscard]] std::optional<std::uint32_t> vehicleFlags(const db::Database& db, std::uint32_t vehicleId);

// Empty when Vehicle.dbc, VehicleSeat.dbc, the vehicle id, or the seat index is unknown.
[[nodiscard]] std::optional<VehicleSeatVisual> vehicleSeatVisual(const db::Database& db, std::uint32_t vehicleId,
                                                                 std::uint8_t seatIndex);

} // namespace ow::app
