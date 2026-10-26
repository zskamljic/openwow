#include "ow/world/player.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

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

void PlayerController::followServerPath(const glm::dvec3& position, float orientation) {
    m_onServerPath = true;
    m_position = position;
    m_orientation = orientation;
    m_airborne = m_jumped = false;
    m_verticalSpeed = 0.0f;
}

void PlayerController::endServerPath() {
    if (!m_onServerPath) return;
    m_onServerPath = false;
    startFalling();
    // A fall from a standstill: no horizontal speed, the jump block's direction the facing, the fall time 0.
    m_airVelocity = glm::vec2(0.0f);
    m_airMotion = {};
    m_fallStartZ = m_position.z;
    m_move.airborne = true;
    m_move.jumped = false;
    m_move.takeoffVelocity = glm::vec2(0.0f);
    m_move.takeoffAngle = m_orientation;
    m_move.airTime = 0.0f;
    m_move.motion = {};
}

void PlayerController::faceToward(float angle) { m_orientation = angle; }

std::optional<StandAnimation> standAnimation(std::uint8_t state, std::uint8_t previous) {
    // orig: 0x0071E1F0. The client's switch on the current state, with the previous one (CGUnit_C +
    // 0x9F8) choosing between the transition and the held animation.
    switch (state) {
    case stand::kStand:
        if (previous == stand::kSit) return StandAnimation{anim::kSitGroundUp, false};
        if (previous == stand::kSleep) return StandAnimation{anim::kSleepUp, false};
        if (previous == stand::kKneel) return StandAnimation{anim::kKneelEnd, false};
        return std::nullopt;
    case stand::kSit:
        // The client also keeps SitGroundDown while it is still playing it (FUN_00717260 == 0x60).
        if (previous == stand::kStand) return StandAnimation{anim::kSitGroundDown, false};
        return StandAnimation{anim::kSitGround, true};
    case stand::kSleep:
        if (previous == stand::kStand) return StandAnimation{anim::kSleepDown, false};
        return StandAnimation{anim::kSleep, true};
    case stand::kSitLowChair: return StandAnimation{anim::kSitChairLow, true};
    case stand::kSitMediumChair: return StandAnimation{anim::kSitChairMed, true};
    case stand::kSitHighChair: return StandAnimation{anim::kSitChairHigh, true};
    case stand::kKneel:
        if (previous == stand::kStand) return StandAnimation{anim::kKneelStart, false};
        return StandAnimation{anim::kKneelLoop, true};
    default: return std::nullopt; // SitChair, Dead (drawn from the health), Submerged
    }
}

