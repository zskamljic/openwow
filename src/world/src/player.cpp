#include "ow/world/player.hpp"

#include "ow/db/dbc_schemas.hpp"
#include "ow/world/equipment.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <span>

namespace ow::world {

namespace {

// Item.dbc's class 2 is "Weapon"; the subclasses below are ItemSubClass.dbc's weapon rows
// (verified with `owtool dbc dump ItemSubClass`). The byte values and the animation ids are
// FUN_00755130's switch cases (docs/protocol/combat.md, T-0459).
constexpr std::array<std::uint8_t, 5> kOneHandSubclasses{0, 4, 7, 11, 14}; // axe, mace, sword, exotic, misc
constexpr std::array<std::uint8_t, 4> kTwoHandSubclasses{1, 5, 8, 12};     // axe, mace, sword, exotic
constexpr std::array<std::uint8_t, 4> kLongReachSubclasses{6, 10, 17, 20}; // polearm, staff, spear, fishing pole
constexpr std::uint8_t kPierceSubclass = 15;                               // dagger

template <class T, std::size_t N> bool contains(const std::array<T, N>& values, T value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

} // namespace

std::pair<std::uint16_t, std::uint16_t> meleeSwingAnimations(const Equipment& equipment,
                                                             core::FunctionRef<std::uint16_t(std::uint16_t)> play) {
    using EquipmentSlot::MainHand;
    using EquipmentSlot::OffHand;

    std::uint16_t main = anim::kAttackUnarmed;
    if (equipment.itemClass(MainHand) == db::schema::ItemClass::kWeaponId) {
        const auto sub = equipment.itemSubclass(MainHand);
        if (contains(kOneHandSubclasses, sub)) {
            main = anim::kAttack1;
        } else if (contains(kTwoHandSubclasses, sub)) {
            // The original tests the off-hand *item* (vtable +0x12C(1)), not its type: a two-hander
            // is swung one-handed while anything occupies the other hand.
            main = equipment.itemClass(OffHand) != 0 ? anim::kAttack1 : anim::kAttack2;
        } else if (contains(kLongReachSubclasses, sub)) {
            main = anim::kAttack2HL;
        } else if (sub == kPierceSubclass) {
            main = anim::kAttackPierce;
        }
    }
    std::uint16_t off = anim::kAttackUnarmedOff;
    if (equipment.itemClass(OffHand) == db::schema::ItemClass::kWeaponId) {
        off = equipment.itemSubclass(OffHand) == kPierceSubclass ? anim::kAttackOffPierce : anim::kAttackOff;
    }
    return {play(main), play(off)};
}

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
    ++m_teleports;
}

void PlayerController::carry(const glm::dvec3& position, float orientation) {
    m_position = position;
    // The camera turns with us: our camera yaw is a world angle, and mouse steering sets the facing from it.
    m_cameraYaw += orientation - m_orientation;
    m_orientation = orientation;
}

void PlayerController::followServerPath(const glm::dvec3& position, float orientation) {
    m_onServerPath = true;
    m_position = position;
    m_orientation = orientation;
    m_airborne = m_jumped = false;
    m_verticalSpeed = 0.0f;
}

void PlayerController::endServerPath() {
    if (!m_onServerPath) {
        return;
    }
    m_onServerPath = false;
    startFalling();
    // A fall from a standstill: no horizontal speed, the jump block's direction the facing, the fall time 0.
    m_airVelocity = glm::vec2(0.0f);
    m_airMotion = {};
    beginFall(m_position.z);
    m_move.airborne = true;
    m_move.jumped = false;
    m_move.takeoffVelocity = glm::vec2(0.0f);
    m_move.takeoffAngle = m_orientation;
    m_move.airTime = 0.0f;
    m_move.motion = {};
}

void PlayerController::knockBack(glm::vec2 direction, float horizontalSpeed, float verticalSpeed) {
    // orig FUN_006E9FF0: CMovement_StopSwim / CMovement_StopFlying, then CMovement_StartJump(verticalSpeed) with
    // the packet's direction (+0x70/+0x74) and speed (+0x8C), and Forward set, Backward cleared.
    if (m_swim == SwimState::Surface || m_swim == SwimState::Under) {
        m_swim = SwimState::Land;
    }
    m_flying = false;
    m_onServerPath = false;
    m_airborne = m_jumped = true;
    m_verticalSpeed = -verticalSpeed; // ours is upward positive
    m_stateTime = 0.0f;
    m_airVelocity = direction * horizontalSpeed;
    m_airMotion = MoveState::Motion{.forward = true};
    beginFall(m_position.z);
    m_move.airborne = m_move.jumped = true;
    m_move.swimming = m_move.flying = false;
    m_move.rising = m_move.sinking = false;
    m_move.fallingFar = false;
    m_move.takeoffVelocity = m_airVelocity;
    m_move.takeoffAngle = std::atan2(direction.y, direction.x);
    m_move.launch = MoveState::Launch{
        .zSpeed = verticalSpeed,
        .cosAngle = direction.x,
        .sinAngle = direction.y,
        .xySpeed = horizontalSpeed,
    };
    m_move.airTime = 0.0f;
    m_move.motion = m_airMotion;
}

void PlayerController::faceToward(float angle) { m_orientation = angle; }

std::optional<StandAnimation> standAnimation(std::uint8_t state, std::uint8_t previous) {
    // orig: 0x0071E1F0. The client's switch on the current state, with the previous one (CGUnit_C +
    // 0x9F8) choosing between the transition and the held animation.
    switch (state) {
    case stand::kStand:
        if (previous == stand::kSit) {
            return StandAnimation{.animation = anim::kSitGroundUp, .loop = false};
        }
        if (previous == stand::kSleep) {
            return StandAnimation{.animation = anim::kSleepUp, .loop = false};
        }
        if (previous == stand::kKneel) {
            return StandAnimation{.animation = anim::kKneelEnd, .loop = false};
        }
        return std::nullopt;
    case stand::kSit:
        // The client also keeps SitGroundDown while it is still playing it (FUN_00717260 == 0x60).
        if (previous == stand::kStand) {
            return StandAnimation{.animation = anim::kSitGroundDown, .loop = false};
        }
        return StandAnimation{.animation = anim::kSitGround, .loop = true};
    case stand::kSleep:
        if (previous == stand::kStand) {
            return StandAnimation{.animation = anim::kSleepDown, .loop = false};
        }
        return StandAnimation{.animation = anim::kSleep, .loop = true};
    case stand::kSitLowChair: return StandAnimation{.animation = anim::kSitChairLow, .loop = true};
    case stand::kSitMediumChair: return StandAnimation{.animation = anim::kSitChairMed, .loop = true};
    case stand::kSitHighChair: return StandAnimation{.animation = anim::kSitChairHigh, .loop = true};
    case stand::kKneel:
        if (previous == stand::kStand) {
            return StandAnimation{.animation = anim::kKneelStart, .loop = false};
        }
        return StandAnimation{.animation = anim::kKneelLoop, .loop = true};
    default: return std::nullopt; // SitChair, Dead (drawn from the health), Submerged
    }
}

std::optional<StandAnimation> StandAnimator::update(std::uint8_t state, bool idle, bool finished) {
    if (!m_state) {
        m_state = state; // first sight: the held animation, as for a unit already sitting
    }
    if (state != *m_state) {
        // A change: the transition from where we were. The previous state is the new one from now on,
        // as in the client, so once the one-shot is done the held animation follows.
        m_transition = standAnimation(state, *m_state);
        // Busy (running off, swinging) the moment passes unseen: the client picks the other animation
        // and still remembers the new state.
        if (m_transition && (m_transition->loop || !idle)) {
            m_transition.reset();
        }
        m_state = state;
    } else if (m_transition && (finished || !idle)) {
        m_transition.reset(); // played out, or something else took over and the moment has passed
    }
    if (!idle) {
        return std::nullopt;
    }
    return m_transition ? m_transition : standAnimation(state, state);
}

void PlayerController::setCombat(bool attacking, std::uint32_t intervalMs, std::uint16_t mainSwing,
                                 std::uint16_t offSwing, std::optional<bool> offhand) {
    const std::array<std::uint16_t, 2> pair{mainSwing, offSwing};
    const bool changed = attacking != m_combat || pair != m_swingPair;
    m_combat = attacking;
    m_swingPair = pair;
    // A state update arrives for each swing; it changes only the hand, never the clock. Requeueing
    // on every frame would make us swing every frame, so leave the timer alone unless the fight or
    // the weapon (and hence the animations) changed.
    m_swingHand = offhand;
    if (!changed) {
        if (attacking) {
            m_swingNext = m_swingPair[m_swingHand.value_or(m_swingFallbackOffhand) ? 1 : 0];
        }
        return;
    }
    const bool firstOffhand = offhand.value_or(false);
    m_swingNext = m_swingPair[firstOffhand ? 1 : 0]; // the first swing played is this hand's
    m_swingAnim = m_swingPair[firstOffhand ? 0 : 1];
    m_swingFallbackOffhand = firstOffhand;
    if (!attacking) {
        m_nextSwing = m_swingHold = 0.0f;
        return;
    }
    // 2 s is the client's default attack time for a fresh character; keep the value in a sane
    // range so a zero or silly field cannot make us swing every frame or never.
    m_swingInterval = std::clamp(static_cast<float>(intervalMs) / 1000.0f, 0.5f, 10.0f);
    m_nextSwing = 0.0f; // the first swing comes at once, as in the client
}

void PlayerController::setShape(const UnitShape& shape) {
    m_shape = shape;
    m_convex = ConvexShape::unit(shape);
    m_swimConvex = swimShape(shape);
}

namespace {

// No keys and no key motion, for the move state of a dead or server-moved player (named values:
// readability-trailing-comma misreads a `{}` argument before a comma).
const PlayerInput kNoKeys{};
const MoveState::Motion kNoMotion{};

// Mouse look: radians per pixel of mouse movement, and how far the camera may pitch up or down.
constexpr float kMouseRadiansPerPixel = 0.005f;
// The client's limits on the camera pitch at camera+0x120: +-1.5533430 rad, 89 degrees (0x00AD1B4C,
// 0x00AD1B50, read by 0x005FF530; reached in the original with MoveViewDownStart, T-0214).
constexpr float kMaxCameraPitch = 1.5533430f;
// Mouse wheel: yards per step, and the orbit distance range.
constexpr float kZoomPerStep = 1.0f;
constexpr float kMinCameraDistance = 1.5f, kMaxCameraDistance = 35.0f;
// orig: CMovement_Update @ 0x006F09F0 (docs/re/collision.md "Whole milliseconds") moves a unit at most 250 ms (0xFA)
// a frame and drops the rest: it advances its last time past them. (CMovement_UpdateStepped 0x006EA550, which goes on
// in further 250 ms steps, is for other units' move packets.)
constexpr std::uint32_t kMaxFrameMs = 250;
// How long the JumpStart and JumpEnd one-shots play before Jump / Stand take over.
constexpr float kJumpStartTime = 0.35f, kLandingTime = 0.3f;
// Extra room around the frame's motion when gathering collision triangles.
constexpr float kGatherMargin = 0.5f;
constexpr float kHoverRate = 3.5f; // yards/s: how fast a hover closes on its height (orig: 0x00A37F90)
// Water. The client's swim test (0x00730D10, T-0236): with depth = the liquid's level above the feet, a unit starts
// swimming when depth > its height (+0x854, the collision height) times kSwimStart (0x009E9EE4) and stops when depth
// falls below that less kSwimStop (0x00A3F854). For a human (2.031) that is 1.523 and 1.495. A swimmer has no
// floating depth: it stays where swimming started (T-0319: the original idled 4 s at 54.56 after falling back into
// Lake Everstill, and 3 s at 54.09 after rising there; the surface is a ceiling 0.75 H under it, moveSwimming).
constexpr float kSwimStart = 0.75f;
constexpr float kSwimStop = 1.0f / 36.0f;
// Within this of the ceiling, rising jumps out (CGUnit_C_UpdateSwimState 0x00730D10, 0x00A12098).
constexpr float kSwimJumpDepth = 1.0f / 3.0f;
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
// cameraDive (on by default) and its dead zones, in our sign (positive looks up): at the surface a view less
// than cameraSubmergePitch (18 degrees) down keeps the swim level, and under water one less than
// cameraSurfacePitch (0: no zone) up does (0x006023D0, Camera_Update @ 0x00606F90; docs/re/camera.md).
constexpr float kCameraSubmergePitch = -18.0f * std::numbers::pi_v<float> / 180.0f;
constexpr float kCameraSurfacePitch = 0.0f;

// The client's float tolerances: 2^-22 (Math_FloatsDiffer @ 0x00482900) and 2^-20 (0x009F1224).
constexpr float kAngleEpsilon = 0x1p-22f;
constexpr float kMoveEpsilon = 0x1p-20f;

// FallMove 0x007614FA: from the second contact on, a slide that has carried the unit further than both the frame's
// own horizontal motion and 1.18666613 times its vertical motion lands it (0x00A37F84, bytes ad e4 97 3f).
bool slideCarriedTooFar(int contact, const glm::vec2& frameStart, const glm::vec2& at, const glm::vec2& next,
                        float startHorizontal, float startVertical) {
    if (contact == 0) {
        return false;
    }
    const glm::vec2 displaced = at - frameStart + next;
    const float distance2 = glm::dot(displaced, displaced);
    const float horizontal = startHorizontal + kCameraPullInMin;
    const float vertical = startVertical * 1.18666613f;
    return distance2 > horizontal * horizontal && distance2 > vertical * vertical;
}

constexpr float kFallTerminalSpeed = 60.1480026f; // 0x00B2D9E8 (0x00B2D9EC, 7, with MovementFlags 0x20000000)

// A length as the client takes one: the squares summed on the x87 stack, the root stored as a float.
float wideLength(const glm::vec3& v) {
    return static_cast<float>(std::sqrt((static_cast<double>(v.x) * v.x) + (static_cast<double>(v.y) * v.y) +
                                        (static_cast<double>(v.z) * v.z)));
}
float wideLength(const glm::vec2& v) {
    return static_cast<float>(std::sqrt((static_cast<double>(v.x) * v.x) + (static_cast<double>(v.y) * v.y)));
}

// orig: FUN_00986F00 @ 0x00986F00: how far a fall that started with vertical speed `zSpeed` (downward positive,
// capped by the terminal speed) has dropped after `seconds`: (g/2 t + v) t, at the terminal speed once it is reached.
// The sums run on the x87 stack; the constants are the client's floats (g 0x00A32F74, g/2 0x00AA33AC).
double fallDrop(float seconds, float zSpeed) {
    constexpr double kG = PlayerController::kGravity;
    constexpr double kHalfG = PlayerController::kGravity * 0.5f;
    constexpr double kTerminal = kFallTerminalSpeed;
    const double v = std::min(static_cast<double>(zSpeed), kTerminal);
    const double t = seconds;
    if ((kG * t) + v >= kTerminal) {
        const double toTerminal = (kTerminal - v) * static_cast<double>(1.0f / PlayerController::kGravity);
        return (((kHalfG * toTerminal) + v) * toTerminal) + ((t - toTerminal) * kTerminal);
    }
    return ((t * kHalfG) + v) * t;
}

// orig: FUN_00988220 @ 0x00988220: the time a fall from rest takes to drop `drop`, at most terminal speed.
float fallTimeFromRest(float drop) {
    constexpr float kGravity = PlayerController::kGravity;
    const float terminalDrop = (1.0f / kGravity) * kFallTerminalSpeed * kFallTerminalSpeed * 0.5f;
    if (terminalDrop <= drop) {
        return ((1.0f / kGravity) * kFallTerminalSpeed) + ((drop - terminalDrop) / kFallTerminalSpeed);
    }
    if (drop <= 0.0f) {
        return 0.0f;
    }
    return std::sqrt(drop * (2.0f / kGravity));
}

// orig: CMovement_FallTimeFromDrop @ 0x00988280: the fall time at which a fall that started with vertical speed
// `zSpeed` (downward positive, CMovement +0xB8, capped by the terminal speed) has dropped `drop` below its start
// (+0x84): drop = zSpeed t + g/2 t^2. `rising`: the earlier root while it is not negative (the way up of a jump);
// otherwise the later one, which past the terminal speed goes on at that speed.
float fallTimeFromDrop(float drop, float zSpeed, bool rising) {
    constexpr float kGravity = PlayerController::kGravity;
    const float v = std::min(zSpeed, kFallTerminalSpeed);
    if (std::abs(v) < kAngleEpsilon) {
        return fallTimeFromRest(drop);
    }
    const float inside = (v * v) + (2.0f * kGravity * drop);
    const float root = inside > 0.0f ? std::sqrt(inside) : 0.0f;
    const float up = (-v - root) / kGravity;
    if (rising && up >= 0.0f) {
        return up;
    }
    float down = (root - v) / kGravity;
    const float atTerminal = (kFallTerminalSpeed - v) / kGravity;
    if (down > atTerminal) {
        const float dropAtTerminal = (v * atTerminal) + (kGravity * 0.5f * atTerminal * atTerminal);
        down = atTerminal + ((drop - dropAtTerminal) / kFallTerminalSpeed);
    }
    return down;
}

// Pulls `length` in to a hit along a probe, keeping `margin` from it, as the client does: only when the
// hit shortened the probe (by at least kAngleEpsilon, 2^-22: Math_FloatsDiffer @ 0x00482900), and never
// below `floor`.
float pulledIn(float length, float shortened, float margin, float floor) {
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

// Attacking something out of reach: face it and close the distance (the client does the same;
// the server refuses the swing with SMSG_ATTACKSWING_NOTINRANGE until we are close enough).
// Driven by the target alone, not by the server having accepted the attack: that is the one
// thing that cannot happen until we are in reach.
void PlayerController::chaseCombatTarget(const glm::dvec3& target, PlayerInput& in) {
    const glm::dvec3 to = target - m_position;
    const float distance = std::hypot(static_cast<float>(to.x), static_cast<float>(to.y));
    if (distance > kMeleeReach) {
        m_orientation = std::atan2(static_cast<float>(to.y), static_cast<float>(to.x));
        in.forward = true;
        in.backward = in.turnLeft = in.turnRight = false;
        in.strafeLeft = in.strafeRight = false;
    }
}

// Flying (T-0203): with canFly the jump key takes off (CMovement_StartFlying 0x00989890 clears Falling and sets
// Flying) and then ascends; losing canFly in the air ends the flight in a fall.
void PlayerController::updateFlying(const PlayerInput& in) {
    if (m_flying && !canFly) {
        m_flying = false;
        m_airborne = true;
        m_jumped = false;
        m_verticalSpeed = 0.0f;
        m_stateTime = 0.0f;
        beginFall(m_position.z); // the fall's clock starts here (CMovement_StartJump(0) sets +0x84, +0xB8, +0x80)
    } else if (!m_flying && canFly && in.jump && !swimming()) {
        m_flying = true;
        m_airborne = m_jumped = false;
        m_verticalSpeed = 0.0f;
    }
}

// orig: World_UpdateUnits @ 0x006F1490 (docs/re/collision.md "Whole milliseconds"): each frame the client moves its
// units by OsGetAsyncTimeMs() less the last frame's, whole milliseconds (15, 16 or 17 at 60 fps), and nothing when
// that is 0. Our frames come in seconds, so they run a microsecond clock whose whole milliseconds step the frame; the
// fraction carries over to the next.
std::uint32_t PlayerController::advanceClock(float frameSeconds) {
    m_clockUs += std::llround(static_cast<double>(std::max(frameSeconds, 0.0f)) * 1e6);
    const auto nowMs = static_cast<std::uint32_t>(m_clockUs / 1000); // wraps as the client's 32-bit clock does
    const std::uint32_t ms = std::min(nowMs - m_nowMs, kMaxFrameMs);
    m_nowMs = nowMs;
    return ms;
}

// orig: CMovement_MoveFrame @ 0x006EAC40 (docs/re/collision.md "Whole milliseconds"): CMovement_ExecuteMove ends with
// the step that lands, returning the milliseconds the fall used (CMovement_FallMove 0x007612B0 rounds its seconds to
// nearest), and the frame's rest is moved from where it landed: the keys' motion for those milliseconds, its
// collision gathered afresh, as a ground step.
void PlayerController::moveAfterLanding(std::uint32_t frameMs, const glm::vec2& keyVelocity,
                                        const CollisionFn& collide) {
    if (m_landedAfter < 0.0f || m_airborne) {
        return;
    }
    const auto usedMs = static_cast<std::uint32_t>(std::nearbyint(m_landedAfter * 1000.0f));
    if (usedMs < frameMs) {
        const float left = static_cast<float>(frameMs - usedMs) * 0.001f;
        move(left, keyVelocity * left, collide);
    }
}

void PlayerController::update(float frameSeconds, const PlayerInput& input, const CollisionFn& collide) {
    const std::uint32_t ms = advanceClock(frameSeconds);
    const float dt = static_cast<float>(ms) * 0.001f;
    PlayerInput in = input;
    if (rooted) {
        in.forward = in.backward = in.strafeLeft = in.strafeRight = in.jump = false;
    }
    // Dead: we lie where we fell and nothing moves us. The ghost the server makes of us afterwards
    // is a different thing - it walks, slowly - so only the death itself takes the keys away.
    if (m_dead) {
        in.forward = in.backward = in.strafeLeft = in.strafeRight = false;
        in.jump = false;
        m_airborne = m_jumped = false;
        m_verticalSpeed = 0.0f;
        updateMoveState(in, kNoMotion, glm::vec2(0.0f), false, false, dt);
        updateModelYaw(dt, in);
        // No updateAnimation() call: the death pose stays until we are back on our feet.
        updateCombat(dt);
        return;
    }
    // On a server spline the server moves us: no keys, just the run (the app places us every frame).
    if (m_onServerPath) {
        updateMoveState(kNoKeys, kNoMotion, glm::vec2(0.0f), false, false, dt);
        updateModelYaw(dt, {});
        m_animation = serverPathAnimation();
        updateCombat(dt);
        return;
    }
    if (m_combatTarget && !m_airborne) {
        chaseCombatTarget(*m_combatTarget, in);
    }

    steer(dt, in);
    // A/D strafe instead of turning while steering with the mouse.
    const float fwd = axis(in.forward, in.backward);
    const float side = axis(in.strafeLeft || (in.steer && in.turnLeft), in.strafeRight || (in.steer && in.turnRight));
    const bool moving = fwd != 0.0f || side != 0.0f;

    updateFlying(in);
    const bool wasAirborne = m_airborne;
    m_stateTime += dt;
    // While swimming the key ascends instead (Script_JumpOrAscendStart 0x005FBF80: no jump while swimming or flying);
    // hovering it does nothing (CMovement_Jump 0x009883F0 refuses the key's jump with Hover unless swimming).
    // orig: CMovement_Jump @ 0x009883F0 (docs/re/vehicles.md): a mover with MovementFlags2 0x2 (a vehicle) refuses
    // the key's jump outright (the flag2 & 2 == 0 gate before CMovement_StartJump).
    if (!m_flying && !swimming() && !m_airborne && !hover && !noJumping && in.jump) {
        m_airborne = m_jumped = true;
        m_verticalSpeed = kJumpVelocity;
        m_stateTime = 0.0f;
        beginFall(m_position.z);
        m_move.launch.reset();
        m_move.takeoffPosition = m_position;
    }
    // Wading slows the step itself, so the slower move still goes through the collision sweep.
    glm::vec2 velocity = groundVelocity(fwd, side, in.walk);
    updateAscendKey(in);
    if (m_flying) {
        updateFlight(in, fwd, side, velocity);
    } else {
        updateSwim(in, velocity);
    }
    const glm::vec2 keyVelocity = velocity; // the keys' motion, which a landing's leftover steps along
    const MoveState::Motion keys{
        .forward = fwd > 0.0f,
        .backward = fwd < 0.0f,
        .strafeLeft = side > 0.0f,
        .strafeRight = side < 0.0f,
    };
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
    if (!wasAirborne) {
        m_airVelocity = velocity; // a jump's or a fall's momentum, which moveInAir() turns along what it slides on
    }
    move(dt, velocity * dt, collide);
    moveAfterLanding(ms, keyVelocity, collide);
    updateCameraWater(dt, in);
    // Jumped, or a fall move() started: the fall start is where it began (CMovement_StartJump @ 0x00988370 copies
    // the position the step had reached into +0x84), set there.
    if (!wasAirborne && m_airborne) {
        m_airMotion = keys;
    }
    updateMoveState(in, keys, velocity, wasAirborne, airStart, dt);
    updateModelYaw(dt, in);
    updateSwimAnimation(moving);
    const bool idle = !m_airborne && !moving && !swimming() && !m_spellAnimation;
    m_standAnimation = m_stand.update(m_standState, idle, m_animationFinished);
    if (!swimming()) {
        updateAnimation(in.walk);
    }
    updateCombat(dt);
}

// Water. We ask the terrain for the surface under the character and then:
//   - deeper than the client's swim height (kSwimStart of the unit's height) above the feet: we swim, with gravity off,
//     Space rising and the crouch key sinking, and staying at our depth with neither (the client has no buoyancy,
//     T-0319). The motion itself is move()'s swept swim step, so the lake bed, the walls and the surface stop it;
//   - shallower: we wade - walking as usual, slowed a little with the water over our legs;
//   - no liquid under us: nothing changes.
// The state machine and its thresholds are ours; the client's swim *motion* is CMovement_SwimStep.
// The swim bits the movement packets need are set here too (MoveState), and so is the swim pitch
// (swimPitch()), along which forward and backward take us. `velocity` is the frame's ground velocity; swimming
// tilts its forward part along the pitch and wading slows it.
void PlayerController::swimStep(PlayerInput& in, glm::vec2& velocity, float surface) {
    // "At the surface" (a label only): where rising would jump out, within kSwimJumpDepth of the ceiling.
    const bool atSurface = surface - static_cast<float>(m_position.z) - m_shape.height * kSwimStart < kSwimJumpDepth;
    m_swim = atSurface ? SwimState::Surface : SwimState::Under;
    // Downward positive, like the packets and like the jump speed the client sends.
    const bool rise = in.jump && !m_ascendKeyUsed;
    const bool sink = in.sink;
    // The swim speeds: forward (and up and down) at the swim speed, backward at the swim-back speed (the
    // original: 4.72 yards/s each way, 2.36 per 0.5 s heartbeat; T-0203).
    if (velocity != glm::vec2(0.0f)) {
        velocity = glm::normalize(velocity) * (in.backward && !in.forward ? swimBackSpeed : swimSpeed);
    }
    m_verticalSpeed = (rise ? -swimSpeed : 0.0f) + (sink ? swimSpeed : 0.0f);
    // The pitch tilts the forward part of the motion: the client's 3D direction is (cos p cos f,
    // cos p sin f, sin p) while swimming (CMovement_ComputeDirection @ 0x00987E30).
    updateSwimPitch(in);
    const glm::vec2 facing(std::cos(m_orientation), std::sin(m_orientation));
    const float ahead = glm::dot(velocity, facing);
    velocity -= facing * (ahead * (1.0f - std::cos(m_swimPitch)));
    m_verticalSpeed -= ahead * std::sin(m_swimPitch);
    // With neither key held nor a pitched stroke we stay at our depth: the client's swim step moves
    // vertically only for the ascend/descend flags and the pitch (CMovement_SwimStep has no buoyancy).
    // Nothing here caps the rise: the surface is a ceiling to the swim move (moveSwimming), and rising into it
    // jumps out (updateSwim).
    m_airborne = m_jumped = false; // no gravity, no fall time, while swimming
    in.jump = false;               // a jump while swimming is a swim up, not a jump
    m_move.swimming = true;
    m_move.flying = false;
    m_move.swimBackward = in.backward;
    m_move.rising = rise;
    m_move.sinking = sink;
    m_move.pitch = m_swimPitch;
}

// The key that jumped out of the water ascends nothing until it is pressed again; letting it go is still the
// original's AscendStop (MoveState::ascendReleased).
void PlayerController::updateAscendKey(const PlayerInput& in) {
    m_move.ascendReleased = false;
    if (m_ascendKeyUsed && !in.jump) {
        m_ascendKeyUsed = false;
        m_move.ascendReleased = swimming() || m_flying;
    }
}

void PlayerController::updateSwim(PlayerInput& in, glm::vec2& velocity) {
    m_liquidHeight = m_liquid ? m_liquid({m_position.x, m_position.y}) : std::nullopt;
    const float depth = m_liquidHeight ? *m_liquidHeight - static_cast<float>(m_position.z) : 0.0f;

    const float swimHeight = m_shape.height * kSwimStart; // orig: 0x00730D10
    // orig: CGUnit_C_UpdateSwimState @ 0x00730D10. Swimming with Ascending set, less than a third of a yard
    // (kOneThird 0x00A12098) below the depth swimming starts at, the active mover jumps (CGUnit_C_Jump 0x0072EB80:
    // CGUnit_QueueJump's move event 10, CMovement_Jump at the swim jump speed). Ascending is last frame's flag, as
    // the client tests it after the frame's move.
    if (m_liquidHeight && swimming() && m_move.rising && depth - swimHeight < kSwimJumpDepth) {
        if (velocity != glm::vec2(0.0f)) {
            velocity = glm::normalize(velocity) * (in.backward && !in.forward ? swimBackSpeed : swimSpeed);
        }
        swimJump(velocity);
        in.jump = false; // the held key ascends, it doesn't jump again from the ground code
        return;
    }
    // A jump still rising doesn't start swimming (orig: 0x00986EA0, Falling with a jump speed and a fall time short
    // of zSpeed / -gravity): the jump out at the surface starts below the swimming depth.
    const bool rising = m_airborne && m_verticalSpeed > 0.0f;
    if (m_liquidHeight && depth > (swimming() ? swimHeight - kSwimStop : swimHeight) && !rising) {
        swimStep(in, velocity, *m_liquidHeight);
        return;
    }

    // Liquid somewhere under us is not wading: on a bridge 15 yards above a lake we are on land.
    m_swim = m_liquidHeight && depth > 0.0f ? SwimState::Wade : SwimState::Land;
    m_move.flying = false;
    m_move.swimming = m_move.swimBackward = false;
    m_move.rising = m_move.sinking = false;
    m_swimPitch = m_move.pitch = 0.0f;
    // Wading: the deeper it is, the slower (our curve; the client also slows a wading character).
    if (m_liquidHeight && depth > 0.5f) {
        velocity *= std::clamp(1.0f - (depth - 0.5f) / swimHeight * 0.5f, 0.5f, 1.0f);
    }
}

// Flying (T-0203; captured from the original, docs/protocol/movement.md "Flying"): the keys' direction in 3D -
// forward and backward tilted by the pitch, the strafes level, ascend and descend straight up and down - at the
// flight speed (the flight-back speed going backward alone): forward with ascend is 45 degrees up at 7 yards/s.
// Steering sets the pitch to the camera's (pressing the button sends it: MSG_MOVE_SET_PITCH). No gravity; the
// motion is move()'s swept step, the swim's (CMovement_ExecuteMove uses CMovement_SwimStep for both).
void PlayerController::updateFlight(const PlayerInput& in, float fwd, float side, glm::vec2& velocity) {
    if (in.steer) {
        m_swimPitch = m_cameraPitch;
    }
    const float cosYaw = std::cos(m_orientation);
    const float sinYaw = std::sin(m_orientation);
    const float cosPitch = std::cos(m_swimPitch);
    const float sinPitch = std::sin(m_swimPitch);
    const float lift = axis(in.jump, in.sink);
    glm::vec3 dir(fwd * cosPitch * cosYaw - side * sinYaw, fwd * cosPitch * sinYaw + side * cosYaw,
                  fwd * sinPitch + lift);
    const float speed = fwd < 0.0f && side == 0.0f && lift == 0.0f ? flightBackSpeed : flightSpeed;
    dir = glm::length(dir) > 1e-6f ? glm::normalize(dir) * speed : glm::vec3(0.0f);
    velocity = glm::vec2(dir);
    m_verticalSpeed = -dir.z; // downward positive, like the swim's
    m_airborne = m_jumped = false;
    m_move.flying = true;
    m_move.rising = in.jump;
    m_move.sinking = in.sink;
    m_move.pitch = m_swimPitch;
}

// orig: 0x006023D0 (steering) and Camera_Update @ 0x00606F90 (levelling), with cameraDive on. A mouse move while
// steering (the handler 0x005FBA60 calls 0x006023D0) sets the swim pitch to the view's, except in the dead zone of
// the camera's water state; the view turning by itself (the 5 degrees on diving) does not. Without steering, or
// with the view in the dead zone, a pitch is levelled every frame, which at the default cameraSurfacePitch of 0
// happens only at the surface. The client skips the levelling while drunk or moving by click-to-move, which we
// have neither of. The water state is the camera's (cameraWater), from the last frame as the client's is.
void PlayerController::updateSwimPitch(const PlayerInput& in) {
    const bool surface = m_cameraWater == CameraWater::Surface;
    const bool submerged = m_cameraWater == CameraWater::Submerged;
    const bool deadZone = (surface && kCameraSubmergePitch < m_cameraPitch && m_cameraPitch < 0.0f) ||
                          (submerged && 0.0f < m_cameraPitch && m_cameraPitch < kCameraSurfacePitch);
    if (in.steer && (in.lookX != 0.0f || in.lookY != 0.0f)) {
        m_swimPitch = deadZone ? 0.0f : m_cameraPitch;
    }
    const bool levels = (surface && kCameraSubmergePitch < 0.0f) || (submerged && kCameraSurfacePitch > 0.0f);
    if (levels && (!in.steer || deadZone)) {
        m_swimPitch = 0.0f;
    }
}

void PlayerController::updateSwimAnimation(bool moving) {
    if (!swimming()) {
        return;
    }
    // Idle at the surface, else the swim direction the client picks from the flags (moveAnimation: a
    // strafe, straight or diagonal, swims left or right; otherwise backwards or forwards).
    const auto animation = moving ? moveAnimation(movementFlags(), 0.0f, 0.0f) : std::nullopt;
    m_animation = animation.value_or(anim::kSwimIdle);
}

std::uint32_t PlayerController::movementFlags() const {
    using namespace moveFlag;
    std::uint32_t flags = 0;
    const auto set = [&flags](bool on, std::uint32_t bit) {
        if (on) {
            flags |= bit;
        }
    };
    set(m_move.motion.forward, kForward);
    set(m_move.motion.backward, kBackward);
    set(m_move.motion.strafeLeft, kStrafeLeft);
    set(m_move.motion.strafeRight, kStrafeRight);
    set(m_move.turnLeft, kTurnLeft);
    set(m_move.turnRight, kTurnRight);
    set(m_move.airborne, kFalling);
    set(m_move.swimming, kSwimming);
    set(m_move.flying, kFlying);
    return flags;
}

void PlayerController::updateModelYaw(float dt, const PlayerInput& in) {
    m_modelPose = m_modelYaw.update({
        .facing = m_orientation,
        .flags = movementFlags(),
        .dt = dt,
        .nowMs = m_nowMs,
        .turnRate = m_turnRate,
        .alive = !m_dead,
        .hasSpine = m_hasSpine,
        .hasHead = m_hasHead,
        .mounted = m_mounted,
        .self = true,
        .clickToMove = clickToMove,
        .looting = looting,
        .steering = in.steer,
        .standing = m_standState == stand::kStand,
    });
}

// The swing clock. A swing plays for at most half the interval (and at least a third of a second),
// so the character is back on its feet between swings. The swing takes precedence over the
// movement animation while it plays: the client draws a swing there too, though it keeps walking
// either way (only the animation is overridden here, not the movement).
void PlayerController::updateCombat(float dt) {
    if (!m_combat) {
        return;
    }
    m_nextSwing -= dt;
    m_swingHold = std::max(0.0f, m_swingHold - dt);
    if (m_nextSwing <= 0.0f) { // a new swing starts now
        m_nextSwing += m_swingInterval;
        m_swingHold = std::clamp(m_swingInterval * 0.5f, 0.3f, 1.0f);
        const bool offhand = m_swingHand.value_or(m_swingFallbackOffhand);
        m_swingAnim = m_swingPair[offhand ? 1 : 0];
        m_swingFallbackOffhand = !offhand; // alternate only when no packet has named a hand
        m_swingNext = m_swingPair[m_swingHand.value_or(m_swingFallbackOffhand) ? 1 : 0];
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
    m_cameraDistance = std::clamp(m_cameraDistance - in.zoom * kZoomPerStep, kMinCameraDistance, kMaxCameraDistance);
    if (in.steer) {
        m_orientation = m_cameraYaw;
        return;
    }
    const float turn = axis(in.turnLeft, in.turnRight) * m_turnRate * dt;
    m_orientation += turn;
    m_cameraYaw += turn;
}

// World-space horizontal velocity (yards/s) for the movement axes, relative to the facing: +x of the
// facing is forward, +y (left) strafes left.
glm::vec2 PlayerController::groundVelocity(float fwd, float side, bool walk) const {
    glm::vec2 dir(fwd, side);
    if (dir == glm::vec2(0.0f)) {
        return dir;
    }
    dir = glm::normalize(dir);
    float speed = m_runSpeed;
    if (walk) {
        speed = m_walkSpeed;
    } else if (fwd < 0.0f) {
        speed = m_backwardSpeed;
    }
    const float c = std::cos(m_orientation);
    const float s = std::sin(m_orientation);
    return glm::vec2(c * dir.x - s * dir.y, s * dir.x + c * dir.y) * speed;
}

// The frame's movement against the triangles it can reach, gathered relative to the start position
// (the client gathers them the same way, once per move: CMovement_GatherMoveCollision @ 0x0075FF90).
void PlayerController::move(float dt, const glm::vec2& step, const CollisionFn& collide) {
    m_transportContact = {};
    m_fallReset = false;
    m_landedAfter = -1.0f;
    const float reach = glm::length(step) + m_shape.radius + kGatherMargin;
    // While swimming there is no gravity and no ground to follow: one swept move along the frame's
    // whole motion, horizontal and vertical (updateSwim's speed, downward positive), as the client's
    // CMovement_SwimStep does. Where nothing is loaded yet we keep our depth.
    if (swimming() || m_flying) {
        m_transportContact.airStep = true; // orig: CMovement_SwimStep's UpdateTransport(0) on a transport
        const float dz = -m_verticalSpeed * dt;
        const glm::vec3 lo(-reach, -reach, std::min(dz, 0.0f) - kGatherMargin);
        const glm::vec3 hi(reach, reach, m_shape.height + std::max(dz, 0.0f) + kGatherMargin);
        m_triangles.clear();
        glm::vec3 p(0.0f);
        bool jump = false;
        if (collide(m_position, lo, hi, m_triangles)) {
            gatherFlightCollision(lo, hi);
            gatherLiquidCeiling(lo, hi);
            jump = moveSwimming(p, glm::vec3(step, dz));
        } else {
            p = glm::vec3(step, 0.0f);
        }
        m_position += glm::dvec3(p);
        if (jump) {
            swimJump(dt > 0.0f ? step / dt : glm::vec2(0.0f));
        }
        return;
    }
    const float fall = std::abs(m_verticalSpeed) * dt + kGravity * dt * dt;
    // A hover looks twice its height down for the ground and may rise by its rate (CMovement_HoverStep's probe).
    const bool hovering = hover && !m_airborne;
    const float rise = hovering ? kHoverRate * dt : 0.0f;
    const float below =
        std::max(glm::length(step) * kPyramidHeight + fall, hovering ? (2.0f * hoverHeight) + rise : 0.0f) +
        kGatherMargin;
    m_triangles.clear();
    const glm::vec3 lo(-reach, -reach, -below);
    const glm::vec3 hi(reach, reach, m_shape.height + m_shape.stepHeight + fall + rise + kGatherMargin);
    const bool loaded = collide(m_position, lo, hi, m_triangles);
    if (loaded) {
        gatherWaterWalkCollision(lo, hi);
    }

    glm::vec3 p(0.0f);
    bool frameUsed = false;
    if (!loaded) {
        // Nothing loaded here yet: move, but don't fall into the void while tiles stream in.
        p = glm::vec3(step, 0.0f);
        if (m_airborne) {
            m_airborne = false;
            m_verticalSpeed = 0.0f;
        }
    } else if (hovering) {
        if (!moveHovering(p, step, dt)) {
            startFalling(); // orig: FUN_0098B710, CMovement_StartJump(0), and the step goes on as a fall
        }
    } else if (!m_airborne) {
        // orig: CMovement_ExecuteMove @ 0x00762E00. A fall the ground step starts uses up the frame (GroundStep
        // returns all its milliseconds), so the fall's first step comes next frame; only a fall from an empty
        // collision cache returns none, and FallStep runs at once with the whole frame.
        frameUsed = moveOnGround(p, step, dt);
    }
    if (m_airborne && !frameUsed) {
        // Simplified air control: input still steers while airborne (the client keeps momentum, T-0082).
        const float vz = m_verticalSpeed;
        m_verticalSpeed -= kGravity * dt;
        moveInAir(p, glm::vec3(step, fallStepRise(m_position.z + p.z, dt)), dt, vz);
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
        if (!airStart) {
            m_move.airTime = 0.0f;
        }
    }
    // The fall restarted by a ceiling counts from there, and the restart's frame adds no time (0x007612B0 skips
    // its +0x80 update when the restart flag is set).
    m_move.fallReset = m_fallReset;
    m_fallReset = false;
    if (m_move.fallReset) {
        m_move.airTime = 0.0f;
    } else if (wasAirborne) {
        m_move.airTime += dt; // includes the landing frame; kept after landing (the last fall's time)
    }
    m_move.airborne = m_airborne;
    m_move.jumped = m_airborne && m_jumped;
    m_move.motion = m_airborne ? m_airMotion : keys;
    constexpr float kFallingFarTime = 0.5f;       // orig: 500 ms (0x1F4) for a fall without a jump
    constexpr double kFallingFarDrop = 1.0 / 9.0; // orig: 0x00A1EA9C, below the jump's start
    m_move.fallingFar = m_airborne && (m_move.fallingFar || (m_jumped ? m_position.z < m_fallStartZ - kFallingFarDrop
                                                                      : m_move.airTime >= kFallingFarTime));
}

// orig: the movement cases of CGUnit_C_ChooseAnimation 0x00724500: moving (0x00717050) before turning in
// place (0x0071E180); the jump and fall come first here, the stand state and spells after.
// orig: 0x00717050 on a spline: Fly when its flags have Flying (0x004F5290); otherwise ours runs.
std::uint16_t PlayerController::serverPathAnimation() const {
    const auto moving = moveAnimation(moveFlag::kForward, m_runSpeed, m_walkSpeed, motionState());
    return moving == anim::kFly ? anim::kFly : anim::kRun;
}

MotionState PlayerController::motionState() const {
    return {
        .flags2 = moverFlags2,
        .splineFlags = m_onServerPath ? serverSplineFlags : std::nullopt,
        .creeping = creeping,
        .vehicle = std::nullopt, // our player's own vehicle kit is not read (docs/re/unit-motion.md "Not done")
        .spellKit = m_spellAnimation.has_value(),
    };
}

void PlayerController::updateAnimation(bool walk) {
    const auto flags = movementFlags() | (hover ? moveFlag::kHover : 0u);
    const auto state = motionState();
    const auto moving = moveAnimation(flags, walk ? m_walkSpeed : m_runSpeed, m_walkSpeed, state);
    const auto turning = turnAnimation(flags, m_modelPose.turn, state, currentAnimationBehavior);
    if (m_airborne) {
        if (!m_jumped) {
            m_animation = anim::kFall;
        } else {
            m_animation = m_stateTime < kJumpStartTime ? anim::kJumpStart : anim::kJump;
        }
    } else if (moving) {
        m_animation = *moving;
    } else if (m_animation == anim::kJumpEnd && m_stateTime < kLandingTime) {
        // landing
    } else if (turning && !m_spellAnimation && m_standState == stand::kStand) {
        m_animation = *turning;
    } else if (m_spellAnimation) {
        m_animation = *m_spellAnimation;
    } else if (m_standAnimation) {
        m_animation = m_standAnimation->animation;
    } else {
        // orig: the chooser's fallback 0x0071E340: SwimIdle (0x29) while the flags have Swimming or Flying
        // (0x2200000), so flying on foot hovers in it (moving, CGUnit_C_MoveAnimation gives the Swim set);
        // StealthStand stealthed, Hover hovering (idleAnimation); a Settle or a JumpEnd still playing stays.
        if (const auto idle = idleAnimation(flags, state, currentAnimationBehavior)) {
            m_animation = *idle;
        }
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

// orig: Camera_Update @ 0x00606F90 (the fade part, before 0x004F8660). The barber shop's third of the start
// (0x00BD19B8), a vehicle's start and end from its model's bounds, and the timed fade of a view change (flag
// 0x40000000) are not done: openwow has no barber shop, and the vehicle and view-change paths are left out.
std::uint8_t cameraProximityFade(float distance, float pitch, float pivotHeight) {
    constexpr float kFadeStart = 0x1.d4dd32p+0f;  // 0x00A1E308 (1.8315)
    constexpr float kFadeEnd = 0x1.6c16c2p-9f;    // 0x00A1E344 (1/360)
    constexpr float kSteepPitch = -0x1.2fd3bp+0f; // 0x00A1EA7C (-68 degrees, the client's sign: positive looks down)
    constexpr float kSteepScale = -0x1.4d5b7p+1f; // 0x00A1EA78 (-2.6043)
    constexpr float kQuarterTurn = -std::numbers::pi_v<float> / 2.0f; // 0x009F1FF4
    const float clientPitch = -pitch;
    float start = kFadeStart;
    if (distance < pivotHeight && clientPitch < kSteepPitch) {
        const float steep = (kQuarterTurn - clientPitch) * kSteepScale;
        if (kAngleEpsilon <= std::abs(steep)) {
            start = start / (steep * steep);
        }
    }
    const float d = distance - kCameraNearClip;
    if (!(d < start)) {
        return 255;
    }
    if (d <= kFadeEnd) {
        return 0;
    }
    // 0x008CA080: a + (b - a) * (1 - cos(t * pi)) / 2 in x87 precision, then rounded to nearest even.
    const float t = (d - kFadeEnd) / (start - kFadeEnd); // passed on as a float
    const long double blend =
        (1.0L - std::cos(static_cast<long double>(t) * std::numbers::pi_v<float>)) * 0.5L * 255.0L;
    return static_cast<std::uint8_t>(std::clamp(std::llrint(blend), 0LL, 255LL));
}

// orig: the camera's collision @ 0x00605D60 (docs/re/camera.md). First a ray up from kCameraMinHeight to
// the pivot lowers the pivot under a low ceiling; then the camera is pulled in along the view: a ray,
// then the frustum test, then 1/9 yard more if either moved it. Water stops all three, from either side,
// and moves the pivot's bounds while the unit is in it.
Camera PlayerController::camera(const CollisionFn& collide) {
    Camera cam;
    cam.yaw = m_cameraYaw;
    cam.pitch = m_cameraPitch;
    const float height = std::max(m_eyeHeight + m_cameraLift, kCameraMinHeight);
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
    const glm::vec3 end = back * m_cameraDistance;
    const glm::vec3 up(0.0f, 0.0f, std::max(height, bound));
    const glm::vec3 lo = glm::min(glm::min(end, glm::vec3(0.0f)), glm::vec3(0.0f, 0.0f, start)) - 1.0f;
    const glm::vec3 hi = glm::max(end + up, up) + 1.0f;
    gatherCameraTriangles(collide, lo, hi);
    const auto& ray = ConvexShape::ray();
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

    const glm::vec3 from = glm::vec3(0.0f, 0.0f, pivot) + m_cameraShake;
    float distance = m_cameraDistance;
    if (m_cameraDistance - kCameraNearClip > kCameraPullInMin) {
        if (const auto hit = probe(from, back, m_cameraDistance)) {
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
        distance = pulledIn(m_cameraDistance, distance, kCameraMargin, 0.0f);
    }
    m_cameraFade = cameraProximityFade(distance, m_cameraPitch, pivot);
    glm::vec3 eye = from + back * distance;
    if (distance > 0.0f && !m_waterTriangles.empty()) {
        eye = offWater(eye, from, back, distance);
    }
    cam.position = m_position + glm::dvec3(eye);
    return cam;
}

void PlayerController::gatherCameraTriangles(const CollisionFn& collide, const glm::vec3& lo, const glm::vec3& hi) {
    m_triangles.clear();
    collide(m_position, lo, hi, m_triangles);
    m_waterTriangles.clear();
    if (!m_liquidTriangles) {
        return;
    }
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

// orig: 0x006061D0. The camera never sits within kCameraWaterLift of a water surface: one that close
// above or below it moves it that far to the far side of its own position, and a frustum test of
// the world from there puts it back on the view if anything is in the way.
glm::vec3 PlayerController::offWater(glm::vec3 eye, const glm::vec3& from, const glm::vec3& back,
                                     float distance) const {
    const glm::vec3 top = eye + glm::vec3(0.0f, 0.0f, kCameraWaterLift);
    const auto hit =
        sweep(ConvexShape::ray(), top, glm::vec3(0.0f, 0.0f, -1.0f), 2.0f * kCameraWaterLift, m_waterTriangles);
    if (!hit) {
        return eye;
    }
    // The surface's height under the camera, from the plane of the triangle hit (exact, where the
    // sweep's distance stops a skin short).
    const auto& t = m_waterTriangles[hit->triangle];
    const float surface = t.v[0].z - (t.normal.x * (eye.x - t.v[0].x) + t.normal.y * (eye.y - t.v[0].y)) / t.normal.z;
    eye.z = surface >= eye.z ? surface - kCameraWaterLift : surface + kCameraWaterLift;
    const std::array passes{FrustumPass{.scale = kCameraFrustumScale, .triangles = m_triangles}};
    const auto again =
        frustumPullIn(eye, from, distance, cameraNearPlane(kCameraNearClip, kCameraFov, m_cameraAspect), passes);
    if (again.touched) {
        eye = from + back * again.distance;
    }
    return eye;
}

void PlayerController::startFalling() {
    m_stepping = false;
    m_airborne = true;
    m_jumped = false;
    m_verticalSpeed = 0.0f;
    m_stateTime = 0.0f;
    beginFall(m_position.z); // orig: CMovement_StartJump(0) / CMovement_BeginFall set +0x84
}

void PlayerController::land() {
    m_airborne = false;
    m_verticalSpeed = 0.0f;
    m_stateTime = 0.0f;
    m_animation = anim::kJumpEnd;
}

namespace {

constexpr float kMinMove = 0.001f; // 0x009E1134: shorter moves end the step

// orig: CMovement_WallSlide @ 0x0075E250. What a move of `length` along `dir` into a wall with normal `n` adds to slide
// along it: horizontally out of the wall by as far as the move went into it plus 0.001 (0x009E1134), the result no
// longer horizontally than `horizontalLeft`. Nothing for a ceiling (-n.z at least cos 50).
glm::vec3 wallSlide(const glm::vec3& dir, float length, float horizontalLeft, const glm::vec3& n) {
    if (n.z < 0.0f && -n.z >= kWalkableNormalZ) {
        return glm::vec3(0.0f);
    }
    glm::vec2 out(n);
    const float out2 = glm::dot(out, out);
    if (out2 > kAngleEpsilon) {
        out /= std::sqrt(out2);
    }
    float into = -glm::dot(n, dir) * length;
    const float across = glm::dot(glm::vec2(n), out); // n.z * 0 (0x009E418C) + the horizontal part
    if (std::abs(across) >= kAngleEpsilon) {
        into /= across;
    }
    glm::vec2 offset = out * (into + kMinMove);
    const glm::vec2 forward = glm::vec2(dir) * length;
    const glm::vec2 total = forward + offset;
    const float total2 = glm::dot(total, total);
    if (horizontalLeft * horizontalLeft < total2) {
        offset = total * (horizontalLeft / std::sqrt(total2)) - forward;
    }
    return {offset, 0.0f};
}

// orig: FUN_0075D0A0. The position inside the triangle's three edge planes, 1/12 yard of slack
// (0x00A37F38).
bool overTriangle(const CollisionTriangle& t, const glm::vec3& p) {
    constexpr float kOver = 1.0f / 12.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        const glm::vec3& a = t.v[i];
        const glm::vec3 out = glm::cross(t.v[(i + 1) % 3] - a, t.normal);
        const float l = glm::length(out);
        if (l > kAngleEpsilon && glm::dot(p - a, out / l) > kOver) {
            return false;
        }
    }
    return true;
}

// orig: FUN_0075CFE0. Any of the four top corners of the unit's box on the triangle's plane, within the
// skin: the face touches the top of the box.
bool touchesBoxTop(const CollisionTriangle& t, const glm::vec3& p, const UnitShape& shape) {
    const float d = -glm::dot(t.normal, t.v[0]);
    for (const float dx : {-shape.radius, shape.radius}) {
        for (const float dy : {-shape.radius, shape.radius}) {
            if (std::abs(glm::dot(t.normal, p + glm::vec3(dx, dy, shape.height)) + d) < kCollisionSkin) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

// orig: CMovement_IsWalkable @ 0x0075D1C0. Whether the move may go on along contact `t` with the unit at
// `p`: walkable ground (which ends a climb once the unit stands over it); a steep face that faces up, or
// that does not touch the top of the unit's box, only while climbing; a face that does touch the top of
// the box ends a climb (`stoppedClimb`: the unit falls) and counts only if it is a ceiling.
bool PlayerController::walkableContact(const CollisionTriangle& t, const glm::vec3& p, bool& stoppedClimb) {
    stoppedClimb = false;
    if (walkable(t)) {
        if (overTriangle(t, p)) {
            m_stepping = false;
        }
        return true;
    }
    if (!(t.normal.z < 0.0f) || !touchesBoxTop(t, p, m_shape)) {
        return m_stepping;
    }
    if (m_stepping) {
        stoppedClimb = true;
        m_stepping = false;
    }
    return -t.normal.z > kWalkableNormalZ;
}

// What is left of the step height: a climb in progress (m_stepping) has used some of it already.
// orig: CMovement_StepHeightLeft @ 0x006E9520.
float PlayerController::stepHeightLeft(double z) const {
    float left = m_shape.stepHeight;
    if (m_stepping) {
        left -= static_cast<float>(z - m_stepStartZ);
    }
    return std::max(left, 0.0f);
}

// The rise that keeps a move of `length` along `dir` on the plane with normal `n`, clamped as the client
// clamps it: no more than the step height left (the move is shortened to match), no more than the step
// height down; while a climb is in progress a downward rise becomes a straight climb of what is left.
// The plane is the hit triangle's, except where the triangle is steep and the shape touched it with its pyramid
// only (pyramidContactNormal): then the shape rides the edge up its own face, the outward face turned inward
// (T-0317: the abbey doorway's plinth).
// orig: CMovement_ClimbOffset @ 0x0075E0C0 (its horizontal part is always 0: 0x009E418C).
float PlayerController::climbOffset(const glm::vec3& dir, float& length, const SweepHit& hit, double z) const {
    constexpr float kHuge = 1e30f;
    glm::vec3 n = m_triangles[hit.triangle].normal;
    if (n.z <= kWalkableNormalZ) {
        const auto ride = pyramidContactNormal(hit);
        if (ride && glm::dot(*ride, *ride) >= kAngleEpsilon) {
            n = -*ride;
        }
    }
    const float along = -glm::dot(n, dir) * length;
    float rise = 0.0f;
    if (std::abs(n.z) >= kAngleEpsilon) {
        rise = along / n.z;
    } else {
        rise = along < 0.0f ? -kHuge : kHuge;
    }
    if (m_stepping && rise < 0.0f) {
        length = 0.0f;
        return stepHeightLeft(z);
    }
    const float left = stepHeightLeft(z);
    if (rise > left) {
        length *= left / rise;
        rise = left;
    } else if (rise < -m_shape.stepHeight) {
        length *= m_shape.stepHeight / -rise;
        rise = -m_shape.stepHeight;
    }
    return rise;
}

namespace {

// orig: FUN_00986F00 @ 0x00986F00 (through FUN_00987050): how far a fall from rest drops in `seconds`, at most at
// the terminal speed.
float fallDistanceFromRest(float seconds) {
    constexpr float kGravity = PlayerController::kGravity;
    const float toTerminal = kFallTerminalSpeed / kGravity;
    if (seconds <= toTerminal) {
        return 0.5f * kGravity * seconds * seconds;
    }
    return (0.5f * kGravity * toTerminal * toTerminal) + (kFallTerminalSpeed * (seconds - toTerminal));
}

// orig: CMovement_TimeLeft @ 0x006E9320: the two differ by at least 2^-20.
bool timeLeft(float total, float used) { return std::abs(total - used) >= 0x1p-20f; }

} // namespace

// What a simulated fall (stepLandingCarriesOn) changes and puts back (FUN_0075B480 / FUN_0075B4F0 save and restore the
// CMovement).
struct PlayerController::FallSnapshot {
    bool airborne, jumped, stepping, fallReset;
    float verticalSpeed, stateTime, fallStartSpeed, fallSeconds;
    double fallStartZ, stepStartZ;
    glm::vec2 airVelocity;
    std::uint16_t animation;
    MoveState move;
    TransportContact transportContact;
};

PlayerController::FallSnapshot PlayerController::saveFall() const {
    return {
        .airborne = m_airborne,
        .jumped = m_jumped,
        .stepping = m_stepping,
        .fallReset = m_fallReset,
        .verticalSpeed = m_verticalSpeed,
        .stateTime = m_stateTime,
        .fallStartSpeed = m_fallStartSpeed,
        .fallSeconds = m_fallSeconds,
        .fallStartZ = m_fallStartZ,
        .stepStartZ = m_stepStartZ,
        .airVelocity = m_airVelocity,
        .animation = m_animation,
        .move = m_move,
        .transportContact = m_transportContact,
    };
}

void PlayerController::restoreFall(const FallSnapshot& s) {
    m_airborne = s.airborne;
    m_jumped = s.jumped;
    m_stepping = s.stepping;
    m_fallReset = s.fallReset;
    m_verticalSpeed = s.verticalSpeed;
    m_stateTime = s.stateTime;
    m_fallStartSpeed = s.fallStartSpeed;
    m_fallSeconds = s.fallSeconds;
    m_fallStartZ = s.fallStartZ;
    m_stepStartZ = s.stepStartZ;
    m_airVelocity = s.airVelocity;
    m_animation = s.animation;
    m_move = s.move;
    m_transportContact = s.transportContact;
}

// A fall starts at `p` (orig: CMovement_StartJump(0) @ 0x00988370: Falling, zSpeed 0, the fall's start here).
void PlayerController::fallFrom(const glm::vec3& p) {
    startFalling();
    beginFall(m_position.z + p.z);
}

// orig: CMovement_StepLandingCarriesOn @ 0x007619C0. From the step-up's landing (the unit at `p`, `height` above where
// it lands), a fall from rest for as long as that drop takes (whole ms) along the move direction, one yard in all
// (+0x70/+0x74, not scaled by a speed), through CMovement_FallMove; the state is put back after. It carries on when
// the fall ends at least a radius from `start` and within 10 degrees (0x00A37F88) of `forward`.
bool PlayerController::stepLandingCarriesOn(const glm::vec3& p, const glm::vec2& forward, const glm::vec3& start,
                                            float height) {
    constexpr float kTenDegrees = 0.98480775f;
    const float ms = std::nearbyint(std::sqrt((height + height) * (1.0f / kGravity)) * 1000.0f);
    const FallSnapshot saved = saveFall();
    glm::vec3 q = p;
    fallFrom(q);
    const glm::vec3 motion(m_moveDirection, -fallDistanceFromRest(ms * 0.001f));
    float used = 0.0f;
    while (used < ms && m_airborne) {
        const float left = (ms - used) * 0.001f;
        const float before = m_fallSeconds;
        moveInAir(q, motion, left, 0.0f);
        const float spent = m_airborne ? (m_fallSeconds - before) * 1000.0f : ms - used;
        if (spent <= 0.0f) {
            break;
        }
        used += spent;
    }
    restoreFall(saved);
    const glm::vec2 d = glm::vec2(q) - glm::vec2(start);
    const float l = glm::length(d);
    return m_shape.radius <= l && glm::dot(forward, d / l) > kTenDegrees;
}

// orig: CMovement_StepUp @ 0x00761B00. Whether the steep contact with normal `n` met at `p` can be climbed: up by the
// step height left, forward max(radius + skin, step height * kStepProbe) (into the face when a probe that way meets the
// same plane, else along `heading`), up a walkable slope met there (CMovement_ClimbOffset), then down onto what is
// below: nothing, a walkable triangle, or a steep one the landing's fall carries on from starts (or continues) a climb
// (m_stepping, from the height it began at); else the climb ends. The unit does not move. False: no collision loaded.
// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per test of CMovement_StepUp 0x00761B00, in its
// order
bool PlayerController::stepUp(const glm::vec3& p, const glm::vec2& heading, const glm::vec3& n) {
    const float probe = std::max(m_shape.radius + kCollisionSkin, m_shape.stepHeight * kStepProbe);
    glm::vec2 forward = heading;
    if (n.z < kWalkableNormalZ && n.z > 0.0f) {
        const glm::vec2 into = -glm::normalize(glm::vec2(n));
        const auto face = sweep(m_convex, p, glm::vec3(into, 0.0f), probe, m_triangles, m_position);
        if (face && m_triangles[face->triangle].normal == n) {
            forward = into;
        }
    }
    const double z = m_position.z + p.z;
    const float left = stepHeightLeft(z);
    const auto up = sweep(m_convex, p, {0.0f, 0.0f, 1.0f}, left, m_triangles, m_position);
    float rise = up ? up->distance : left;
    const float climbed = rise + (m_stepping ? static_cast<float>(z - m_stepStartZ) : 0.0f);
    if (std::abs(climbed) < kAngleEpsilon) {
        m_stepping = false;
        return true;
    }
    glm::vec3 q = p + glm::vec3(0.0f, 0.0f, rise);
    const auto ahead = sweep(m_convex, q, glm::vec3(forward, 0.0f), probe, m_triangles, m_position);
    float moved = ahead ? ahead->distance : probe;
    q += glm::vec3(forward * moved, 0.0f);
    std::optional<SweepHit> last = ahead;
    bool fallFlag = false;
    if (timeLeft(moved, probe) && ahead && walkableContact(m_triangles[ahead->triangle], q, fallFlag)) {
        float rest = probe - moved;
        const glm::vec3 fwd3(forward, 0.0f);
        const float lift = climbOffset(fwd3, rest, *ahead, m_position.z + q.z);
        glm::vec3 m = (fwd3 * rest) + glm::vec3(0.0f, 0.0f, lift);
        const float ml = glm::length(m);
        if (ml != 0.0f) {
            m /= ml;
            last = sweep(m_convex, q, m, ml, m_triangles, m_position);
            m *= last ? last->distance : ml;
            moved += glm::length(glm::vec2(m));
            q += m;
            rise += m.z;
        }
    }
    if (!last || m_shape.radius < moved) {
        const auto land = sweep(m_convex, q, {0.0f, 0.0f, -1.0f}, rise, m_triangles, m_position);
        const float down = land ? land->distance : rise;
        q.z -= down;
        if (!land || walkable(m_triangles[land->triangle]) || stepLandingCarriesOn(q, forward, p, rise - down)) {
            if (!m_stepping) {
                m_stepStartZ = z;
            }
            m_stepping = true;
            return true;
        }
    }
    m_stepping = false;
    return true;
}
// NOLINTEND(readability-function-cognitive-complexity)

// One contact of CMovement_GroundStep 0x007620F0: what the rest of the move adds to go on along it, or nullopt when the
// step is over (the unit falls, or StepUp found nothing loaded). A walkable contact climbs along it (ClimbOffset, the
// segment's milliseconds shortened with the move); a steep one asks StepUp: a climb climbs, the end of a climb falls,
// else the move slides along it (WallSlide). Either steep case cuts the step short.
std::optional<glm::vec3> PlayerController::groundContactOffset(glm::vec3& p, const SweepHit& hit,
                                                               const glm::vec2& heading, const glm::vec3& dir,
                                                               float& len, float horizontalLeft, float& segmentMs,
                                                               bool& cutShort) {
    const auto& t = m_triangles[hit.triangle];
    const glm::vec3 n = t.normal;
    const auto climb = [&] {
        const float before = len;
        const glm::vec3 offset(0.0f, 0.0f, climbOffset(dir, len, hit, m_position.z + p.z));
        segmentMs = before > 0.0f ? (len / before) * segmentMs : 0.0f;
        return offset;
    };
    bool fallFlag = false;
    if (walkableContact(t, p, fallFlag)) {
        return climb();
    }
    if (fallFlag) {
        fallFrom(p);
        return std::nullopt;
    }
    cutShort = true;
    const bool wasClimbing = m_stepping;
    if (!stepUp(p, heading, n)) {
        return std::nullopt;
    }
    if (m_stepping) {
        return climb();
    }
    if (wasClimbing) {
        fallFrom(p);
        return std::nullopt;
    }
    return wallSlide(dir, len, horizontalLeft, n);
}

// orig: CMovement_GroundStep @ 0x007620F0 (docs/re/collision.md). The step's `step` over `dt`, swept contact by contact
// in the frame's milliseconds. Each move is held to the frame's rise budget (length / radius); a contact's progress is
// its share of the segment's milliseconds, and six contacts in a row under 1 ms give up. A walkable contact climbs
// along it (CMovement_ClimbOffset); another asks CMovement_StepUp: a climb climbs, the end of a climb falls, else the
// move slides along it (CMovement_WallSlide). A segment that meets nothing with time left starts again along the
// step's direction; the last one follows the ground down by length * kPyramidHeight (nothing there, or a steep face
// not being climbed into, is a fall). A step that ends on a contact stays there: when it was cut short the client
// only resets its fall start (CMovement_BeginFall(0)).
// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per test of CMovement_GroundStep 0x007620F0, in its
// order
bool PlayerController::moveOnGround(glm::vec3& p, const glm::vec2& step, float dt) {
    constexpr int kStuckContacts = 6;
    constexpr int kMaxContacts = 256; // the time accounting ends the loop; this only guards rounding
    const float length = glm::length(step);
    if (length < kMoveEpsilon) {
        // Not the client's: it runs no ground step for a unit standing still. Ours still checks the ground just below
        // (what boards a transport moving under us and keeps water walking on its surface); kept from before T-0568.
        standOnGround(p);
        return false;
    }
    if (m_triangles.empty()) {
        fallFrom(p); // orig: GroundStep with an empty collision cache: StartJump(0), and none of the frame is used
        return false;
    }
    const float frameMs = dt * 1000.0f;
    const glm::vec2 input = step / length;
    m_moveDirection = input;
    glm::vec2 heading = input;
    glm::vec3 dir(input, 0.0f);
    float len = length;
    float horizontalLeft = length;
    float riseBudget = length / m_shape.radius;
    float usedMs = 0.0f;
    float segmentMs = frameMs;
    int stuck = 0;
    bool cutShort = false;
    auto hit = sweep(m_convex, p, dir, len, m_triangles, m_position);
    for (int contact = 0; contact < kMaxContacts; ++contact) {
        float distance = hit ? hit->distance : len;
        glm::vec3 move = dir * distance;
        if (move.z <= riseBudget) {
            riseBudget -= move.z;
        } else {
            const float scale = riseBudget / move.z;
            cutShort = true;
            move *= scale;
            distance *= scale;
            riseBudget = 0.0f;
        }
        p += move;
        if (!hit) {
            usedMs += segmentMs;
            const float rest = frameMs - usedMs;
            if (rest < 1.0f) {
                followGroundDown(p, length, heading, cutShort);
                return true;
            }
            heading = input;
            dir = glm::vec3(input, 0.0f);
            len = (rest / frameMs) * length;
            segmentMs = rest;
            hit = sweep(m_convex, p, dir, len, m_triangles, m_position);
            continue;
        }
        const float progressMs = (distance / len) * segmentMs;
        len -= distance;
        horizontalLeft -= glm::length(glm::vec2(move));
        if (progressMs < 1.0f) {
            if (++stuck >= kStuckContacts) {
                cutShort = true;
                break;
            }
        } else {
            stuck = 1;
        }
        usedMs += progressMs;
        segmentMs -= progressMs;
        if (frameMs - usedMs < 1.0f) {
            cutShort = cutShort || timeLeft(frameMs, usedMs);
            break;
        }
        const auto offset = groundContactOffset(p, *hit, heading, dir, len, horizontalLeft, segmentMs, cutShort);
        if (!offset) {
            return true; // a fall, or no collision loaded
        }
        const glm::vec3 motion = (dir * len) + *offset;
        len = glm::length(motion);
        if (len < kMinMove) {
            cutShort = true;
            break;
        }
        heading = glm::vec2(motion);
        dir = motion / len;
        const float horizontal = glm::length(heading);
        if (std::abs(horizontal) >= kAngleEpsilon) {
            heading /= horizontal;
        }
        if (horizontalLeft - horizontal > kMoveEpsilon) {
            cutShort = true;
        }
        horizontalLeft = horizontal;
        if (m_stepping && motion.z > kMoveEpsilon) {
            const double top = (m_position.z + p.z) + motion.z;
            if (m_stepStartZ + m_shape.stepHeight < top) {
                const auto allowed = static_cast<float>((m_stepStartZ + m_shape.stepHeight) - (m_position.z + p.z));
                len = (allowed / motion.z) * len;
                cutShort = cutShort || timeLeft(allowed, motion.z);
                if (len < kMinMove) {
                    fallFrom(p);
                    return true;
                }
            }
        }
        hit = sweep(m_convex, p, dir, len, m_triangles, m_position);
    }
    // Ended on a contact: stays here.
    if (cutShort) {
        m_fallStartZ = m_position.z + p.z; // orig: CMovement_BeginFall(0) resets the fall start only
    }
    if (hit) {
        m_transportContact.ground = m_triangles[hit->triangle].owner;
    }
    return true;
}
// NOLINTEND(readability-function-cognitive-complexity)

// A unit standing still: down to the ground within 0.05 yards (and the skin); nothing there is a fall.
void PlayerController::standOnGround(glm::vec3& p) {
    constexpr float kProbe = 0.05f + kCollisionSkin;
    const auto ground = sweep(m_convex, p, {0.0f, 0.0f, -1.0f}, kProbe, m_triangles, m_position);
    if (!ground) {
        if (m_stepping) {
            p.z -= kProbe;
        } else {
            fallFrom(p);
        }
        return;
    }
    p.z -= ground->distance;
    const auto& below = m_triangles[ground->triangle];
    if (walkable(below)) {
        m_stepping = false;
    } else if (!m_stepping) {
        fallFrom(p);
        return;
    }
    m_transportContact.ground = below.owner;
}

// orig: CMovement_GroundStep 0x007620F0's last segment: down by the step's length times kPyramidHeight. Nothing there
// is a fall unless climbing; walkable ground ends a climb; a steep face is a fall unless a climb is going into it.
void PlayerController::followGroundDown(glm::vec3& p, float length, const glm::vec2& heading, bool cutShort) {
    constexpr float kIntoSlope = -1e-5f; // 0x00A34EEC
    const float down = length * kPyramidHeight;
    const auto ground = sweep(m_convex, p, {0.0f, 0.0f, -1.0f}, down, m_triangles, m_position);
    p.z -= ground ? ground->distance : down;
    if (!ground) {
        if (!m_stepping) {
            fallFrom(p);
        }
        return;
    }
    const auto& below = m_triangles[ground->triangle];
    if (walkable(below)) {
        m_stepping = false;
    } else if (!m_stepping || glm::dot(glm::vec2(below.normal), heading) > kIntoSlope) {
        fallFrom(p);
        return;
    }
    if (cutShort) {
        m_fallStartZ = m_position.z + p.z; // CMovement_BeginFall(0)
    }
    m_transportContact.ground = below.owner; // orig: CMovement_GroundStep's last CMovement_UpdateTransport
}

// orig: CMovement_GatherCollision 0x0075F0A0 / CMovement_GatherMoveCollision 0x0075FF90: while Swimming, the liquids
// in the move's box (query flag 0x20000), every plane negated so the surface faces down.
void PlayerController::gatherLiquidCeiling(const glm::vec3& lo, const glm::vec3& hi) {
    m_liquidCeiling.clear();
    if (!swimming() || !m_liquidCollision) {
        return;
    }
    m_liquidCollision(m_position, lo, hi, m_liquidCeiling);
    for (auto& t : m_liquidCeiling) {
        if (t.normal.z > 0.0f) {
            t = CollisionTriangle::make(t.v[0], t.v[2], t.v[1]).value_or(t);
        }
    }
}

// orig: CMovement_SwimStep @ 0x00760B40. Sweeps along the motion; at a contact it slides the rest
// along the contact plane and pushes off it by 0.001 (0x009E1134), and gives up after five contacts
// (the client then starts a fall, which swimming turns straight back into a swim). The lake bed is
// such a contact: diving onto it slides along it instead of going through.
// Until the move has touched the world (the decompile's local_20), a sweep that touches nothing goes on against the
// liquid surfaces (m_liquidCeiling) with the swim shape; there the swimmer stops, slides along the surface, or, with
// Ascending set, jumps out (CMovement_Jump(1)): returns true then. The client skips the liquid sweep for a few
// states we don't have (0x006E9AD0: levitating, flags2 0x4, a transport's flags).
bool PlayerController::moveSwimming(glm::vec3& p, glm::vec3 motion) const {
    constexpr int kMaxContacts = 5;
    constexpr float kPushOff = 0.001f;
    bool touchedWorld = false;
    for (int i = 0; i < kMaxContacts; ++i) {
        const float length = glm::length(motion);
        if (length < 1e-6f) {
            break;
        }
        const glm::vec3 dir = motion / length;
        auto hit = sweep(m_convex, p, dir, length, m_triangles, m_position);
        bool liquid = false;
        if (hit) {
            touchedWorld = true;
        } else if (!touchedWorld && !m_liquidCeiling.empty()) {
            hit = sweep(m_swimConvex, p, dir, length, m_liquidCeiling, m_position);
            liquid = hit.has_value();
        }
        if (!hit) {
            p += motion;
            break;
        }
        p += dir * hit->distance;
        if (liquid && m_move.rising) {
            return true;
        }
        const glm::vec3 rest = dir * (length - hit->distance);
        const auto& n = hit->normal;
        motion = rest - glm::dot(rest, n) * n + n * kPushOff;
    }
    return false;
}

// orig: CMovement_Sweep @ 0x0075F9D0 sweeps a swimmer against the liquid cache with its height times kSwimStart
// (0x009E9EE4), the depth swimming starts at: the surface stops the swimmer with that much of it under water.
ConvexShape PlayerController::swimShape(const UnitShape& shape) {
    UnitShape swim = shape;
    swim.height *= kSwimStart;
    return ConvexShape::unit(swim);
}

// The jump out of the water (CMovement_Jump 0x009883F0 while swimming: CMovement_StartJump with kSwimJumpZSpeed).
// Swimming and Ascending end with it; the jump block the original sends carries the facing (or the stroke's
// direction) and the swim speed even when the swimmer only rose (capture 2026-11-02-204223, 297.1 s).
void PlayerController::swimJump(const glm::vec2& velocity) {
    m_swim = SwimState::Land;
    m_ascendKeyUsed = true;
    m_move.takeoffPosition = m_position;
    m_airborne = m_jumped = true;
    m_verticalSpeed = kSwimJumpVelocity;
    m_stateTime = 0.0f;
    beginFall(m_position.z);
    m_move.swimming = m_move.swimBackward = false;
    m_move.rising = m_move.sinking = false;
    m_swimPitch = m_move.pitch = 0.0f;
    const float angle = velocity != glm::vec2(0.0f) ? std::atan2(velocity.y, velocity.x) : m_orientation;
    m_move.launch = MoveState::Launch{
        .zSpeed = -kSwimJumpVelocity,
        .cosAngle = std::cos(angle),
        .sinAngle = std::sin(angle),
        .xySpeed = swimSpeed,
    };
}

// orig: CMovement_FallMove @ 0x007612B0 (after a contact's slide): the momentum (+0x70 direction, +0x8C speed) turns
// to the slid motion's horizontal direction and keeps only its part along that, none if it turned back or the motion
// has no horizontal part. A fall started into a wall corner so creeps along it instead of pressing on (T-0317).
void PlayerController::turnAirMomentum(const glm::vec2& slid) {
    const float l = glm::length(slid);
    const float speed = glm::length(m_airVelocity);
    if (l < kCameraPullInMin || speed <= 0.0f) {
        m_airVelocity = glm::vec2(0.0f);
        return;
    }
    const glm::vec2 dir = slid / l;
    m_airVelocity = dir * std::max(glm::dot(dir, m_airVelocity), 0.0f);
}

// Jumping and falling: the frame's `motion` (the fall's displacement over `dt`) swept contact by contact.
//
// orig: CMovement_FallMove @ 0x007612B0, one CMovement_FallSweep @ 0x00760FC0 per contact. Each contact either lands
// (a walkable triangle the unit is over), restarts the fall (rising into the shape's top plane), or slides
// (CMovement_FallSlide 0x0075E9C0). The fall time a contact spends comes from the drop below the fall's start
// (CMovement_FallContactTime 0x0075EB00), which also shortens the motion's horizontal part when the drop says less
// time passed than the horizontal share of the frame. The rest of the motion goes on along the same direction with
// the slide added to x and y, and the momentum turns along it (+0x70/+0x74, +0x8C times the cosine). No contact cap:
// a contact spending at most 0.0005 s (0x00A25098) is stuck; six in a row (counting the last that spent some) drop
// the horizontal speed and go on straight down, six more (or no horizontal motion left) land where the unit is
// (T-0475). From the second contact on, a slide that carried the unit further than the frame's own horizontal motion
// and 1.18666613 times its vertical one (0x00A37F84) lands it.
// NOLINTBEGIN(readability-function-cognitive-complexity,misc-no-recursion) one branch per test of CMovement_FallMove
// 0x007612B0 and FallSweep 0x00760FC0, in its order; recurses once per restart with less time left
void PlayerController::moveInAir(glm::vec3& p, glm::vec3 motion, float dt, float /*verticalAtStart*/) {
    constexpr float kNoProgress = 0.0005f; // 0x00A25098, seconds
    constexpr int kStuckContacts = 6;
    // Each contact spends 0.5 ms or counts towards the twelve stuck ones; this only stops rounding looping forever.
    constexpr int kMaxContacts = 256;
    m_transportContact.airStep = true;
    const float fallTime = m_fallSeconds;   // +0x80 at the frame's start
    const float zSpeed = -m_fallStartSpeed; // +0xB8, downward positive
    const glm::vec2 frameStart(p);
    const float startHorizontal = wideLength(glm::vec2(motion));
    const float startVertical = std::abs(motion.z);
    float horizontal = startHorizontal; // the horizontal length the time shares are measured against
    float length = wideLength(motion);
    float used = 0.0f;
    float accounted = dt; // the time added to the fall clock (all of it, unless the unit lands)
    int stuck = 0;
    bool straightDown = false;
    for (int contact = 0; contact < kMaxContacts && length >= kMoveEpsilon; ++contact) {
        // FallSweep 0x00760FC0: the unit direction is the motion times the float 1/length (not a division).
        const auto inverse = static_cast<float>(1.0 / static_cast<double>(length));
        const glm::vec3 dir(motion.x * inverse, motion.y * inverse, motion.z * inverse);
        const float timeSpent = fallTime + used;
        const auto hit = sweep(m_convex, p, dir, length, m_triangles, m_position);
        if (!hit) {
            p += motion;
            break;
        }
        // CMovement_FallSweep: the motion up to the contact, then the landing, the restart, or the slide.
        motion = dir * hit->distance;
        const glm::vec3 from = p;
        const bool landed = walkableContactUnder(*hit, p + motion);
        // orig: CMovement_FallSweep 0x00760FC0 with Collide_HasTopContactPlane 0x0075DE40: moving up, before the
        // jump's top (CMovement_TimeToJumpTop 0x00986E80 less the fall time so far), no further than that time at the
        // horizontal speed, and the top face among the contact planes. No test of the hit's normal.
        const float toTop = (zSpeed * (-1.0f / kGravity)) - timeSpent;
        const bool restart =
            !landed && dir.z > 0.0f && toTop > 0.0f && hit->distance <= toTop * glm::length(m_airVelocity) &&
            std::ranges::any_of(std::span(hit->planes).first(hit->planeCount),
                                [](const auto& c) { return std::abs(c.normal.z - 1.0f) < kMoveEpsilon; });
        const glm::vec3 slide = landed || restart
                                    ? glm::vec3(0.0f)
                                    : fallSlide(*hit, m_triangles, m_convex, dir, hit->distance, length, from);
        // FallMove times every contact, the landing's and the restart's too, before it moves the unit.
        float moved = hit->distance;
        const float spent = fallContactTime(dt - used, timeSpent, restart, from, motion, moved, horizontal);
        p += motion;
        used += spent;
        if (restart) {
            restartFall(m_position.z + p.z); // p is the frame's move so far, which move() adds; no time is added
            // orig: CMovement_ExecuteMove @ 0x00762E00 runs the fall step again with the milliseconds it did not use
            // (FallMove returns the whole milliseconds it spent): a fall from rest at the kept momentum.
            const float left = dt - used;
            if (left > 0.0f && left < dt) { // only with time spent: a restart that spends none ends the frame
                m_verticalSpeed = -kGravity * left;
                moveInAir(p, glm::vec3(m_airVelocity * left, fallStepRise(m_position.z + p.z, left)), left, 0.0f);
                if (m_landedAfter >= 0.0f) {
                    m_landedAfter += used; // the restarted fall's landing, counted from the frame's start
                }
            }
            return;
        }
        if (landed) {
            land();
            m_landedAfter = used;
            // orig: CMovement_FallMove 0x007612B0 hands the landing's GUID on only when it is not 0.
            if (m_triangles[hit->triangle].owner != 0) {
                m_transportContact.ground = m_triangles[hit->triangle].owner;
            }
            return;
        }
        if (dt <= used + kNoProgress) {
            break;
        }
        length -= moved;
        if (spent <= kNoProgress) {
            if (++stuck >= kStuckContacts) {
                // orig: FallMove 0x00761460: the second six, or no horizontal motion in what the last slide left
                // (local_1c, CMovement_TimeLeft against 0) - not this contact's own motion, which is 0 at distance 0.
                if (straightDown || !timeLeft(horizontal, 0.0f)) {
                    accounted = used;
                    land();
                    m_landedAfter = used;
                    break;
                }
                stuck = 0;
                straightDown = true;
                m_airVelocity = glm::vec2(0.0f);
                motion = glm::vec3(0.0f, 0.0f, dir.z * length);
                length = std::abs(motion.z);
                continue;
            }
        } else {
            stuck = 1;
        }
        motion = (dir * length) + glm::vec3(glm::vec2(slide), 0.0f);
        if (slideCarriedTooFar(contact, frameStart, glm::vec2(p), glm::vec2(motion), startHorizontal, startVertical)) {
            accounted = used;
            land();
            m_landedAfter = used;
            break;
        }
        horizontal = wideLength(glm::vec2(motion));
        turnAirMomentum(glm::vec2(motion));
        length = wideLength(motion);
    }
    // orig: FallMove 0x00761585: the fall clock (+0x80) gains the frame's time (the client's in whole milliseconds).
    if (m_airborne) {
        m_fallSeconds += accounted;
    }
}
// NOLINTEND(readability-function-cognitive-complexity,misc-no-recursion)

// orig: CMovement_FallContactTime @ 0x0075EB00. The fall time a contact's `motion` (from `from`, `moved` long)
// spends: the time the drop below the fall's start says (CMovement_FallTimeFromDrop 0x00988280, the way-up root while
// FUN_0075E040 allows it) less the time already spent, at most `timeLeft`. A contact no later than that is no motion
// at all. When the horizontal share of the time left (the motion's horizontal part over `horizontal`) is longer, the
// motion's x and y shrink to the time the drop allows.
float PlayerController::fallContactTime(float timeLeft, float timeSpent, bool restart, const glm::vec3& from,
                                        glm::vec3& motion, float& moved, float horizontal) const {
    const float zSpeed = -m_fallStartSpeed;
    // orig: FUN_0075E040 @ 0x0075E040: the way up still applies after a restart, and when the fall started upward and
    // its top is not behind this contact (by time, or by the horizontal distance to it at +0x8C).
    bool rising = true;
    if (restart) {
        rising = true;
    } else if (zSpeed > 0.0f) {
        rising = false;
    } else {
        const float toTop = zSpeed * (-1.0f / kGravity);
        if (toTop <= timeLeft + timeSpent) {
            if (toTop < timeSpent) {
                rising = false;
            } else {
                const float ahead = (toTop - timeSpent) * glm::length(m_airVelocity);
                rising = ahead * ahead > glm::dot(glm::vec2(motion), glm::vec2(motion));
            }
        }
    }
    float share = 0.0f;
    if (horizontal > kMoveEpsilon) {
        share = (glm::length(glm::vec2(motion)) / horizontal) * timeLeft;
    }
    const auto drop = static_cast<float>(m_fallStartZ - (m_position.z + from.z)) - motion.z;
    const float at = fallTimeFromDrop(drop, zSpeed, rising);
    if (at <= timeSpent) {
        motion = glm::vec3(0.0f);
        moved = 0.0f;
        return 0.0f;
    }
    const float spent = at - timeSpent;
    if (timeLeft <= spent) {
        return timeLeft;
    }
    if (spent < share) {
        const float scale = spent / share;
        motion.x *= scale;
        motion.y *= scale;
        moved = glm::length(motion);
    }
    return spent;
}

// orig: CMovement_IsWalkableContactUnder @ 0x0075D340: the contact triangle is walkable (normal above cos 50) and the
// point the motion reaches, `at`, is over it (CMovement_IsOverTriangle 0x0075D0A0: within 1/12 yard, 0x00A37F38, of
// each edge's side plane). A walkable face met edge-on by a side of the box (the abbey door's plinth top, T-0553) is
// no landing.
bool PlayerController::walkableContactUnder(const SweepHit& hit, const glm::vec3& at) const {
    const auto& t = m_triangles[hit.triangle];
    return t.normal.z > kWalkableNormalZ && overTriangle(t, at);
}

// orig: CMovement_FallMove 0x007612B0 at 0x007617AB: FallingFar (+0x44 | 0x2000), fall time +0x80 = 0, zSpeed +0xB8 =
// 0, fall start z +0x84 = here. The packets from now on carry zSpeed 0 and the momentum (+0x70/+0x74, +0x8C) as it is.
void PlayerController::restartFall(double z) {
    m_verticalSpeed = 0.0f;
    beginFall(z);
    m_fallReset = true;
    m_move.fallingFar = true; // sticky until the landing (updateMoveState)
    const float speed = glm::length(m_airVelocity);
    const float angle = speed > 0.0f ? std::atan2(m_airVelocity.y, m_airVelocity.x) : m_move.takeoffAngle;
    m_move.launch = MoveState::Launch{
        .zSpeed = 0.0f,
        .cosAngle = std::cos(angle),
        .sinAngle = std::sin(angle),
        .xySpeed = speed,
    };
}

float PlayerController::fallStepRise(double z, float dt) const {
    const auto ms = static_cast<float>(std::lrint((static_cast<double>(m_fallSeconds) + dt) * 1000.0));
    const float seconds = ms * 0.001f; // FUN_00987050: whole ms times the float 0.001 (0x009E1134)
    const double drop = fallDrop(seconds, -m_fallStartSpeed);
    return static_cast<float>(-((z - m_fallStartZ) + drop));
}

void PlayerController::beginFall(double z) {
    m_fallStartZ = z;
    m_fallStartSpeed = m_verticalSpeed;
    m_fallSeconds = 0.0f;
}

// orig: CMovement_CollisionQueryFlags 0x0075E3D0: for Flying it returns base | 0x200 when MovementFlags2 0x4000
// is set (only the MFBO flight bounds, TerrainCollision::flightBoundTriangles), otherwise base | 0x20200 - the
// 0x20000 liquids' surfaces as they are (facing up) too. That bit comes from move event 0x38/0x39 in
// CGUnit_ApplyMoveEvent 0x006ED0F0 (SMSG_MOVE_SET/UNSET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY 0x33E/0x33F, acked with
// 0x340); AzerothCore never sends those opcodes, so this is static RE, not a live comparison. Without the bit a
// flier stops on the water as on ground.
void PlayerController::gatherFlightCollision(const glm::vec3& lo, const glm::vec3& hi) {
    if (!m_flying) {
        return;
    }
    if (m_flightBounds) {
        m_flightBounds(m_position, lo, hi, m_triangles);
    }
    if (m_liquidCollision && !canTransitionSwimFly) {
        // The client's liquid triangles face up as the query gives them (the swim ceiling negates them); ours come in
        // either winding (gatherLiquidCeiling), so turn the down-facing ones over.
        const auto first = static_cast<std::ptrdiff_t>(m_triangles.size());
        m_liquidCollision(m_position, lo, hi, m_triangles);
        for (auto& t : std::ranges::subrange(m_triangles.begin() + first, m_triangles.end())) {
            if (t.normal.z < 0.0f) {
                t = CollisionTriangle::make(t.v[0], t.v[2], t.v[1]).value_or(t);
            }
        }
    }
}

// orig: CMovement_CollisionQueryFlags 0x0075E3D0's other liquid bit. WaterWalking (0x10000000) without Swimming
// (0x200000) adds query flag 0x10000 when the movement's pitch (+0x24) is above -0.6457718 (0x00A37F60) or flags2
// (+0x48) has 0x200. CMap_QueryCollision's liquid step (0x007A5A60 for chunks, 0x007C94B0 for WMO groups) then keeps
// only LiquidType records with byte +8 & 0x4: World's waterWalkCollisionTriangles has already applied that filter.
// A flier's 0x20000 is handled by gatherFlightCollision instead, where every liquid is kept.
void PlayerController::gatherWaterWalkCollision(const glm::vec3& lo, const glm::vec3& hi) {
    if (!waterWalking || !m_waterWalkCollision || m_flying || swimming()) {
        return;
    }
    // The server's SMSG_MOVE_WATER_WALK/LAND_WALK flag is what CMovement's MovementFlags bit holds; the
    // remaining flags (including Swimming) come from this frame's move state. m_move.pitch is the pitch our
    // mover reports (0 on the ground), i.e. CMovement+0x24, so the comparison is the client's.
    const std::uint32_t flags = movementFlags() | waterWalkFlag::kMovement;
    if (!waterWalkAddsLiquids(flags, moverFlags2, m_move.pitch)) {
        return;
    }
    const auto first = static_cast<std::ptrdiff_t>(m_triangles.size());
    m_waterWalkCollision(m_position, lo, hi, m_triangles);
    // Our liquid grid's triangles face down; the ground step needs them face up, as the client's 0x10000 query gives
    // them. A callback that already returns them up-facing is left alone.
    for (auto& t : std::ranges::subrange(m_triangles.begin() + first, m_triangles.end())) {
        if (t.normal.z < 0.0f) {
            t = CollisionTriangle::make(t.v[0], t.v[2], t.v[1]).value_or(t);
        }
    }
}

// orig: FUN_0075F520 (CMovement_HoverStep's ground probe): the unit's shape swept straight down by twice the hover
// height from `p`. Ground closer than the hover height that is not walkable (FUN_0075B6C0) counts as the hover height
// away; closer than the collision skin, as none.
PlayerController::HoverGround PlayerController::hoverGround(const glm::vec3& p) const {
    HoverGround g{.distance = 2.0f * hoverHeight};
    if (const auto hit = sweep(m_convex, p, glm::vec3(0.0f, 0.0f, -1.0f), g.distance, m_triangles, m_position)) {
        const auto& t = m_triangles[hit->triangle];
        g.nothing = false;
        g.owner = t.owner;
        g.distance = hit->distance;
        if (g.distance < hoverHeight && !walkable(t)) {
            g.distance = hoverHeight;
        }
    }
    if (g.distance < kCollisionSkin) {
        g.distance = 0.0f;
    }
    return g;
}

// orig: CMovement_HoverStep @ 0x00762980. Without ground within twice the hover height the hover falls (returns false).
// Otherwise the move rises or sinks towards the hover height, by at most kHoverRate (0x00A37F90) a second, and is swept
// in one go: a walkable contact slides the rest along its plane with a 0.001 push-off, any other wall-slides
// (CMovement_WallSlide). A contact taking under a millisecond of the move counts as short; six in a row, or the move's
// time running out, end it (the client's CMovement_BeginFall(0) there only notes the fall-start fields). Only a move
// that slid along nothing hands CMovement_UpdateTransport the ground's owner (the last contact's, else the probe's).
bool PlayerController::moveHovering(glm::vec3& p, const glm::vec2& step, float dt) {
    constexpr int kMaxShortMoves = 6;
    constexpr float kMinTimeMs = 1.0f;
    const HoverGround ground = hoverGround(p);
    if (ground.nothing) {
        return false;
    }
    const float limit = dt * kHoverRate;
    const float lift = std::clamp(hoverHeight - ground.distance, -limit, limit);
    glm::vec3 motion(step, lift);
    float length = glm::length(motion);
    if (length < kCameraPullInMin) {
        m_transportContact.ground = ground.owner;
        return true;
    }
    glm::vec3 dir = motion / length;
    const float timeMs = dt * 1000.0f;
    float usedMs = 0.0f;
    int shortMoves = 0;
    bool slid = false;
    std::uint32_t owner = ground.owner;
    for (;;) {
        const auto hit = sweep(m_convex, p, dir, length, m_triangles, m_position);
        if (!hit) {
            p += dir * length;
            break;
        }
        const auto& t = m_triangles[hit->triangle];
        if (t.owner != 0) {
            owner = t.owner;
        }
        p += dir * hit->distance;
        const float spentMs = (hit->distance / length) * (timeMs - usedMs);
        length -= hit->distance;
        if (spentMs + kCameraPullInMin <= 1.0f) {
            if (++shortMoves >= kMaxShortMoves) {
                return true;
            }
        } else {
            shortMoves = 1;
            usedMs += spentMs;
        }
        if (timeMs - usedMs < kMinTimeMs) {
            if (slid || std::abs(timeMs - usedMs) >= kCameraPullInMin) {
                return true;
            }
            m_transportContact.ground = owner;
            return true;
        }
        const glm::vec3 rest = dir * length;
        glm::vec3 offset;
        bool stoppedClimb = false;
        if (walkableContact(t, p, stoppedClimb)) {
            offset = t.normal * ((-glm::dot(t.normal, dir) * length) + kMinMove);
        } else {
            offset = wallSlide(dir, length, glm::length(glm::vec2(rest)), t.normal);
        }
        slid = true;
        motion = rest + offset;
        length = glm::length(motion);
        if (length < kCameraPullInMin) {
            return true;
        }
        dir = motion / length;
    }
    if (!slid) {
        m_transportContact.ground = owner;
    }
    return true;
}

} // namespace ow::world
