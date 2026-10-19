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

void PlayerController::faceToward(float angle) { m_orientation = angle; }

void PlayerController::setCombat(bool attacking, std::uint32_t intervalMs, std::uint16_t swing1, std::uint16_t swing2) {
    if (attacking == m_combat && attacking && swing1 == m_swingNext && swing2 == m_swingAnim) return;
    m_combat = attacking;
    m_swingNext = swing1; // the first swing played is swing1
    m_swingAnim = swing2;
    if (!attacking) {
        m_nextSwing = m_swingHold = 0.0f;
        return;
    }
    // 2 s is the client's default attack time for a fresh character; keep the value in a sane
    // range so a zero or silly field cannot make us swing every frame or never.
    m_swingInterval = std::clamp(intervalMs / 1000.0f, 0.5f, 10.0f);
    m_nextSwing = 0.0f; // the first swing comes at once, as in the client
}

void PlayerController::setShape(const UnitShape& shape) {
    m_shape = shape;
    m_convex = ConvexShape::unit(shape);
}

namespace {

// Mouse look: radians per pixel of mouse movement, and how far the camera may pitch up or down.
constexpr float kMouseRadiansPerPixel = 0.005f;
constexpr float kMaxCameraPitch = 1.45f;
// Mouse wheel: yards per step, and the orbit distance range.
constexpr float kZoomPerStep = 1.0f;
constexpr float kMinCameraDistance = 1.5f, kMaxCameraDistance = 35.0f;
// A frame longer than this is simulated as this long (a hitch must not tunnel through walls).
constexpr float kMaxFrameTime = 0.1f;
// How long the JumpStart and JumpEnd one-shots play before Jump / Stand take over.
constexpr float kJumpStartTime = 0.35f, kLandingTime = 0.3f;
// Extra room around the frame's motion when gathering collision triangles.
constexpr float kGatherMargin = 0.5f;
// Water (T-0125). The wading height is how far the surface may be above the feet before the client
// swims instead of walking (its own constant, LiquidGlobals' wade height); the swim depth is how far
// the body sits below the surface, which is what keeps the head out of the water while floating; the
// bob is the small rise and fall the client animates at the surface.
constexpr float kWadeHeight = 1.9f;
// ... and the shallower height at which swimming stops. It has to be *below* the swim depth: a
// floating player has their feet kSwimDepth below the surface, which is shallower than the wading
// threshold, so a single threshold would pop them back out of swimming every frame.
constexpr float kUnswimHeight = 0.9f;
constexpr float kSwimDepth = 1.6f;
constexpr float kSwimBobAmplitude = 0.12f, kSwimBobPeriod = 3.2f;
constexpr float kSwimUpSpeed = 3.0f, kSwimDownSpeed = 5.0f;
// How far the camera is lifted above the head while swimming, so it stays out of the water.
constexpr float kSwimCameraLift = 1.1f;

float axis(bool positive, bool negative) { return (positive ? 1.0f : 0.0f) - (negative ? 1.0f : 0.0f); }

} // namespace

void PlayerController::setCombatTarget(std::optional<glm::dvec3> position) { m_combatTarget = position; }