std::optional<StandAnimation> StandAnimator::update(std::uint8_t state, bool idle, bool finished) {
    if (!m_state) m_state = state; // first sight: the held animation, as for a unit already sitting
    if (state != *m_state) {
        // A change: the transition from where we were. The previous state is the new one from now on,
        // as in the client, so once the one-shot is done the held animation follows.
        m_transition = standAnimation(state, *m_state);
        // Busy (running off, swinging) the moment passes unseen: the client picks the other animation
        // and still remembers the new state.
        if (m_transition && (m_transition->loop || !idle)) m_transition.reset();
        m_state = state;
    } else if (m_transition && (finished || !idle)) {
        m_transition.reset(); // played out, or something else took over and the moment has passed
    }
    if (!idle) return std::nullopt;
    return m_transition ? m_transition : standAnimation(state, state);
}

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
// The client's limits on the camera pitch at camera+0x120: +-1.5533430 rad, 89 degrees (0x00AD1B4C,
// 0x00AD1B50, read by 0x005FF530; reached in the original with MoveViewDownStart, T-0214).
constexpr float kMaxCameraPitch = 1.5533430f;
// Mouse wheel: yards per step, and the orbit distance range.
constexpr float kZoomPerStep = 1.0f;
constexpr float kMinCameraDistance = 1.5f, kMaxCameraDistance = 35.0f;
// A frame longer than this is simulated as this long (a hitch must not tunnel through walls).
constexpr float kMaxFrameTime = 0.1f;
// How long the JumpStart and JumpEnd one-shots play before Jump / Stand take over.
constexpr float kJumpStartTime = 0.35f, kLandingTime = 0.3f;
// Extra room around the frame's motion when gathering collision triangles.
constexpr float kGatherMargin = 0.5f;
// Water (T-0125). All of these are our values, chosen to look right; the client's own depth test has
// not been found (docs/protocol/movement.md). The wading height is how far the surface may be above
// the feet before we swim instead of walking; the swim depth is how far the body sits below the
// surface, which is what keeps the head out of the water while floating; the bob is the small rise
// and fall at the surface.
constexpr float kWadeHeight = 1.9f;
// ... and the shallower height at which swimming stops. It has to be *below* the swim depth: a
// floating player has their feet kSwimDepth below the surface, which is shallower than the wading
// threshold, so a single threshold would pop them back out of swimming every frame.
constexpr float kUnswimHeight = 0.9f;
constexpr float kSwimDepth = 1.6f;
constexpr float kSwimBobAmplitude = 0.12f, kSwimBobPeriod = 3.2f;
constexpr float kSwimUpSpeed = 3.0f, kSwimDownSpeed = 5.0f;
// The camera's collision (orig: 0x00605D60, docs/re/camera.md). Its pivot never drops below
// kCameraMinHeight above the feet (0x00A1E324, 5/6 yard), and it keeps kCameraMargin from what it
// hit, both above the pivot and along the view (0x00A1E354, 1/9 yard).
constexpr float kCameraMinHeight = 5.0f / 6.0f;
constexpr float kCameraMargin = 1.0f / 9.0f;
// After the ray, the frustum pull-in (0x006059E0): the camera's near clip and field of view as the
// original has them at run time (camera +0x38 and +0x40, read with the hook, T-0214), and the 1.75
// the near-plane rectangle is scaled by for world geometry (0x00A1EA74). It runs only while the
// distance is above 2^-20 (0x009F1224), and the ray only while it is that much beyond the near clip.
constexpr float kCameraNearClip = 0.2f;
constexpr float kCameraFov = std::numbers::pi_v<float> / 2.0f;
constexpr float kCameraFrustumScale = 1.75f;
constexpr float kCameraPullInMin = 0x1p-20f;
// The camera and the water (cameraWaterCollision, on by default): a unit counts as at the surface while
// the water over its feet is at most its height less kCameraWaterLift (0x00A1EA24, 2/9 yard; 0x006049C0),
// and the camera's pivot then stays that much above the water; under it, the pivot stays kCameraMinHeight
// below the surface. Going from one to the other turns the view to 5 degrees down (cameraSurfaceFinalPitch,
// cameraSubmergeFinalPitch) at cameraPitchSmoothSpeed, 45 degrees a second (Camera_Update @ 0x00606F90).
constexpr float kCameraWaterLift = 2.0f / 9.0f;
constexpr float kCameraWaterFinalPitch = -5.0f * std::numbers::pi_v<float> / 180.0f; // ours: negative looks down
constexpr float kCameraPitchSmoothSpeed = 45.0f * std::numbers::pi_v<float> / 180.0f;
// The client's world intersect is a segment test; a cube this small is our ray.
constexpr float kRaySize = 0.001f;

