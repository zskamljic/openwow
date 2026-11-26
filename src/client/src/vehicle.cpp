/// @file vehicle.cpp
// Vehicles and the active mover: SMSG_CLIENT_CONTROL_UPDATE, the PLAYER_FARSIGHT callback, SetActiveMover, our seat
// on a vehicle and leaving it (docs/re/vehicles.md).
#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"

#include <cmath>

namespace ow::client {

namespace opcode = net::opcode;

void Session::addVehicleHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    handlers.emplace(SMSG_CLIENT_CONTROL_UPDATE, &Session::onClientControlUpdate);
    handlers.emplace(SMSG_PLAYER_VEHICLE_DATA, &Session::onPlayerVehicleData);
    handlers.emplace(SMSG_ON_CANCEL_EXPECTED_RIDE_VEHICLE_AURA, &Session::onExpectedRideVehicleAura);
}

void Session::onClientControlUpdate(const net::WorldPacket& p, std::uint32_t) {
    const auto control = net::parseClientControlUpdate(p.payload);
    if (!control) {
        parseError(p, "client control update", control.error());
        return;
    }
    log::debug("session: control of {:#x} {}", control->guid, control->allow ? "given" : "taken");
    if (m_objects.find(control->guid) == nullptr) {
        // orig 0x00716060: kept for the unit's creation (0x007402B0). A later one replaces it unless it would take
        // away a control of another unit still pending.
        const auto& pending = m_vehicleState.pendingControl();
        if (!pending || pending->guid == control->guid || !pending->allow || control->allow) {
            m_vehicleState.setPendingControl(*control);
        }
        return;
    }
    applyControl(control->guid, control->allow);
}

void Session::onPlayerVehicleData(const net::WorldPacket& p, std::uint32_t) {
    const auto data = net::parsePlayerVehicleData(p.payload);
    if (!data) {
        parseError(p, "player vehicle data", data.error());
        return;
    }
    // orig 0x00716DB0: only for a unit the client knows; 0 removes its vehicle kit (0x0074C7B0), else one is made
    // (0x0074C750). The kit's seats and passengers are not kept here yet.
    if (m_objects.find(data->guid) == nullptr) {
        return;
    }
    m_vehicleState.setVehicleId(data->guid, data->vehicleId);
}

void Session::onExpectedRideVehicleAura(const net::WorldPacket& p, std::uint32_t) {
    // orig 0x00800510 cancels a pending "expected ride vehicle" aura cast on the client's side; openwow does not
    // predict that aura, so there is nothing to cancel. The packet is empty.
    if (!p.payload.empty()) {
        parseError(p, "expected ride vehicle aura", "not empty");
        return;
    }
    log::debug("session: ride vehicle aura expected no more");
}

void Session::applyControl(std::uint64_t guid, bool allow) {
    // orig 0x0071C930: the unit's control bit (+0xA30 bit 10). Losing it also applies a pending root
    // (CMovement_ApplyPendingRoot) - our movers keep PendingRoot until they land (updateMover).
    m_vehicleState.control(guid, allow);
    // orig 0x0072CCA0: the unit the camera follows becomes the mover when we control it; the mover losing control
    // hands it to the camera's unit when we control that, else to no one.
    const auto camera = m_vehicleState.cameraUnit();
    if (guid == camera) {
        if (allow) {
            setActiveMover(guid);
            return;
        }
        if (guid != m_vehicleState.activeMover()) {
            return;
        }
    } else {
        if (guid != m_vehicleState.activeMover() || allow) {
            return;
        }
        const auto* unit = m_objects.find(camera);
        if (unit != nullptr && object::isUnit(*unit) && m_vehicleState.controls(camera)) {
            setActiveMover(camera);
            return;
        }
    }
    setActiveMover(0);
}