void PlayerController::update(float dt, const PlayerInput& input, const CollisionFn& collide) {
    dt = std::clamp(dt, 0.0f, kMaxFrameTime);
    PlayerInput in = input;
    if (rooted) in.forward = in.backward = in.strafeLeft = in.strafeRight = in.jump = false;
    // Dead: we lie where we fell and nothing moves us. The ghost the server makes of us afterwards
    // is a different thing - it walks, slowly - so only the death itself takes the keys away.
    if (m_dead) {
        in.forward = in.backward = in.strafeLeft = in.strafeRight = false;
        in.jump = false;
        m_airborne = m_jumped = false;
        m_verticalSpeed = 0.0f;
        updateMoveState(in, 0.0f, 0.0f, glm::vec2(0.0f), false, dt);
        // No updateAnimation() call: the death pose stays until we are back on our feet.
        updateCombat(dt);
        return;
    }
    // Attacking something out of reach: face it and close the distance (the client does the same;
    // the server refuses the swing with SMSG_ATTACKSWING_NOTINRANGE until we are close enough).
    // Driven by the target alone, not by the server having accepted the attack: that is the one
    // thing that cannot happen until we are in reach.
    if (m_combatTarget && !m_airborne) {
        const glm::dvec3 to = *m_combatTarget - m_position;
        const float distance = std::hypot(static_cast<float>(to.x), static_cast<float>(to.y));
        if (distance > kMeleeReach) {
            m_orientation = std::atan2(static_cast<float>(to.y), static_cast<float>(to.x));
            in.forward = true;
            in.backward = in.turnLeft = in.turnRight = false;
            in.strafeLeft = in.strafeRight = false;
        }
    }

    steer(dt, in);
    // A/D strafe instead of turning while steering with the mouse.
    const float fwd = axis(in.forward, in.backward);
    const float side = axis(in.strafeLeft || (in.steer && in.turnLeft), in.strafeRight || (in.steer && in.turnRight));
    const glm::vec2 velocity = groundVelocity(fwd, side, in.walk);
    const bool moving = fwd != 0.0f || side != 0.0f;

    const bool wasAirborne = m_airborne;
    m_stateTime += dt;
    if (!m_airborne && in.jump) {
        m_airborne = m_jumped = true;
        m_verticalSpeed = kJumpVelocity;
        m_stateTime = 0.0f;
    }
    updateSwim(dt, in, velocity, moving);
    move(dt, velocity * dt, collide);
    updateMoveState(in, fwd, side, velocity, wasAirborne, dt);
    updateSwimAnimation(fwd, side, moving);
    if (!swimming()) updateAnimation(fwd, side, moving, in.walk);
    updateCombat(dt);
}

// Water. The client asks the terrain for the surface under the character and then:
//   - deeper than kWadeHeight above the feet: we swim, with gravity off and the body held
//     kSwimDepth below the surface (so the head is out of it), Space rising and the crouch key
//     sinking; at the surface a small bob, the way the client floats;
//   - shallower: we wade - walking as usual, slowed a little with the water over our legs;
//   - no liquid under us: nothing changes.
// The swim bits the movement packets need are set here too (MoveState), pitch included: looking up
// while swimming pitches the character up, which is a packet of its own (0x0BF / 0x0C0 / 0x0C1).
void PlayerController::updateSwim(float dt, PlayerInput& in, const glm::vec2& velocity, bool moving) {
    (void)moving;
    m_swimTime += dt;
    m_liquidHeight = m_liquid ? m_liquid({m_position.x, m_position.y}) : std::numeric_limits<float>::quiet_NaN();
    const bool inLiquid = std::isfinite(m_liquidHeight);
    const float depth = inLiquid ? m_liquidHeight - static_cast<float>(m_position.z) : 0.0f;

    if (inLiquid && depth > (swimming() ? kUnswimHeight : kWadeHeight)) {
        // "At the surface" means the body is at its floating depth, so the head is out of the water. The
        // drift stops exactly there, so the test needs a little slack or the state flips on rounding.
        const bool atSurface = static_cast<float>(m_position.z) > m_liquidHeight - kSwimDepth * 1.25f;
        m_swim = atSurface ? SwimState::Surface : SwimState::Under;
        // Downward positive, like the packets and like the jump speed the client sends.
        const bool rise = in.jump, sink = in.sink;
        m_verticalSpeed = (rise ? -kSwimUpSpeed : 0.0f) + (sink ? kSwimDownSpeed : 0.0f);
        // With neither key held we drift back to the floating depth, gently, as the client does.
        // Downward is positive, so rising towards the surface is negative here.
        if (!rise && !sink)
            m_verticalSpeed = std::clamp(-(m_liquidHeight - kSwimDepth - static_cast<float>(m_position.z)) / dt,
                                         -kSwimUpSpeed, kSwimUpSpeed);
        const float bob =
            atSurface ? kSwimBobAmplitude * std::sin(2.0f * std::numbers::pi_v<float> * m_swimTime / kSwimBobPeriod)
                      : 0.0f;
        m_swimBob = bob;
        m_position.z -= static_cast<double>(m_verticalSpeed) * dt;
        // The head stays out of the water at most: never above the surface, never below the bottom
        // of the swim range.
        const double lowest = m_liquidHeight - kSwimDepth * 3.0f;
        const double highest = m_liquidHeight - kSwimDepth * 0.25f + bob;
        if (m_position.z < lowest) {
            m_position.z = lowest;
            m_verticalSpeed = 0.0f;
        }
        if (m_position.z > highest) {
            m_position.z = highest;
            m_verticalSpeed = 0.0f;
        }
        m_airborne = m_jumped = false; // no gravity, no fall time, while swimming
        in.jump = false;               // a jump while swimming is a swim up, not a jump
        m_move.swimming = true;
        m_move.swimBackward = in.backward;
        m_move.rising = rise;
        m_move.sinking = sink;
        // The client pitches the character with the camera while swimming: up while looking up, down
        // while looking well below the horizon.
        m_move.pitchUp = m_cameraPitch > 0.05f;
        m_move.pitchDown = m_cameraPitch < -0.35f;
        return;
    }

    m_swim = inLiquid ? SwimState::Wade : SwimState::Land;
    m_swimBob = 0.0f;
    m_move.swimming = m_move.swimBackward = false;
    m_move.rising = m_move.sinking = m_move.pitchUp = m_move.pitchDown = false;
    // Wading: the deeper it is, the slower, as in the client.
    if (inLiquid && depth > 0.5f) {
        const float slow = std::clamp(1.0f - (depth - 0.5f) / kWadeHeight * 0.5f, 0.5f, 1.0f);
        m_position.x -= velocity.x * dt * (1.0f - slow);
        m_position.y -= velocity.y * dt * (1.0f - slow);
    }
}

