#pragma once

// Offline player movement: ground following, jumping/falling, third-person camera and the
// animation that goes with the movement state. Speeds are the client's defaults (MovementInfo
// speeds as sent by the server for a fresh character). No wall collision yet.

#include "ow/world/camera.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <optional>

namespace ow::world {

struct PlayerInput {
    bool forward = false, backward = false;
    bool turnLeft = false, turnRight = false;     // A/D (strafe instead while steering with the mouse)
    bool strafeLeft = false, strafeRight = false; // Q/E
    bool jump = false;
    bool walk = false;                // walk instead of run
    bool steer = false;               // right mouse: the character faces the camera direction
    float lookX = 0.0f, lookY = 0.0f; // mouse delta (pixels) while a mouse button is held
    float zoom = 0.0f;                // wheel steps, positive = closer
};

// AnimationData.dbc ids used by the controller.
namespace anim {
inline constexpr std::uint16_t kStand = 0, kDeath = 1, kWalk = 4, kRun = 5, kWalkBackwards = 13, kShuffleLeft = 11,
                               kShuffleRight = 12, kJumpStart = 37, kJump = 38, kJumpEnd = 39, kFall = 40;
}

// What the controller did this frame, in the terms the movement packets use (MovementInfo flags,
// fall time, jump velocity). Read by the network layer to decide which MSG_MOVE_* to send.
struct MoveState {
    bool forward = false, backward = false, strafeLeft = false, strafeRight = false;
    bool turnLeft = false, turnRight = false; // keyboard turning (not mouse steering)
    bool walking = false;
    bool airborne = false;       // jumping or falling
    bool jumped = false;         // airborne because of a jump rather than walking off a ledge
    float airTime = 0.0f;        // seconds since leaving the ground; after landing, the last fall's duration
    glm::vec2 takeoffVelocity{}; // horizontal world velocity (yards/s) when the jump/fall started
    float takeoffAngle = 0.0f;   // direction of takeoffVelocity (the facing for a standing jump)
};

class PlayerController {
public:
    // The client's speeds: yards/s for the three translations, rad/s for the turn. These are the
    // same values as net::kDefaultMoveSpeeds, kept as literals so ow_world does not have to
    // depend on ow/net for four numbers; tests/player_test.cpp pins them to that one copy.
    static constexpr float kRunSpeed = 7.0f, kWalkSpeed = 2.5f, kBackwardSpeed = 4.5f;
    static constexpr float kTurnRate = 3.14159265f;
    static constexpr float kJumpVelocity = 7.95577f, kGravity = 19.2911f; // yards/s, yards/s^2
    static constexpr double kStepUp = 0.6, kSnapDown = 1.0; // yards climbed / followed down per frame while moving

    // Ground height at (x, y) at most `stepUp` above z (World::groundHeight).
    using GroundFn = std::function<std::optional<double>(const glm::dvec3& position, double stepUp)>;
    // The terrain surface at (x, y) (World::terrainHeight), nullopt in holes.
    using TerrainFn = std::function<std::optional<double>(double x, double y)>;

    explicit PlayerController(glm::dvec3 position = {}, float orientation = 0.0f);

    // `terrain`, when given, keeps the player from passing down through the terrain surface:
    // without wall collision a jump or a run into rising ground would otherwise end up beneath it
    // and fall forever. Being below the terrain is fine (caves, Ironforge); crossing it is not.
    void update(float dt, const PlayerInput& input, const GroundFn& ground, const TerrainFn& terrain = {});

    // Server-driven: put the player somewhere (teleport, login) standing, no momentum.
    void teleport(const glm::dvec3& position, float orientation);

    // Speeds from the server (MovementInfo speeds, SMSG_FORCE_*_SPEED_CHANGE); defaults are the client's.
    float runSpeed = kRunSpeed, walkSpeed = kWalkSpeed, backwardSpeed = kBackwardSpeed, turnRate = kTurnRate;
    bool rooted = false; // SMSG_FORCE_MOVE_ROOT: no walking or jumping

    const MoveState& moveState() const { return m_move; }
    const glm::dvec3& position() const { return m_position; }
    float orientation() const { return m_orientation; }
    bool airborne() const { return m_airborne; }
    std::uint16_t animation() const { return m_animation; }
    bool animationLoops() const { return m_animation != anim::kJumpStart && m_animation != anim::kJumpEnd; }

    // Third-person camera orbiting the head (eyeHeight above the feet), kept above the ground.
    Camera camera(const GroundFn& ground) const;
    float eyeHeight = 1.8f;
    float cameraDistance = 6.0f;

private:
    glm::dvec3 m_position;
    float m_orientation;
    float m_cameraYaw, m_cameraPitch = -0.3f;
    bool m_airborne = false;
    float m_verticalSpeed = 0.0f;
    float m_stateTime = 0.0f; // seconds in the current airborne/landing phase
    bool m_jumped = false;
    std::uint16_t m_animation = anim::kStand;
    MoveState m_move;
};

} // namespace ow::world