void Session::setActiveMover(std::uint64_t guid) {
    if (guid == m_vehicleState.activeMover()) {
        return;
    }
    const auto now = this->now();
    const auto old = m_vehicleState.activeMover();
    if (old != 0 && m_objects.find(old) != nullptr) {
        // orig 0x00729010: the old mover stops (0x006EE920); when it was our player, CMSG_MOVE_NOT_ACTIVE_MOVER
        // carries its state. The client does both only for a mover without a vehicle kit or one whose Vehicle.dbc
        // flags have 0x400; our player as a vehicle (a vehicle mount) is not checked yet. Its click-to-move stop is
        // the HUD's (it walks only while our player is the mover).
        if (old == playerGuid()) {
            send(opcode::CMSG_MOVE_NOT_ACTIVE_MOVER, net::buildMovePacket(old, moverInfo(now)));
        }
        m_vehicleState.park(old, VehicleState::ParkedMover{
                                     .flags = m_vehicleState.moverFlags(),
                                     .flags2 = m_vehicleState.moverFlags2(),
                                     .speeds = m_vehicleState.moverSpeeds(),
                                 });
    }
    m_vehicleState.setActiveMover(guid);
    log::debug("session: active mover {:#x} (was {:#x})", guid, old);
    if (guid == 0) {
        return;
    }
    send(opcode::CMSG_SET_ACTIVE_MOVER, net::buildGuid64(guid));
    // The new mover's own state: what it had while we last moved it, else its object's (the server's create block).
    if (const auto parked = m_vehicleState.takeParked(guid)) {
        m_vehicleState.setMoverFlags(parked->flags);
        m_vehicleState.setMoverFlags2(parked->flags2);
        m_vehicleState.setMoverSpeeds(parked->speeds);
    } else if (const auto* o = m_objects.find(guid)) {
        m_vehicleState.setMoverSpeeds(o->speeds());
        m_vehicleState.setMoverFlags(o->movement() ? (o->movement()->flags & kServerMoverFlags) : 0);
        m_vehicleState.setMoverFlags2(o->movement() ? o->movement()->flags2 : std::uint16_t{0});
    }
    // orig 0x00729010 -> 0x006EE870 -> 0x006ECCF0 queues move event 9 for every new mover. 0x006EF860 case 9
    // sends HEARTBEAT with the Falling flag, and 0x006EB0B0 -> 0x0073D4A0 ends that fall with FALL_LAND. Entering
    // a vehicle we drive is the observed case (docs/re/vehicles.md).
    const auto* seat = m_vehicleState.seat() ? &*m_vehicleState.seat() : nullptr;
    if (seat != nullptr && guid == seat->vehicle && guid != playerGuid()) {
        // Build the two packets from the vehicle, not from m_moverState: on this switch the app's state still
        // holds our player's position and seat transport block. The original's HEARTBEAT is Falling alone with
        // the vehicle's flags2, and FALL_LAND has no flags or transport block (95.237/95.239 s in the capture).
        net::MovementInfo landing;
        landing.time = now;
        if (const auto* vehicle = m_objects.find(guid); vehicle != nullptr) {
            landing.position = vehicle->position();
            landing.orientation = vehicle->orientation();
            landing.flags2 = vehicle->movement() ? vehicle->movement()->flags2 : std::uint16_t{0};
        } else {
            landing = moverInfo(now);
            landing.transport.reset();
            landing.pitch.reset();
            landing.splineElevation.reset();
            landing.jump.reset();
        }
        landing.flags = 0;
        landing.fallTime = 0;
        auto falling = landing;
        falling.flags = net::movement_flag::Falling;
        falling.jump = net::MovementInfo::Jump{
            .zSpeed = 0.0f,
            .cosAngle = std::cos(landing.orientation),
            .sinAngle = std::sin(landing.orientation),
            .xySpeed = 0.0f,
        };
        send(opcode::MSG_MOVE_HEARTBEAT, net::buildMovePacket(guid, falling));
        send(opcode::MSG_MOVE_FALL_LAND, net::buildMovePacket(guid, landing));
        m_stats.moveSent += 2;
    }
}