void PlayerController::updateSwimAnimation(float fwd, float side, bool moving) {
    if (!swimming()) return;
    // The four swim animations the client plays: idle at the surface, and the direction we are going.
    if (!moving || (fwd == 0.0f && side == 0.0f)) {
        m_animation = anim::kSwimIdle;
        return;
    }
    if (fwd < 0.0f && std::abs(side) < 0.5f)
        m_animation = anim::kSwimBackwards;
    else if (fwd > 0.0f && side < 0.0f)
        m_animation = anim::kSwimLeft;
    else if (fwd > 0.0f && side > 0.0f)
        m_animation = anim::kSwimRight;
    else
        m_animation = anim::kSwim;
}

// The swing clock. A swing plays for at most half the interval (and at least a third of a second),
// so the character is back on its feet between swings. The swing takes precedence over the
// movement animation while it plays: the client draws a swing there too, though it keeps walking
// either way (only the animation is overridden here, not the movement).
void PlayerController::updateCombat(float dt) {
    if (!m_combat) return;
    m_nextSwing -= dt;
    m_swingHold = std::max(0.0f, m_swingHold - dt);
    if (m_nextSwing <= 0.0f) { // a new swing starts now
        m_nextSwing += m_swingInterval;
        m_swingHold = std::clamp(m_swingInterval * 0.5f, 0.3f, 1.0f);
        std::swap(m_swingAnim, m_swingNext); // whichever of the two is next plays now
    }
    if (m_swingHold > 0.0f) {
        m_animation = m_swingAnim;
    } else if (isAttackSwing(m_animation)) {
        m_animation = m_spellAnimation.value_or(anim::kStand); // back on our feet until the next swing
    }
}

// Mouse: left drag orbits the camera, right drag also turns the character; keyboard turning when not
// steering (the camera follows it).
void PlayerController::steer(float dt, const PlayerInput& in) {
    m_cameraYaw -= in.lookX * kMouseRadiansPerPixel;
    m_cameraPitch = std::clamp(m_cameraPitch - in.lookY * kMouseRadiansPerPixel, -kMaxCameraPitch, kMaxCameraPitch);
    cameraDistance = std::clamp(cameraDistance - in.zoom * kZoomPerStep, kMinCameraDistance, kMaxCameraDistance);
    if (in.steer) {
        m_orientation = m_cameraYaw;
        return;
    }
    const float turn = axis(in.turnLeft, in.turnRight) * turnRate * dt;
    m_orientation += turn;
    m_cameraYaw += turn;
}

