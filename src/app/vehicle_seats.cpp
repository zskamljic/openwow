#include "ow/app/vehicle_seats.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

namespace ow::app {

std::optional<std::uint32_t> vehicleFlags(const db::Database& db, std::uint32_t vehicleId) {
    using namespace db::schema;
    if (vehicleId == 0) {
        return std::nullopt;
    }
    const auto vehicles = db.table<Vehicle>();
    if (!vehicles) {
        return std::nullopt;
    }
    const auto row = vehicles->get().find(vehicleId);
    if (!row) {
        return std::nullopt;
    }
    return row->getUInt32(Vehicle::kFlags);
}

std::optional<VehicleSeatVisual> vehicleSeatVisual(const db::Database& db, std::uint32_t vehicleId,
                                                   std::uint8_t seatIndex) {
    using namespace db::schema;
    if (vehicleId == 0 || seatIndex >= Vehicle::kSeats) {
        return std::nullopt;
    }
    const auto vehicles = db.table<Vehicle>();
    const auto seats = db.table<VehicleSeat>();
    if (!vehicles || !seats) {
        return std::nullopt;
    }
    const auto vehicle = vehicles->get().find(vehicleId);
    if (!vehicle) {
        return std::nullopt;
    }
    const auto seatId = vehicle->getUInt32(Vehicle::kSeatId + 4U * seatIndex);
    const auto row = seats->get().find(seatId);
    if (!row) {
        return std::nullopt;
    }

    VehicleSeatVisual out;
    out.pose.vehicleAttachmentId = row->getUInt32(VehicleSeat::kAttachmentId);
    const auto passengerAttachment = row->getUInt32(VehicleSeat::kPassengerAttachmentId);
    if (passengerAttachment != 0 && passengerAttachment != 0xFFFFFFFF) {
        out.pose.passengerAttachmentId = passengerAttachment;
    }
    out.pose.offset = {row->getFloat(VehicleSeat::kAttachmentOffsetX), row->getFloat(VehicleSeat::kAttachmentOffsetY),
                       row->getFloat(VehicleSeat::kAttachmentOffsetZ)};
    out.pose.yaw = row->getFloat(VehicleSeat::kPassengerYaw);
    out.pose.pitch = row->getFloat(VehicleSeat::kPassengerPitch);
    out.pose.roll = row->getFloat(VehicleSeat::kPassengerRoll);
    out.pose.flags = row->getUInt32(VehicleSeat::kFlags);

    out.animations.enterStart = row->getUInt32(VehicleSeat::kEnterAnimStart);
    out.animations.enterLoop = row->getUInt32(VehicleSeat::kEnterAnimLoop);
    out.animations.rideStart = row->getUInt32(VehicleSeat::kRideAnimStart);
    out.animations.rideLoop = row->getUInt32(VehicleSeat::kRideAnimLoop);
    out.animations.rideUpperStart = row->getUInt32(VehicleSeat::kRideUpperAnimStart);
    out.animations.rideUpperLoop = row->getUInt32(VehicleSeat::kRideUpperAnimLoop);
    out.animations.exitStart = row->getUInt32(VehicleSeat::kExitAnimStart);
    out.animations.exitLoop = row->getUInt32(VehicleSeat::kExitAnimLoop);
    out.animations.exitEnd = row->getUInt32(VehicleSeat::kExitAnimEnd);
    out.rideAnimation = world::vehicleSeatAnimation(world::VehicleSeatPhase::Ride, out.pose.flags, 0, out.animations);
    out.rideUpperAnimation = world::vehicleSeatUpperAnimation(out.pose.flags, 0, out.animations);
    return out;
}

} // namespace ow::app