void Session::farSightChanged(std::uint64_t farSight) {
    // The original processes the transport spline's move event before the later update block that changes
    // PLAYER_FARSIGHT: its CHNG_TRANSPORT/SPLINE_DONE go out first (95.231 s in the Stampy capture). Ours drains
    // a whole frame of packets before finishBoarding, so hold this until the seat's acks are on the wire.
    if (m_vehicleState.deferFarSight(farSight)) {
        return;
    }
    const auto me = playerGuid();
    const auto* unit = farSight != 0 ? m_objects.find(farSight) : nullptr;
    if (unit != nullptr) {
        // orig 0x006E2880: the view goes to the far sight unit (CMSG_FAR_SIGHT 1, once), our combat stops
        // (CGPlayer_C_OnCancelCombat), and that unit is the mover when it is a unit we control, else our player when
        // we control it; the camera follows the far sight unit either way (0x004F6F50).
        if (!m_vehicleState.farSightOn()) {
            send(opcode::CMSG_FAR_SIGHT, net::buildFarSight(true));
            m_vehicleState.setFarSightOn(true);
        }
        stopAttack();
        m_vehicleState.setCameraUnit(farSight);
        if (object::isUnit(*unit) && m_vehicleState.controls(farSight)) {
            setActiveMover(farSight);
        } else {
            setActiveMover(m_vehicleState.controls(me) ? me : 0);
        }
        return;
    }
    // No far sight (or a unit not known yet, which the client treats the same): the view comes back.
    if (m_vehicleState.farSightOn()) {
        send(opcode::CMSG_FAR_SIGHT, net::buildFarSight(false));
        m_vehicleState.setFarSightOn(false);
    }
    m_vehicleState.setCameraUnit(me);
    setActiveMover(m_vehicleState.controls(me) ? me : 0);
}

void Session::vehicleBlockApplied(const net::UpdateBlock& block) {
    const bool created = block.type == net::UpdateType::CreateObject || block.type == net::UpdateType::CreateObject2;
    if (created && block.movement && block.movement->vehicleId) {
        m_vehicleState.setVehicleId(block.guid, *block.movement->vehicleId);
    }
    if (created && block.guid == playerGuid()) {
        // Our player starts controlled and followed by the camera: the client's first SetActiveMover goes out at
        // world entry (CMSG_SET_ACTIVE_MOVER after our create block in every capture) with no control update.
        m_vehicleState.control(block.guid, true);
        m_vehicleState.setCameraUnit(block.guid);
        const auto* self = m_objects.find(block.guid);
        farSightChanged(self != nullptr ? self->u64(net::uf::PLAYER_FARSIGHT) : 0);
    } else if (block.guid == playerGuid()) {
        const auto* self = m_objects.find(block.guid);
        if (const auto farSight = self != nullptr ? self->u64(net::uf::PLAYER_FARSIGHT) : 0;
            farSight != m_vehicleState.farSight()) {
            farSightChanged(farSight);
        }
    }
    // orig 0x007402B0 (a unit's post-init): a control update that came before the unit.
    if (created && m_vehicleState.pendingControl() && m_vehicleState.pendingControl()->guid == block.guid) {
        if (const auto control = m_vehicleState.takePendingControl()) {
            applyControl(control->guid, control->allow);
        }
    }
}

void Session::startBoarding(const net::MonsterMove& move, std::uint32_t now) {
    // A transport spline on our player (AzerothCore's Vehicle::AddPassenger: one point, the seat's attachment
    // offset, spline flag TransportEnter): the client sends CMSG_MOVE_CHNG_TRANSPORT and CMSG_MOVE_SPLINE_DONE when
    // it ends (captured: in the same frame for a 1 ms one).
    const auto local = move.path.empty() ? move.start : move.path.back();
    const VehicleState::Boarding boarding{
        .splineId = move.splineId,
        .startedAt = now,
        .endsAt = now + move.duration,
        .seat =
            VehicleState::Seat{
                .vehicle = move.transport.value_or(0),
                .seat = move.seat,
                .local = local,
                .facing = move.facingAngle.value_or(0.0f),
                .time = 0,
            },
    };
    m_vehicleState.setBoarding(boarding);
    // orig: the 0→1 passenger state fires UNIT_ENTERING_VEHICLE (0x24B) now, before the enter animation.
    queueVehicleTransition(VehicleTransition::Entering, boarding.seat);
}

void Session::queueVehicleTransition(VehicleTransition kind, const VehicleSeat& seat) {
    m_vehicleState.queueTransition(kind, seat);
}