// World-space horizontal velocity (yards/s) for the movement axes, relative to the facing: +x of the
// facing is forward, +y (left) strafes left.
glm::vec2 PlayerController::groundVelocity(float fwd, float side, bool walk) const {
    glm::vec2 dir(fwd, side);
    if (dir == glm::vec2(0.0f)) return dir;
    dir = glm::normalize(dir);
    const float speed = walk ? walkSpeed : fwd < 0.0f ? backwardSpeed : runSpeed;
    const float c = std::cos(m_orientation), s = std::sin(m_orientation);
    return glm::vec2(c * dir.x - s * dir.y, s * dir.x + c * dir.y) * speed;
}

// The frame's movement against the triangles it can reach, gathered relative to the start position
// (the client gathers them the same way, once per move: CMovement_GatherMoveCollision @ 0x0075FF90).
void PlayerController::move(float dt, const glm::vec2& step, const CollisionFn& collide) {
    const float reach = glm::length(step) + m_shape.radius + kGatherMargin;
    // While swimming there is no gravity and no ground: updateSwim() has already moved us in z (and
    // clamped us to the surface), so this only walks us sideways.
    if (swimming()) {
        m_triangles.clear();
        glm::vec3 p(0.0f);
        if (collide(m_position, {-reach, -reach, -m_shape.height}, {reach, reach, reach}, m_triangles))
            moveOnGround(p, step, /*followGround=*/false);
        m_position += glm::dvec3(p);
        return;
    }
    const float fall = std::abs(m_verticalSpeed) * dt + kGravity * dt * dt;
    const float below = glm::length(step) * kPyramidHeight + fall + kGatherMargin;
    m_triangles.clear();
    const bool loaded =
        collide(m_position, {-reach, -reach, -below},
                {reach, reach, m_shape.height + m_shape.stepHeight + fall + kGatherMargin}, m_triangles);

    glm::vec3 p(0.0f);
    if (!loaded) {
        // Nothing loaded here yet: move, but don't fall into the void while tiles stream in.
        p = glm::vec3(step, 0.0f);
        if (m_airborne) {
            m_airborne = false;
            m_verticalSpeed = 0.0f;
        }
    } else if (!m_airborne) {
        moveOnGround(p, step);
    }
    if (m_airborne) {
        // Simplified air control: input still steers while airborne (the client keeps momentum, T-0082).
        const float vz = m_verticalSpeed;
        m_verticalSpeed -= kGravity * dt;
        moveInAir(p, glm::vec3(step, 0.5f * (vz + m_verticalSpeed) * dt));
    }
    m_position += glm::dvec3(p);
}

// Movement state for the network layer.
void PlayerController::updateMoveState(const PlayerInput& in, float fwd, float side, const glm::vec2& velocity,
                                       bool wasAirborne, float dt) {
    m_move.forward = fwd > 0.0f;
    m_move.backward = fwd < 0.0f;
    m_move.strafeLeft = side > 0.0f;
    m_move.strafeRight = side < 0.0f;
    m_move.turnLeft = !in.steer && in.turnLeft && !in.turnRight;
    m_move.turnRight = !in.steer && in.turnRight && !in.turnLeft;
    m_move.walking = in.walk;
    if (m_airborne && !wasAirborne) {
        m_move.takeoffVelocity = velocity;
        m_move.takeoffAngle = fwd != 0.0f || side != 0.0f ? std::atan2(velocity.y, velocity.x) : m_orientation;
        m_move.airTime = 0.0f;
    } else if (wasAirborne) {
        m_move.airTime += dt; // includes the landing frame; kept after landing (the last fall's time)
    }
    m_move.airborne = m_airborne;
    m_move.jumped = m_airborne && m_jumped;
}

