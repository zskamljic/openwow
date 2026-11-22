#include "ow/app/passenger.hpp"

#include "ow/core/log.hpp"

#include <cmath>
#include <numbers>

namespace ow::app {

namespace {

constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
constexpr std::uint8_t kAnySeat = 0xFF; // CMovement_UpdateTransport's seat

// orig: FUN_004C5090, an angle into [0, 2pi).
float normalizeAngle(float a) {
    a = std::fmod(a, kTwoPi);
    return a < 0.0f ? a + kTwoPi : a;
}

// The transport's facing: the angle its frame's x axis points at.
float yawOf(const glm::quat& rotation) {
    const glm::vec3 x = rotation * glm::vec3(1.0f, 0.0f, 0.0f);
    return std::atan2(x.y, x.x);
}

} // namespace

glm::dvec3 Passenger::toWorld(const Frame& frame, const glm::vec3& local) {
    return frame.position + glm::dvec3(frame.rotation * local);
}

glm::vec3 Passenger::toLocal(const Frame& frame, const glm::dvec3& world) {
    return glm::inverse(frame.rotation) * glm::vec3(world - frame.position);
}

float Passenger::facingToWorld(const Frame& frame, float local) {
    return normalizeAngle(yawOf(frame.rotation) + local);
}

float Passenger::facingToLocal(const Frame& frame, float world) {
    return normalizeAngle(world - yawOf(frame.rotation));
}

void Passenger::setTransport(std::uint64_t guid, const world::PlayerController& player, const Transports& transports) {
    if (guid == m_transport) {
        return;
    }
    std::optional<Frame> frame;
    if (guid != 0) {
        frame = transports.frameOf(guid);
        if (!frame) {
            return; // FUN_0074B3F0: no such transport, nothing changes
        }
    }
    // Leaving converts the local position back to the world; ours already is. Boarding converts the world position
    // into the transport's frame. Not done: the swim stop and the fall start CMovement_SetTransport does as it boards.
    if (frame) {
        if (m_transport != 0) {
            // From one transport straight onto another: the next packet carries the previous time too.
            m_time2Pending = m_time != m_previousTime;
        }
        m_local = toLocal(*frame, player.position());
        m_localFacing = facingToLocal(*frame, player.orientation());
        m_time = frame->time;
        log::debug("passenger: on transport {:#x} at ({:.3f}, {:.3f}, {:.3f}) facing {:.3f}", guid, m_local.x,
                   m_local.y, m_local.z, m_localFacing);
    } else {
        log::debug("passenger: off transport {:#x}", m_transport);
    }
    m_transport = guid;
}

bool Passenger::boardFromServer(const net::TransportInfo& t, world::PlayerController& player,
                                const Transports& transports) {
    if (t.guid == 0) {
        return false;
    }
    const auto frame = transports.frameOf(t.guid);
    if (!frame) {
        return false; // the transport of a new map is created after us; keep the block for the next frame
    }
    // orig: FUN_009872C0 copies the create record's local position and facing into CMovement, then FUN_006EA1D0
    // sets its transport GUID and seat. The transport time comes from its own place handler each frame, not here.
    m_transport = t.guid;
    m_local = {t.offset.x, t.offset.y, t.offset.z};
    m_localFacing = t.orientation;
    m_time = frame->time;
    m_previousTime = t.time2.value_or(frame->time);
    m_time2Pending = t.time2.has_value();
    m_teleports = player.teleports(); // a new map builds a new player; afterMove must not drop this boarding
    player.carry(toWorld(*frame, m_local), facingToWorld(*frame, m_localFacing));
    log::info("passenger: create block boards transport {:#x} at ({:.2f}, {:.2f}, {:.2f}) facing {:.2f}", t.guid,
              m_local.x, m_local.y, m_local.z, m_localFacing);
    return true;
}

void Passenger::afterMove(world::PlayerController& player, const Transports& transports) {
    if (player.teleports() != m_teleports) {
        const auto teleports = player.teleports();
        reset();
        m_teleports = teleports;
    }
    const auto& contact = player.transportContact();
    // Leaving (guid 0) is refused while we are still inside the transport (its handler's slot +0x6C, 0x0070B360).
    const auto update = [&](std::uint64_t guid) {
        if (guid == 0 && m_transport != 0) {
            if (const auto frame = transports.frameOf(m_transport)) {
                if (transports.inside(m_transport, toLocal(*frame, player.position())).value_or(false)) {
                    return;
                }
            }
        }
        setTransport(guid, player, transports);
    };
    if (contact.airStep && m_transport != 0) {
        update(0);
    }
    if (contact.ground) {
        update(*contact.ground == 0 ? 0 : transports.guidOf(*contact.ground));
    }
    if (m_transport != 0) {
        if (const auto frame = transports.frameOf(m_transport)) {
            m_local = toLocal(*frame, player.position());
            m_localFacing = facingToLocal(*frame, player.orientation());
        }
    }
}

void Passenger::carry(world::PlayerController& player, const Transports& transports) {
    if (m_transport == 0) {
        return;
    }
    const auto frame = transports.frameOf(m_transport);
    if (!frame) {
        // The client's matrix lookup falls back to identity here (Transport_GetMatrix 0x0074B430) and logs; we stay
        // where we were in the world instead.
        log::warn("passenger: transport {:#x} is gone; off it", m_transport);
        m_transport = 0;
        return;
    }
    m_previousTime = m_time;
    m_time = frame->time;
    player.carry(toWorld(*frame, m_local), facingToWorld(*frame, m_localFacing));
}

std::optional<net::TransportInfo> Passenger::transportInfo() const {
    if (m_transport == 0) {
        return std::nullopt;
    }
    net::TransportInfo t{
        .guid = m_transport,
        .offset = {.x = m_local.x, .y = m_local.y, .z = m_local.z},
        .orientation = m_localFacing,
        .time = m_time,
        .seat = kAnySeat,
        .time2 = std::nullopt,
    };
    if (m_time2Pending) {
        t.time2 = m_previousTime;
    }
    return t;
}

} // namespace ow::app
