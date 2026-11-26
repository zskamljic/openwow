#pragma once
// The per-session state of the unit our controls move and of our seat on a vehicle (T-0484;
// docs/re/vehicles.md). The client keeps the control bits, the camera's unit, the far-sight switch, the
// server-imposed movement state of the active mover (and of movers parked while we drive another), the
// vehicle ids and our passenger state in one place. Session's packet handlers drive it; this class has
// no knowledge of packets or of the object manager, so it can be tested without a connection.
//
// Threads: like Session, this belongs to the thread that calls Session::update().

#include "ow/net/movement.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ow::client {

class VehicleState {
public:
    // Our player's seat on a vehicle: the transport block a SMSG_MONSTER_MOVE_TRANSPORT put us on.
    struct Seat {
        std::uint64_t vehicle = 0;
        std::uint8_t seat = 0;
        net::Vec3 local; // in the vehicle's frame
        float facing = 0;
        std::uint32_t time = 0;
    };
    // The passenger-state transitions that fire the four vehicle events (FUN_00749FB0 0x00749FB0 and
    // FUN_00749650 0x00749650; docs/re/vehicles.md), queued as packets change the seat and drained per frame.
    enum class Transition : std::uint8_t { Entering, Entered, Exiting, Exited };
    struct TransitionView {
        Transition kind = Transition::Entering;
        std::uint64_t vehicle = 0;
        std::uint8_t seat = 0;
    };
    // The server-imposed movement state of a unit we controlled but are not moving now.
    struct ParkedMover {
        std::uint32_t flags = 0;
        std::uint16_t flags2 = 0;
        net::MoveSpeeds speeds = net::kDefaultMoveSpeeds;
    };
    // A transport spline on our player, before the seat's CMSG_MOVE_CHNG_TRANSPORT acks go out.
    struct Boarding {
        std::uint32_t splineId = 0;
        std::uint32_t startedAt = 0, endsAt = 0;
        Seat seat;
    };

    // The unit our controls move (the client's DAT_00CA1238): our player before its create block (camera 0),
    // else the active mover. The app's movement state and the packets carry this unit's GUID.
    [[nodiscard]] std::uint64_t moverGuid(std::uint64_t playerGuid) const {
        return m_cameraUnit == 0 ? playerGuid : m_activeMover;
    }
    [[nodiscard]] std::uint64_t activeMover() const { return m_activeMover; }
    void setActiveMover(std::uint64_t guid) { m_activeMover = guid; }
    [[nodiscard]] std::uint64_t cameraUnit() const { return m_cameraUnit; }
    void setCameraUnit(std::uint64_t guid) { m_cameraUnit = guid; }

    // Whether we control `guid` (SMSG_CLIENT_CONTROL_UPDATE; the unit's +0xA30 bit 10, 0x0071C930).
    [[nodiscard]] bool controls(std::uint64_t guid) const { return m_controlled.contains(guid); }
    void control(std::uint64_t guid, bool allow) {
        if (allow) {
            m_controlled.insert(guid);
        } else {
            m_controlled.erase(guid);
        }
    }
    // A control update for a unit the client does not know yet (0x00716060, DAT_00CA1248).
    [[nodiscard]] const std::optional<net::ClientControl>& pendingControl() const { return m_pendingControl; }
    void setPendingControl(net::ClientControl control) { m_pendingControl = control; }
    [[nodiscard]] std::optional<net::ClientControl> takePendingControl() {
        return std::exchange(m_pendingControl, std::nullopt);
    }

    // The Vehicle.dbc id a unit is (UPDATEFLAG_VEHICLE, SMSG_PLAYER_VEHICLE_DATA); 0 when none.
    [[nodiscard]] std::uint32_t vehicleIdOf(std::uint64_t guid) const;
    // 0 removes the id, as SMSG_PLAYER_VEHICLE_DATA's zero does (0x0074C7B0).
    void setVehicleId(std::uint64_t guid, std::uint32_t id) {
        if (id == 0) {
            m_vehicleIds.erase(guid);
        } else {
            m_vehicleIds[guid] = id;
        }
    }