void PlayerController::updateAnimation(float fwd, float side, bool moving, bool walk) {
    if (m_airborne) {
        if (m_jumped)
            m_animation = m_stateTime < kJumpStartTime ? anim::kJumpStart : anim::kJump;
        else
            m_animation = anim::kFall;
    } else if (moving) {
        if (fwd > 0.0f)
            m_animation = walk ? anim::kWalk : anim::kRun;
        else if (fwd < 0.0f)
            m_animation = anim::kWalkBackwards;
        else
            m_animation = side > 0.0f ? anim::kShuffleLeft : anim::kShuffleRight;
    } else if (m_animation == anim::kJumpEnd && m_stateTime < kLandingTime) {
        // landing
    } else {
        m_animation = m_spellAnimation.value_or(anim::kStand);
    }
}

Camera PlayerController::camera(const CollisionFn& collide) {
    Camera cam;
    cam.yaw = m_cameraYaw;
    cam.pitch = m_cameraPitch;
    // While swimming the character floats with its head at the surface, so the camera would sit in the
    // water (and clip into the model); the client's lifts it above the surface instead.
    const glm::dvec3 head = m_position + glm::dvec3(0.0, 0.0, eyeHeight + (swimming() ? kSwimCameraLift : 0.0f));
    const glm::vec3 back = -cam.forward();
    cam.position = head + glm::dvec3(back) * static_cast<double>(cameraDistance);
    // Pull the camera in to the first surface between the head and its orbit position.
    constexpr float kCameraSize = 0.2f;
    static const ConvexShape cube = ConvexShape::cube(kCameraSize);
    const glm::vec3 end = back * cameraDistance;
    m_triangles.clear();
    collide(head, glm::min(end, glm::vec3(0.0f)) - 1.0f, glm::max(end, glm::vec3(0.0f)) + 1.0f, m_triangles);
    if (const auto hit = sweep(cube, glm::vec3(0.0f), back, cameraDistance, m_triangles))
        cam.position = head + glm::dvec3(back * hit->distance);
    return cam;
}

void PlayerController::startFalling() {
    m_airborne = true;
    m_jumped = false;
    m_verticalSpeed = 0.0f;
    m_stateTime = 0.0f;
}

void PlayerController::land() {
    m_airborne = false;
    m_verticalSpeed = 0.0f;
    m_stateTime = 0.0f;
    m_animation = anim::kJumpEnd;
}

// orig: CMovement_GroundStep @ 0x007620F0. Sweeps along the step; a walkable surface (or the
// pyramid riding onto a low edge) turns the rest of the step up along it, a wall is stepped up or
// slid along. Then the ground is followed down by the distance moved times kPyramidHeight; with nothing
// walkable there, the player falls (CMovement_StartJump(0) in the client).
// `followGround` is false while swimming: the water owns the height, so the sweep only slides us
// sideways and never calls startFalling() (which would report a fall that never happens).
void PlayerController::moveOnGround(glm::vec3& p, const glm::vec2& step, bool followGround) {
    constexpr int kMaxContacts = 5; // the client also gives up after 5 short moves
    glm::vec2 rest = step;
    float rise = 0.0f; // the climb that goes with `rest` along the last walkable contact
    float moved = 0.0f;
    for (int i = 0; i < kMaxContacts && glm::length(rest) > 1e-5f; ++i) {
        const glm::vec3 motion(rest, rise);
        const float length = glm::length(motion);
        const glm::vec3 dir = motion / length;
        const auto hit = sweep(m_convex, p, dir, length, m_triangles);
        if (!hit) {
            p += motion;
            moved += glm::length(rest);
            break;
        }
        p += dir * hit->distance;
        const float done = hit->distance / length;
        moved += glm::length(rest) * done;
        rest *= 1.0f - done;
        const auto& n = hit->normal;
        if (walkable(m_triangles[hit->triangle]) && n.z > 0.05f) {
            rise = -glm::dot(glm::vec2(n), rest) / n.z; // keep the horizontal step, climb along the contact
            continue;
        }
        if (stepUp(p, rest)) {
            moved += glm::length(rest);
            break;
        }
        // A wall: slide along it, horizontally (orig: CMovement_WallSlide @ 0x0075E250).
        const glm::vec2 wall(n);
        if (glm::length(wall) < 1e-4f) break;
        const glm::vec2 w = glm::normalize(wall);
        rest -= glm::dot(rest, w) * w;
        rise = 0.0f;
    }
    if (!followGround) return;
    // Follow the ground down. Standing still still checks that there is ground below.
    const float down = std::max(moved * kPyramidHeight, 0.05f) + kCollisionSkin;
    const auto ground = sweep(m_convex, p, {0.0f, 0.0f, -1.0f}, down, m_triangles);
    if (ground && walkable(m_triangles[ground->triangle]))
        p.z -= ground->distance;
    else
        startFalling();
}