void Session::finishBoarding(std::uint32_t now) {
    const auto* boarding = m_vehicleState.boarding() ? &*m_vehicleState.boarding() : nullptr;
    if (boarding == nullptr || static_cast<std::int32_t>(now - boarding->endsAt) < 0) {
        return;
    }
    // The transport time: the original sent 4 in both packets of the capture and kept it while seated; what it
    // counts is not known yet (docs/re/vehicles.md), so ours is the time the spline took.
    VehicleSeat seat = boarding->seat;
    seat.time = now - boarding->startedAt;
    m_vehicleState.setSeat(seat);
    const auto splineId = boarding->splineId;
    (void)m_vehicleState.takeBoarding();
    const auto me = playerGuid();
    const auto info = infoOf(me, now);
    send(opcode::CMSG_MOVE_CHNG_TRANSPORT, net::buildMovePacket(me, info));
    send(opcode::CMSG_MOVE_SPLINE_DONE, net::buildSplineDone(me, info, splineId));
    m_stats.moveSent += 2;
    // orig: the 1→3 passenger state fires UNIT_ENTERED_VEHICLE (0x24C) once we are seated.
    queueVehicleTransition(VehicleTransition::Entered, seat);
    log::debug("session: seated on {:#x} seat {}", seat.vehicle, seat.seat);
    if (const auto farSight = m_vehicleState.takePendingFarSight()) {
        farSightChanged(*farSight); // FAR_SIGHT, NOT_ACTIVE_MOVER, SET_ACTIVE_MOVER and the new mover's fall
    }
}

net::MovementInfo Session::infoOf(std::uint64_t guid, std::uint32_t time) {
    if (guid == moverGuid()) {
        return moverInfo(time);
    }
    // Not the mover: our player seated on a vehicle we drive keeps its last state, with the server's flags for it
    // and the seat's block.
    auto state = m_moverState;
    if (const auto* parked = m_vehicleState.parkedMover(guid)) {
        state.serverFlags = parked->flags;
        state.serverFlags2 = parked->flags2;
    }
    if (guid == playerGuid() && m_vehicleState.seat()) {
        state.transport = seatBlock();
    }
    return MovementSender::movementInfo(state, time);
}

std::optional<net::TransportInfo> Session::seatBlock() const {
    const auto* seat = m_vehicleState.seat() ? &*m_vehicleState.seat() : nullptr;
    if (seat == nullptr) {
        return std::nullopt;
    }
    return net::TransportInfo{
        .guid = seat->vehicle,
        .offset = seat->local,
        .orientation = seat->facing,
        .time = seat->time,
        .seat = seat->seat,
        .time2 = std::nullopt,
    };
}

void Session::exitVehicle(std::uint32_t seatFlags) {
    const auto mover = m_vehicleState.activeMover();
    if (mover == 0 || m_objects.find(mover) == nullptr) {
        return;
    }
    // orig 0x0074C7F0: the mover is the vehicle our player sits on (the player's vtable +0x40, its transport GUID).
    const auto* seat = m_vehicleState.seat() ? &*m_vehicleState.seat() : nullptr;
    const bool driving = seat != nullptr && seat->vehicle == mover;
    if (!driving) {
        send(opcode::CMSG_REQUEST_VEHICLE_EXIT, {});
        if (seat != nullptr) {
            queueVehicleTransition(VehicleTransition::Exiting, *seat);
        }
        return;
    }
    // orig 0x005D46F0: the pet bar's unit (the vehicle's SMSG_PET_SPELLS) must be the mover too, the mover must be
    // a vehicle and our seat must allow leaving (VehicleSeat flag 0x02000000); else nothing. The dismiss goes out
    // as a move event (0x0074BB20, sent from CGUnit_RunMoveEvents) with the vehicle's MovementInfo.
    constexpr std::uint32_t kSeatCanEnterOrExit = 0x02000000;
    if (!m_pet || m_pet->pet != mover || vehicleIdOf(mover) == 0 || (seatFlags & kSeatCanEnterOrExit) == 0) {
        return;
    }
    send(opcode::CMSG_DISMISS_CONTROLLED_VEHICLE, net::buildMovePacket(mover, moverInfo(now())));
    if (seat != nullptr) { // driving already implies a seat; keep the access checked for the analyser
        queueVehicleTransition(VehicleTransition::Exiting, *seat);
    }
}

void Session::spellClick(std::uint64_t guid) { send(opcode::CMSG_SPELLCLICK, net::buildGuid64(guid)); }

} // namespace ow::client