// Pulls `length` in to a hit along a probe, keeping `margin` from it, as the client does: only when the
// hit shortened the probe (by at least kAngleEpsilon, 2^-22: Math_FloatsDiffer @ 0x00482900), and never
// below `floor`.
float pulledIn(float length, float shortened, float margin, float floor) {
    constexpr float kAngleEpsilon = 0x1p-22f;
    shortened = std::min(shortened, length);
    if (std::abs(shortened - length) < kAngleEpsilon) {
        return length;
    }
    return std::max(shortened - margin, floor);
}
float pulledIn(float length, const std::optional<SweepHit>& hit, float margin, float floor) {
    return hit.has_value() ? pulledIn(length, hit->distance, margin, floor) : length;
}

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
        updateMoveState(in, {}, glm::vec2(0.0f), false, false, dt);
        // No updateAnimation() call: the death pose stays until we are back on our feet.
        updateCombat(dt);
        return;
    }
    // On a server spline the server moves us: no keys, just the run (the app places us every frame).
    if (m_onServerPath) {
        updateMoveState({}, {}, glm::vec2(0.0f), false, false, dt);
        m_animation = anim::kRun;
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
    const bool moving = fwd != 0.0f || side != 0.0f;

    const bool wasAirborne = m_airborne;
    m_stateTime += dt;
    if (!m_airborne && in.jump) {
        m_airborne = m_jumped = true;
        m_verticalSpeed = kJumpVelocity;
        m_stateTime = 0.0f;
    }
    // Wading slows the step itself, so the slower move still goes through the collision sweep.
    glm::vec2 velocity = groundVelocity(fwd, side, in.walk) * updateSwim(dt, in);
    const MoveState::Motion keys{fwd > 0.0f, fwd < 0.0f, side > 0.0f, side < 0.0f};
    // In the air the take-off's velocity carries on: keys only turn the facing, except that a standing
    // jump's first key starts it moving at once, at walk speed (CMovement 0x00988A20 / 0x00988B00 with
    // nothing moving: the direction is recomputed and the speed is FUN_00987570(1)).
    bool airStart = false;
    if (wasAirborne && m_airborne) {
        if (m_airMotion == MoveState::Motion{} && moving) {
            m_airMotion = keys;
            m_airVelocity = groundVelocity(fwd, side, true);
            airStart = true;
        }
        velocity = m_airVelocity;
    }
    const double startZ = m_position.z; // the client's fall start (CMovement_BeginFall copies the position)
    move(dt, velocity * dt, collide);
    updateCameraWater(dt, in);
    if (!wasAirborne && m_airborne) { // jumped, or walked off a ledge in move()
        m_airVelocity = velocity;
        m_airMotion = keys;
        m_fallStartZ = startZ;
    }
    updateMoveState(in, keys, velocity, wasAirborne, airStart, dt);
    updateSwimAnimation(fwd, side, moving);
    const bool idle = !m_airborne && !moving && !swimming() && !m_spellAnimation;
    m_standAnimation = m_stand.update(m_standState, idle, m_animationFinished);
    if (!swimming()) updateAnimation(fwd, side, moving, in.walk);
    updateCombat(dt);
}