// orig: CMovement_StepUp @ 0x00761B00 - up by the step height, forward, then down onto a walkable
// surface. Like the client, the forward probe reaches at least max(radius, step height *
// kStepProbe), so that the landing is tested with the feet over the step, and only a face-on
// landing on walkable ground counts (not the pyramid resting on the step's edge, which would add
// its own height to the step). The client then climbs over several frames (movement flag
// 0x4000000, start height at +0x88); this moves the frame's step and lets the pyramid ride the
// rest of the way up the edge.
bool PlayerController::stepUp(glm::vec3& p, const glm::vec2& step) const {
    const float length = glm::length(step);
    if (length < 1e-5f) return false;
    const auto up = sweep(m_convex, p, {0.0f, 0.0f, 1.0f}, m_shape.stepHeight, m_triangles);
    const float climb = up ? up->distance : m_shape.stepHeight;
    if (climb < 0.05f) return false;
    const glm::vec3 raised = p + glm::vec3(0.0f, 0.0f, climb);
    const glm::vec3 dir(step / length, 0.0f);
    const float probe = std::max({length, m_shape.radius + kCollisionSkin, m_shape.stepHeight * kStepProbe});
    const auto ahead = sweep(m_convex, raised, dir, probe, m_triangles);
    const float free = ahead ? ahead->distance : probe;
    if (free < 1e-3f) return false;
    const glm::vec3 probed = raised + dir * free;
    const auto land = sweep(m_convex, probed, {0.0f, 0.0f, -1.0f}, climb + kCollisionSkin, m_triangles);
    if (!land || land->normal.z < kWalkableNormalZ || !walkable(m_triangles[land->triangle])) return false;
    if (probed.z - land->distance <= p.z + 1e-3f) return false; // not a step: nothing was climbed
    // Take this frame's step at the raised height and settle down onto whatever is below.
    const glm::vec3 moved = raised + dir * std::min(length, free);
    const auto settle = sweep(m_convex, moved, {0.0f, 0.0f, -1.0f}, climb + kCollisionSkin, m_triangles);
    p = moved - glm::vec3(0.0f, 0.0f, settle ? settle->distance : climb);
    return true;
}

// Jumping and falling: lands on walkable ground while moving down, slides along everything else; a
// ceiling stops the rise.
void PlayerController::moveInAir(glm::vec3& p, glm::vec3 motion) {
    constexpr int kMaxContacts = 4;
    for (int i = 0; i < kMaxContacts; ++i) {
        const float length = glm::length(motion);
        if (length < 1e-5f) break;
        const glm::vec3 dir = motion / length;
        const auto hit = sweep(m_convex, p, dir, length, m_triangles);
        if (!hit) {
            p += motion;
            break;
        }
        p += dir * hit->distance;
        motion = dir * (length - hit->distance);
        const auto& n = hit->normal;
        if (m_verticalSpeed <= 0.0f && n.z > 0.05f && walkable(m_triangles[hit->triangle])) {
            land();
            break;
        }
        motion -= glm::dot(motion, n) * n;
        if (n.z < -0.5f && m_verticalSpeed > 0.0f) m_verticalSpeed = 0.0f;
    }
}

} // namespace ow::world
