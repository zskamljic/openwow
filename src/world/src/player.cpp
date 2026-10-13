#include "ow/world/player.hpp"

#include <algorithm>
#include <cmath>

namespace ow::world {

PlayerController::PlayerController(glm::dvec3 position, float orientation)
    : m_position(position), m_orientation(orientation), m_cameraYaw(orientation) {}

void PlayerController::teleport(const glm::dvec3& position, float orientation) {
    m_position = position;
    m_orientation = orientation;
    m_cameraYaw = orientation;
    m_airborne = m_jumped = false;
    m_verticalSpeed = 0.0f;
    m_stateTime = 0.0f;
    m_animation = anim::kStand;
    m_move = {};
}

void PlayerController::update(float dt, const PlayerInput& input, const GroundFn& ground, const TerrainFn& terrain) {
    dt = std::clamp(dt, 0.0f, 0.1f);
    PlayerInput in = input;
    if (rooted) in.forward = in.backward = in.strafeLeft = in.strafeRight = in.jump = false;

    // Mouse: left drag orbits the camera, right drag also turns the character.
    m_cameraYaw -= in.lookX * 0.005f;
    m_cameraPitch = std::clamp(m_cameraPitch - in.lookY * 0.005f, -1.45f, 1.45f);
    cameraDistance = std::clamp(cameraDistance - in.zoom * 1.0f, 1.5f, 35.0f);
    if (in.steer) m_orientation = m_cameraYaw;

    // Keyboard turning (A/D strafe instead while steering).
    const bool strafeLeft = in.strafeLeft || (in.steer && in.turnLeft);
    const bool strafeRight = in.strafeRight || (in.steer && in.turnRight);
    if (!in.steer) {
        const float turn = (in.turnLeft ? 1.0f : 0.0f) - (in.turnRight ? 1.0f : 0.0f);
        m_orientation += turn * turnRate * dt;
        if (turn != 0.0f) m_cameraYaw += turn * turnRate * dt; // the camera follows keyboard turns
    }

    // Horizontal movement relative to the facing.
    const float fwd = (in.forward ? 1.0f : 0.0f) - (in.backward ? 1.0f : 0.0f);
    const float side = (strafeLeft ? 1.0f : 0.0f) - (strafeRight ? 1.0f : 0.0f);
    glm::vec2 dir(fwd, side);
    const bool moving = glm::length(dir) > 0.0f;
    float speed = in.walk ? walkSpeed : runSpeed;
    if (fwd < 0.0f) speed = in.walk ? walkSpeed : backwardSpeed;
    if (moving) dir = glm::normalize(dir);
    glm::vec2 velocity(0.0f);
    if (moving) {
        const float c = std::cos(m_orientation), s = std::sin(m_orientation);
        // facing +x is forward, +y (left) is strafe left
        velocity = glm::vec2(c * dir.x - s * dir.y, s * dir.x + c * dir.y) * speed;
        // Simplified air control: input still steers while airborne (the client keeps momentum).
        m_position.x += velocity.x * dt;
        m_position.y += velocity.y * dt;
    }
    const bool wasAirborne = m_airborne;
    constexpr double kTerrainTolerance = 0.1;
    const auto terrainBefore =
        terrain ? terrain(m_position.x - velocity.x * dt, m_position.y - velocity.y * dt) : std::nullopt;
    const bool aboveTerrain = terrainBefore && m_position.z >= *terrainBefore - kTerrainTolerance;

    // Vertical: jumping, falling, following the ground. Steps up only while moving, so stacked
    // surfaces (wall ledges) can't be climbed by standing still. No wall collision yet (T-0057).
    const auto floor = ground(m_position, moving ? kStepUp : 0.05);
    m_stateTime += dt;
    if (!m_airborne) {
        if (in.jump) {
            m_airborne = m_jumped = true;
            m_verticalSpeed = kJumpVelocity;
            m_stateTime = 0.0f;
        } else if (floor && *floor >= m_position.z - kSnapDown) {
            m_position.z = *floor;
        } else { // walked off a ledge
            m_airborne = true;
            m_jumped = false;
            m_verticalSpeed = 0.0f;
            m_stateTime = 0.0f;
        }
    }
    if (m_airborne) {
        const double before = m_position.z;
        m_verticalSpeed -= kGravity * dt;
        m_position.z += m_verticalSpeed * dt;
        // Land on the highest surface between the old and the new height (never snap upwards).
        const auto below = ground({m_position.x, m_position.y, before}, 0.0);
        if (m_verticalSpeed <= 0.0f && below && m_position.z <= *below) {
            m_position.z = *below;
            m_airborne = false;
            m_stateTime = 0.0f;
            m_animation = anim::kJumpEnd;
        }
    }

    // Never pass down through the terrain surface (see update()).
    if (aboveTerrain) {
        if (const auto t = terrain(m_position.x, m_position.y); t && m_position.z < *t - kTerrainTolerance) {
            m_position.z = *t;
            if (m_airborne && m_verticalSpeed <= 0.0f) {
                m_airborne = false;
                m_stateTime = 0.0f;
                m_animation = anim::kJumpEnd;
            }
        }
    }

    // Movement state for the network layer.
    m_move.forward = fwd > 0.0f;
    m_move.backward = fwd < 0.0f;
    m_move.strafeLeft = side > 0.0f;
    m_move.strafeRight = side < 0.0f;
    m_move.turnLeft = !in.steer && in.turnLeft && !in.turnRight;
    m_move.turnRight = !in.steer && in.turnRight && !in.turnLeft;
    m_move.walking = in.walk;
    if (m_airborne && !wasAirborne) {
        m_move.takeoffVelocity = velocity;
        m_move.takeoffAngle = moving ? std::atan2(velocity.y, velocity.x) : m_orientation;
        m_move.airTime = 0.0f;
    } else if (wasAirborne) {
        m_move.airTime += dt; // includes the landing frame; kept after landing (the last fall's time)
    }
    m_move.airborne = m_airborne;
    m_move.jumped = m_airborne && m_jumped;

    // Animation.
    if (m_airborne) {
        if (m_jumped)
            m_animation = m_stateTime < 0.35f ? anim::kJumpStart : anim::kJump;
        else
            m_animation = anim::kFall;
    } else if (moving) {
        if (fwd > 0.0f)
            m_animation = in.walk ? anim::kWalk : anim::kRun;
        else if (fwd < 0.0f)
            m_animation = anim::kWalkBackwards;
        else
            m_animation = side > 0.0f ? anim::kShuffleLeft : anim::kShuffleRight;
    } else if (m_animation == anim::kJumpEnd && m_stateTime < 0.3f) {
        // landing
    } else {
        m_animation = anim::kStand;
    }
}

Camera PlayerController::camera(const GroundFn& ground) const {
    Camera cam;
    cam.yaw = m_cameraYaw;
    cam.pitch = m_cameraPitch;
    const glm::dvec3 head = m_position + glm::dvec3(0.0, 0.0, eyeHeight);
    cam.position = head - glm::dvec3(cam.forward()) * static_cast<double>(cameraDistance);
    // Keep the camera above the ground (no full collision yet).
    if (const auto g = ground(cam.position, 50.0); g && cam.position.z < *g + 0.5) cam.position.z = *g + 0.5;
    return cam;
}

} // namespace ow::world