// Water. We ask the terrain for the surface under the character and then:
//   - deeper than kWadeHeight above the feet: we swim, with gravity off, Space rising and the crouch
//     key sinking, and staying at our depth with neither; near the surface the body settles kSwimDepth
//     below it (so the head is out of it), with a small bob. The motion itself is move()'s swept swim step, so the
//     lake bed and the walls stop it;
//   - shallower: we wade - walking as usual, slowed a little with the water over our legs;
//   - no liquid under us: nothing changes.
// The state machine and its thresholds are ours; the client's swim *motion* is CMovement_SwimStep.
// The swim bits the movement packets need are set here too (MoveState), pitch included: looking up
// while swimming pitches the character up, which is a packet of its own (0x0BF / 0x0C0 / 0x0C1).
float PlayerController::updateSwim(float dt, PlayerInput& in) {
    m_swimTime += dt;
    m_liquidHeight = m_liquid ? m_liquid({m_position.x, m_position.y}) : std::nullopt;
    const float depth = m_liquidHeight ? *m_liquidHeight - static_cast<float>(m_position.z) : 0.0f;

    if (m_liquidHeight && depth > (swimming() ? kUnswimHeight : kWadeHeight)) {
        const float surface = *m_liquidHeight;
        // "At the surface" means the body is at its floating depth, so the head is out of the water. The
        // settling stops exactly there, so the test needs a little slack or the state flips on rounding.
        const bool atSurface = static_cast<float>(m_position.z) > surface - kSwimDepth * 1.25f;
        m_swim = atSurface ? SwimState::Surface : SwimState::Under;
        // Downward positive, like the packets and like the jump speed the client sends.
        const bool rise = in.jump, sink = in.sink;
        m_verticalSpeed = (rise ? -kSwimUpSpeed : 0.0f) + (sink ? kSwimDownSpeed : 0.0f);
        // With neither key held we stay at our depth: the client's swim step moves vertically only for
        // the ascend/descend/pitch flags (CMovement_SwimStep has no buoyancy). Only at the surface do we
        // settle onto the floating depth, which keeps the head out of the water. Downward is positive,
        // so rising towards the surface is negative here.
        if (!rise && !sink && atSurface)
            m_verticalSpeed = std::clamp(-(surface - kSwimDepth - static_cast<float>(m_position.z)) / dt, -kSwimUpSpeed,
                                         kSwimUpSpeed);
        m_swimBob = atSurface
                        ? kSwimBobAmplitude * std::sin(2.0f * std::numbers::pi_v<float> * m_swimTime / kSwimBobPeriod)
                        : 0.0f;
        // Never rise above the floating depth. Higher, the water over the feet drops below kUnswimHeight,
        // swimming ends, and the held Space turns into a jump out of open water (seen live, T-0155).
        const float highest = surface - kSwimDepth + m_swimBob;
        if (m_verticalSpeed < 0.0f)
            m_verticalSpeed = std::max(m_verticalSpeed, -(highest - static_cast<float>(m_position.z)) / dt);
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
        return 1.0f;
    }

    // Liquid somewhere under us is not wading: on a bridge 15 yards above a lake we are on land.
    m_swim = m_liquidHeight && depth > 0.0f ? SwimState::Wade : SwimState::Land;
    m_swimBob = 0.0f;
    m_move.swimming = m_move.swimBackward = false;
    m_move.rising = m_move.sinking = m_move.pitchUp = m_move.pitchDown = false;
    // Wading: the deeper it is, the slower (our curve; the client also slows a wading character).
    if (m_liquidHeight && depth > 0.5f) return std::clamp(1.0f - (depth - 0.5f) / kWadeHeight * 0.5f, 0.5f, 1.0f);
    return 1.0f;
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
        m_standAnimation.reset();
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
    // While swimming there is no gravity and no ground to follow: one swept move along the frame's
    // whole motion, horizontal and vertical (updateSwim's speed, downward positive), as the client's
    // CMovement_SwimStep does. Where nothing is loaded yet we keep our depth.
    if (swimming()) {
        const float dz = -m_verticalSpeed * dt;
        m_triangles.clear();
        glm::vec3 p(0.0f);
        if (collide(m_position, {-reach, -reach, std::min(dz, 0.0f) - kGatherMargin},
                    {reach, reach, m_shape.height + std::max(dz, 0.0f) + kGatherMargin}, m_triangles))
            moveSwimming(p, glm::vec3(step, dz));
        else
            p = glm::vec3(step, 0.0f);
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

// Movement state for the network layer. `airStart`: a standing jump's first key started the motion this
// frame (the take-off direction and speed change; the fall time runs on, as in the original's capture).
void PlayerController::updateMoveState(const PlayerInput& in, const MoveState::Motion& keys, const glm::vec2& velocity,
                                       bool wasAirborne, bool airStart, float dt) {
    m_move.forward = keys.forward;
    m_move.backward = keys.backward;
    m_move.strafeLeft = keys.strafeLeft;
    m_move.strafeRight = keys.strafeRight;
    const bool moving = keys != MoveState::Motion{};
    m_move.turnLeft = !in.steer && in.turnLeft && !in.turnRight;
    m_move.turnRight = !in.steer && in.turnRight && !in.turnLeft;
    m_move.walking = in.walk;
    if (m_airborne && (!wasAirborne || airStart)) {
        m_move.takeoffVelocity = velocity;
        m_move.takeoffAngle = moving ? std::atan2(velocity.y, velocity.x) : m_orientation;
        if (!airStart) m_move.airTime = 0.0f;
    }
    if (wasAirborne) m_move.airTime += dt; // includes the landing frame; kept after landing (the last fall's time)
    m_move.airborne = m_airborne;
    m_move.jumped = m_airborne && m_jumped;
    m_move.motion = m_airborne ? m_airMotion : keys;
    constexpr float kFallingFarTime = 0.5f;       // orig: 500 ms (0x1F4) for a fall without a jump
    constexpr double kFallingFarDrop = 1.0 / 9.0; // orig: 0x00A1EA9C, below the jump's start
    m_move.fallingFar = m_airborne && (m_move.fallingFar || (m_jumped ? m_position.z < m_fallStartZ - kFallingFarDrop
                                                                      : m_move.airTime >= kFallingFarTime));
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
    } else if (m_spellAnimation) {
        m_animation = *m_spellAnimation;
    } else {
        m_animation = m_standAnimation ? m_standAnimation->animation : anim::kStand;
    }
}

// orig: FUN_006049C0 (the state) and Camera_Update @ 0x00606F90 (the turn). The client keeps the
// state on a unit that has a liquid level; above the water (on a bridge) it has none, which is what
// a negative depth stands for here (docs/re/camera.md).
PlayerController::CameraWater PlayerController::cameraWater() const {
    if (!m_liquidHeight.has_value()) {
        return CameraWater::None;
    }
    const float depth = *m_liquidHeight - static_cast<float>(m_position.z);
    if (depth < 0.0f) {
        return CameraWater::None;
    }
    return depth <= m_shape.height - kCameraWaterLift ? CameraWater::Surface : CameraWater::Submerged;
}

void PlayerController::updateCameraWater(float dt, const PlayerInput& in) {
    const CameraWater now = cameraWater();
    if ((m_cameraWater == CameraWater::Submerged && now == CameraWater::Surface) ||
        (m_cameraWater == CameraWater::Surface && now == CameraWater::Submerged)) {
        m_cameraPitchTarget = kCameraWaterFinalPitch;
    }
    m_cameraWater = now;
    if (in.lookY != 0.0f) {
        m_cameraPitchTarget.reset(); // the mouse takes the view back
    }
    if (m_cameraPitchTarget.has_value()) {
        const float step = kCameraPitchSmoothSpeed * dt;
        const float left = *m_cameraPitchTarget - m_cameraPitch;
        if (std::abs(left) <= step) {
            m_cameraPitch = *m_cameraPitchTarget;
            m_cameraPitchTarget.reset();
        } else {
            m_cameraPitch += std::copysign(step, left);
        }
    }
}

void PlayerController::setCameraPitch(float pitch) {
    m_cameraPitch = std::clamp(pitch, -kMaxCameraPitch, kMaxCameraPitch);
    m_cameraPitchTarget.reset();
}

// orig: the camera's collision @ 0x00605D60 (docs/re/camera.md). First a ray up from kCameraMinHeight to
// the pivot lowers the pivot under a low ceiling; then the camera is pulled in along the view: a ray,
// then the frustum test, then 1/9 yard more if either moved it. Water stops all three, from either side,
// and moves the pivot's bounds while the unit is in it.
Camera PlayerController::camera(const CollisionFn& collide) {
    Camera cam;
    cam.yaw = m_cameraYaw;
    cam.pitch = m_cameraPitch;
    const float height = std::max(eyeHeight, kCameraMinHeight);
    // Where the ray up starts and how high the pivot may go: in the water these follow the surface.
    float start = kCameraMinHeight;
    float bound = height;
    const float depth = m_liquidHeight.has_value() ? *m_liquidHeight - static_cast<float>(m_position.z) : 0.0f;
    if (m_cameraWater == CameraWater::Surface) {
        start = depth + kCameraWaterLift;
        bound = std::max(bound, start);
    } else if (m_cameraWater == CameraWater::Submerged) {
        bound = std::max(depth - kCameraMinHeight, kCameraMinHeight);
    }
    const glm::vec3 back = -cam.forward();
    const glm::vec3 end = back * cameraDistance;
    const glm::vec3 up(0.0f, 0.0f, std::max(height, bound));
    const glm::vec3 lo = glm::min(glm::min(end, glm::vec3(0.0f)), glm::vec3(0.0f, 0.0f, start)) - 1.0f;
    const glm::vec3 hi = glm::max(end + up, up) + 1.0f;
    m_triangles.clear();
    collide(m_position, lo, hi, m_triangles);
    m_waterTriangles.clear();
    if (m_liquidTriangles) {
        m_liquidTriangles(m_position, lo, hi, m_waterTriangles);
        // The client's liquid test is two-sided (FUN_009836B0) and our sweep is not: both windings.
        const std::size_t count = m_waterTriangles.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto& t = m_waterTriangles[i];
            if (const auto flipped = CollisionTriangle::make(t.v[0], t.v[2], t.v[1])) {
                m_waterTriangles.push_back(*flipped);
            }
        }
    }
    static const ConvexShape ray = ConvexShape::cube(kRaySize);
    const auto probe = [&](const glm::vec3& from, const glm::vec3& direction, float length) {
        auto hit = sweep(ray, from, direction, length, m_triangles);
        if (const auto water = sweep(ray, from, direction, length, m_waterTriangles)) {
            if (!hit.has_value() || water->distance < hit->distance) {
                hit = water;
            }
        }
        return hit;
    };

    const float rise = std::max(height - start, kCameraMargin);
    const auto ceiling = probe(glm::vec3(0.0f, 0.0f, start), glm::vec3(0.0f, 0.0f, 1.0f), rise);
    const float pivot = std::clamp(start + pulledIn(rise, ceiling, kCameraMargin, kCameraMargin), start, bound);

    const glm::vec3 from(0.0f, 0.0f, pivot);
    float distance = cameraDistance;
    if (cameraDistance - kCameraNearClip > kCameraPullInMin) {
        if (const auto hit = probe(from, back, cameraDistance)) {
            distance = std::min(hit->distance, distance);
        }
        if (distance > kCameraPullInMin) {
            const std::array passes{
                FrustumPass{.scale = 1.0f, .triangles = m_waterTriangles},
                FrustumPass{.scale = kCameraFrustumScale, .triangles = m_triangles},
            };
            distance = frustumPullIn(from + back * distance, from, distance,
                                     cameraNearPlane(kCameraNearClip, kCameraFov, m_cameraAspect), passes)
                           .distance;
        }
        distance = pulledIn(cameraDistance, distance, kCameraMargin, 0.0f);
    }
    glm::vec3 eye = from + back * distance;
    // orig: 0x006061D0. The camera never sits within kCameraWaterLift of a water surface: one that close
    // above or below it moves it that far to the far side of its own position, and a frustum test of
    // the world from there puts it back on the view if anything is in the way.
    if (distance > 0.0f && !m_waterTriangles.empty()) {
        const glm::vec3 top = eye + glm::vec3(0.0f, 0.0f, kCameraWaterLift);
        if (const auto hit = sweep(ray, top, glm::vec3(0.0f, 0.0f, -1.0f), 2.0f * kCameraWaterLift, m_waterTriangles)) {
            // The surface's height under the camera, from the plane of the triangle hit (exact, where the
            // sweep's distance stops a skin short).
            const auto& t = m_waterTriangles[hit->triangle];
            const float surface =
                t.v[0].z - (t.normal.x * (eye.x - t.v[0].x) + t.normal.y * (eye.y - t.v[0].y)) / t.normal.z;
            eye.z = surface >= eye.z ? surface - kCameraWaterLift : surface + kCameraWaterLift;
            const std::array passes{FrustumPass{.scale = kCameraFrustumScale, .triangles = m_triangles}};
            const auto again = frustumPullIn(eye, from, distance,
                                             cameraNearPlane(kCameraNearClip, kCameraFov, m_cameraAspect), passes);
            if (again.touched) {
                eye = from + back * again.distance;
            }
        }
    }
    cam.position = m_position + glm::dvec3(eye);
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
void PlayerController::moveOnGround(glm::vec3& p, const glm::vec2& step) {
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

// orig: CMovement_SwimStep @ 0x00760B40. Sweeps along the motion; at a contact it slides the rest
// along the contact plane and pushes off it by 0.001 (0x009E1134), and gives up after five contacts
// (the client then starts a fall, which swimming turns straight back into a swim). The lake bed is
// such a contact: diving onto it slides along it instead of going through.
void PlayerController::moveSwimming(glm::vec3& p, glm::vec3 motion) const {
    constexpr int kMaxContacts = 5;
    constexpr float kPushOff = 0.001f;
    for (int i = 0; i < kMaxContacts; ++i) {
        const float length = glm::length(motion);
        if (length < 1e-6f) break;
        const glm::vec3 dir = motion / length;
        const auto hit = sweep(m_convex, p, dir, length, m_triangles);
        if (!hit) {
            p += motion;
            break;
        }
        p += dir * hit->distance;
        const glm::vec3 rest = dir * (length - hit->distance);
        const auto& n = hit->normal;
        motion = rest - glm::dot(rest, n) * n + n * kPushOff;
    }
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