    // The player's far-sight field value, and whether CMSG_FAR_SIGHT 1 has been sent for it. A change while a
    // transport spline is still seating us is held until its acks are on the wire (docs/re/vehicles.md).
    [[nodiscard]] std::uint64_t farSight() const { return m_farSight; }
    [[nodiscard]] bool farSightOn() const { return m_farSightOn; }
    void setFarSightOn(bool on) { m_farSightOn = on; }
    // Applies `farSight` now, or holds it; true when held. The caller sends the packets that switch the view.
    bool deferFarSight(std::uint64_t farSight) {
        if (m_boarding) {
            m_pendingFarSight = farSight;
            return true;
        }
        m_farSight = farSight;
        return false;
    }
    [[nodiscard]] std::optional<std::uint64_t> pendingFarSight() const { return m_pendingFarSight; }
    [[nodiscard]] std::optional<std::uint64_t> takePendingFarSight() {
        return std::exchange(m_pendingFarSight, std::nullopt);
    }

    [[nodiscard]] const std::optional<Seat>& seat() const { return m_seat; }
    void setSeat(Seat seat) { m_seat = seat; }
    void clearSeat() { m_seat.reset(); }
    [[nodiscard]] const std::optional<Boarding>& boarding() const { return m_boarding; }
    void setBoarding(Boarding boarding) { m_boarding = boarding; }
    [[nodiscard]] std::optional<Boarding> takeBoarding() { return std::exchange(m_boarding, std::nullopt); }
    void queueTransition(Transition kind, const Seat& seat) {
        m_transitions.push_back({.kind = kind, .vehicle = seat.vehicle, .seat = seat.seat});
    }
    [[nodiscard]] std::vector<TransitionView> takeTransitions() { return std::exchange(m_transitions, {}); }

    // What the server imposed on the active mover. Root, CanFly, WaterWalking and Hover (and PendingRoot while
    // landing from a knockback) ride along in every MovementInfo we send; flags2 carries a vehicle's NoJumping.
    [[nodiscard]] const net::MoveSpeeds& moverSpeeds() const { return m_moverSpeeds; }
    void setMoverSpeeds(net::MoveSpeeds speeds) { m_moverSpeeds = speeds; }
    [[nodiscard]] std::uint32_t moverFlags() const { return m_moverFlags; }
    void setMoverFlags(std::uint32_t flags) { m_moverFlags = flags; }
    [[nodiscard]] std::uint16_t moverFlags2() const { return m_moverFlags2; }
    void setMoverFlags2(std::uint16_t flags) { m_moverFlags2 = flags; }

    // The state of a controlled unit that is not the mover (our seated player while we drive a vehicle).
    [[nodiscard]] bool parked(std::uint64_t guid) const { return m_parkedMovers.contains(guid); }
    [[nodiscard]] const ParkedMover* parkedMover(std::uint64_t guid) const {
        const auto it = m_parkedMovers.find(guid);
        return it != m_parkedMovers.end() ? &it->second : nullptr;
    }
    void park(std::uint64_t guid, ParkedMover mover) { m_parkedMovers[guid] = mover; }
    // Restores the parked entry to the caller (which makes it the mover's state) and drops it.
    [[nodiscard]] std::optional<ParkedMover> takeParked(std::uint64_t guid);
    // The server's state for `guid`: the active mover's, else the parked entry (created with defaults if new).
    std::uint32_t& serverFlagsOf(std::uint64_t guid, std::uint64_t playerGuid);
    std::uint16_t& serverFlags2Of(std::uint64_t guid, std::uint64_t playerGuid);
    net::MoveSpeeds& speedsOf(std::uint64_t guid, std::uint64_t playerGuid);

    // A unit leaving the world takes its control bit, vehicle id and parked movement state with it
    // (0x0071C930, docs/re/vehicles.md). The active mover is left alone: applyControl owns that transition.
    void forget(std::uint64_t guid);
    // A map change drops every object's state and everything still pending from the old map. The mover's
    // own flags and speeds, the camera unit, the active mover and the far-sight switch survive until our
    // create block on the new map chooses them (the original's World_LoadPending behaviour).
    void reset();

private:
    std::unordered_set<std::uint64_t> m_controlled;
    std::optional<net::ClientControl> m_pendingControl;
    std::uint64_t m_activeMover = 0;
    std::uint64_t m_cameraUnit = 0;
    std::uint64_t m_farSight = 0;
    bool m_farSightOn = false;
    std::optional<std::uint64_t> m_pendingFarSight;
    std::unordered_map<std::uint64_t, std::uint32_t> m_vehicleIds;
    std::unordered_map<std::uint64_t, ParkedMover> m_parkedMovers;
    std::optional<Seat> m_seat;
    std::optional<Boarding> m_boarding;
    std::vector<TransitionView> m_transitions;
    net::MoveSpeeds m_moverSpeeds = net::kDefaultMoveSpeeds;
    std::uint32_t m_moverFlags = 0;
    std::uint16_t m_moverFlags2 = 0;
};

} // namespace ow::client
