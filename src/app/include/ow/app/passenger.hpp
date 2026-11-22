#pragma once

// Our mover riding a transport (T-0358, docs/re/transports.md "Riding them").
//
// The client keeps a passenger's transport GUID in its CMovement (+0x8) and, while it is set, the position and facing
// there (+0x10, +0x20) are in the transport's frame: the world position is the transport's matrix times the local one
// (Passenger_LocalToWorld 0x004F4460). Our controller moves in world space instead; with the transport turning only
// about z (the TransportPhysics pitch and roll are not drawn) the two agree, so Passenger keeps the local position
// and facing beside it and puts the controller back where they say after each move of the transports.

#include "ow/net/update_object.hpp"
#include "ow/world/player.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <optional>

namespace ow::app {

class Passenger {
public:
    // A transport's frame (its gameobject's matrix, Transport_GetMatrix 0x0074B430) and its own time.
    struct Frame {
        glm::dvec3 position{0.0};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        std::uint32_t time = 0;
    };
    // What Passenger asks of the transports shown.
    class Transports {
    public:
        Transports() = default;
        virtual ~Transports() = default;
        Transports(const Transports&) = delete;
        Transports& operator=(const Transports&) = delete;
        Transports(Transports&&) = delete;
        Transports& operator=(Transports&&) = delete;
        // The GUID of the transport owning a collision triangle (CollisionTriangle::owner); 0 for none.
        [[nodiscard]] virtual std::uint64_t guidOf(std::uint32_t owner) const = 0;
        // Its frame as last placed; nullopt when it is not shown.
        [[nodiscard]] virtual std::optional<Frame> frameOf(std::uint64_t guid) const = 0;
        // Whether `local` (in its frame) is inside it (the WMO's MCVP planes); nullopt when it is not shown.
        [[nodiscard]] virtual std::optional<bool> inside(std::uint64_t guid, const glm::vec3& local) const = 0;
    };

    // After the player's move: orig CMovement_UpdateTransport @ 0x006EC7B0 for what the move reported
    // (PlayerController::transportContact): a jump or fall step tries to leave the transport first
    // (CMovement_FallStep 0x007618B0), the ground the move ended on boards its owner or leaves (0); leaving is refused
    // while the position is still inside the transport. Then the local position and facing follow the move.
    void afterMove(world::PlayerController& player, const Transports& transports);
    // After the transports moved: puts the controller where the local position and facing are on the transport now,
    // and takes its time for the movement packets (the transport's place handler calls 0x006E8F70 each frame while
    // we ride it: the previous time, then the new one). A transport no longer shown is left where we are.
    void carry(world::PlayerController& player, const Transports& transports);
    // A teleport or a map change: no transport (the server says where we are).
    void reset() { *this = Passenger{}; }
    // Our own create block's transport (orig: CGUnit_C_PostInit 0x0073FCC0 -> 0x006EA520): board with the server's
    // local position and facing instead of deriving them from the world position. False until the transport is shown
    // (a map change creates us before it creates the ship); nothing changes then. T-0423.
    [[nodiscard]] bool boardFromServer(const net::TransportInfo& t, world::PlayerController& player,
                                       const Transports& transports);

    [[nodiscard]] std::uint64_t transport() const { return m_transport; }
    [[nodiscard]] const glm::vec3& local() const { return m_local; }
    [[nodiscard]] float localFacing() const { return m_localFacing; }
    // The MovementInfo's transport block (orig FUN_00987140): the GUID, the local position and facing, the transport's
    // time, the seat (0xFF, what CMovement_UpdateTransport boards with), and once after a change from one transport to
    // another the previous time (time2, MovementFlags2 0x400) when it differs. nullopt off a transport.
    [[nodiscard]] std::optional<net::TransportInfo> transportInfo() const;
    // A movement packet carried the transport block: time2 goes once (FUN_00987140 clears its flag).
    void sent() { m_time2Pending = false; }

    // orig: Passenger_LocalToWorld @ 0x004F4460 and the facing FUN_004F42A0 (the transport's facing plus ours,
    // normalized to [0, 2pi) by FUN_004C5090); toLocal is the way back (CMovement_SetTransport's FUN_0098BA20).
    static glm::dvec3 toWorld(const Frame& frame, const glm::vec3& local);
    static glm::vec3 toLocal(const Frame& frame, const glm::dvec3& world);
    static float facingToWorld(const Frame& frame, float local);
    static float facingToLocal(const Frame& frame, float world);

private:
    // orig: CMovement_SetTransport @ 0x006EC400 (force 0) for our mover; the seat is always 0xFF here.
    void setTransport(std::uint64_t guid, const world::PlayerController& player, const Transports& transports);

    std::uint64_t m_transport = 0;
    glm::vec3 m_local{0.0f};
    float m_localFacing = 0.0f;
    std::uint32_t m_time = 0, m_previousTime = 0; // the client's ClntObjMgr +0x130 and +0x138
    bool m_time2Pending = false;                  // ... +0x134
    std::uint32_t m_teleports = 0;                // PlayerController::teleports() last seen
};

} // namespace ow::app
