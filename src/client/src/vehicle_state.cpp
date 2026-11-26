/// @file vehicle_state.cpp
// The mover and vehicle state Session keeps between packets (T-0484; docs/re/vehicles.md). No packet
// decoding or sending here: Session's handlers in vehicle.cpp call these.
#include "ow/client/vehicle_state.hpp"

namespace ow::client {

std::uint32_t VehicleState::vehicleIdOf(std::uint64_t guid) const {
    const auto it = m_vehicleIds.find(guid);
    return it != m_vehicleIds.end() ? it->second : 0;
}

std::optional<VehicleState::ParkedMover> VehicleState::takeParked(std::uint64_t guid) {
    const auto it = m_parkedMovers.find(guid);
    if (it == m_parkedMovers.end()) {
        return std::nullopt;
    }
    const auto parked = it->second;
    m_parkedMovers.erase(it);
    return parked;
}

std::uint32_t& VehicleState::serverFlagsOf(std::uint64_t guid, std::uint64_t playerGuid) {
    return guid == moverGuid(playerGuid) ? m_moverFlags : m_parkedMovers[guid].flags;
}

std::uint16_t& VehicleState::serverFlags2Of(std::uint64_t guid, std::uint64_t playerGuid) {
    return guid == moverGuid(playerGuid) ? m_moverFlags2 : m_parkedMovers[guid].flags2;
}

net::MoveSpeeds& VehicleState::speedsOf(std::uint64_t guid, std::uint64_t playerGuid) {
    return guid == moverGuid(playerGuid) ? m_moverSpeeds : m_parkedMovers[guid].speeds;
}

void VehicleState::forget(std::uint64_t guid) {
    m_controlled.erase(guid);
    m_vehicleIds.erase(guid);
    m_parkedMovers.erase(guid);
}

void VehicleState::reset() {
    m_vehicleIds.clear();
    m_parkedMovers.clear();
    m_controlled.clear(); // a pending control update may name a guid we never created
    m_pendingControl.reset();
    m_pendingFarSight.reset();
    m_seat.reset();
    m_boarding.reset();
    m_transitions.clear();
}

} // namespace ow::client
