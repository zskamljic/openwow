#include "ow/world/player.hpp"

#include "ow/db/dbc_schemas.hpp"
#include "ow/world/equipment.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <span>
#include <utility>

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

std::uint16_t readyAnimation(const Equipment& equipment, core::FunctionRef<std::uint16_t(std::uint16_t)> play) {
    using EquipmentSlot::MainHand;
    using EquipmentSlot::OffHand;
    // FUN_00714DD0's switch cases: its one-hand list differs from the swing's (fist weapons 13, daggers 15 and fishing
    // poles 20 stand Ready1H; spears 17 Ready2HL, not 20).
    constexpr std::array<std::uint8_t, 8> kReadyOneHand{0, 4, 7, 11, 13, 14, 15, 20};
    constexpr std::array<std::uint8_t, 3> kReadyLongReach{6, 10, 17};
    const auto slot = equipment.itemClass(MainHand) == db::schema::ItemClass::kWeaponId ? MainHand : OffHand;
    std::uint16_t ready = anim::kReadyUnarmed;
    if (equipment.itemClass(slot) == db::schema::ItemClass::kWeaponId) {
        const auto sub = equipment.itemSubclass(slot);
        if (contains(kReadyOneHand, sub)) {
            ready = anim::kReady1H;
        } else if (contains(kTwoHandSubclasses, sub)) {
            // As the swing: any item in the off hand (vtable +0x12C(1)) holds a two-hander one-handed.
            ready = equipment.itemClass(OffHand) != 0 ? anim::kReady1H : anim::kReady2H;
        } else if (contains(kReadyLongReach, sub)) {
            ready = anim::kReady2HL;
        }
    }
    return play(ready);
}

PlayerController::PlayerController(glm::dvec3 position, float orientation)
    : m_position(position), m_orientation(orientation), m_cameraYaw(orientation) {}

void PlayerController::teleport(const glm::dvec3& position, float orientation) {
    m_position = position;
    m_moveRestart = true; // placed from outside: the move starts again here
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
    m_moveRestart = true; // placed from outside: the move starts again here
    // The camera turns with us: our camera yaw is a world angle, and mouse steering sets the facing from it.
    m_cameraYaw += orientation - m_orientation;
    m_orientation = orientation;
}

void PlayerController::followServerPath(const glm::dvec3& position, float orientation) {
    m_onServerPath = true;
    m_position = position;
    m_moveRestart = true; // placed from outside: the move starts again here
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
    setAirMomentum({});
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
    setAirMomentum({.direction = direction, .speed = horizontalSpeed});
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

void PlayerController::swing(std::uint16_t animation, float seconds) {
    if (m_dead || seconds <= 0.0f) {
        return;
    }
    if (m_swingHold > 0.0f) { // 0x007387AF: a combat animation (0x0071D590) over a combat one
        if (m_swingRate == 1.0f) {
            m_swingRate = 2.0f; // the rest plays at twice the speed
            m_swingHold *= 0.5f;
        }
        m_swingQueued = animation;
        m_queuedSeconds = seconds;
        return;
    }
    m_swingAnim = animation;
    m_swingHold = seconds;
    m_swingRate = 1.0f;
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

// The client's fall constants as it stores them (0x00A37F8C, 0x00AA33D4, 0x00AA33D8, 0x00AA33AC): 1/g, 2/g, 2g, g/2.
constexpr double kInverseG = 0x1.a8a6d4p-5f;
constexpr double kTwoOverG = 0x1.a8a6d4p-4f;
constexpr double kTwoG = 0x1.34a85ep+5f;
constexpr double kHalfGStored = 0x1.34a85ep+3f;

// orig: FUN_00988220 @ 0x00988220: the time a fall from rest takes to drop `drop`, at most terminal speed. All on the
// x87 stack: the result is not rounded.
double fallTimeFromRest(float drop) {
    constexpr double kTerminal = kFallTerminalSpeed;
    const double toTerminal = kInverseG * kTerminal;
    const double terminalDrop = toTerminal * kTerminal * 0.5;
    if (!(static_cast<double>(drop) < terminalDrop)) {
        return toTerminal + ((static_cast<double>(drop) - terminalDrop) / kTerminal);
    }
    if (!(0.0 < drop)) {
        return 0.0;
    }
    return std::sqrt(static_cast<double>(drop) * kTwoOverG);
}

// orig: CMovement_FallTimeFromDrop @ 0x00988280: the fall time at which a fall that started with vertical speed
// `zSpeed` (downward positive, CMovement +0xB8, capped by the kTerminal speed) has dropped `drop` below its start
// (+0x84): drop = zSpeed t + g/2 t^2, on the x87 stack (not rounded). Not `rising`: the later root, which past the
// kTerminal speed goes on at that speed. `rising`: the earlier root when it is not negative, else 0 (0x00988351: the
// later root is popped before the test; Ghidra's C reads it as returning the later one).
double fallTimeFromDrop(float drop, float zSpeed, bool rising) {
    const double v = std::min(zSpeed, kFallTerminalSpeed);
    if (std::abs(v) < static_cast<double>(kAngleEpsilon)) {
        return fallTimeFromRest(drop);
    }
    const double inside = (v * v) + (kTwoG * static_cast<double>(drop));
    const double root = 0.0 < inside ? std::sqrt(inside) : 0.0;
    const double up = (-v - root) * kInverseG;
    if (rising) {
        return 0.0 <= up ? up : 0.0;
    }
    const double down = (root - v) * kInverseG;
    constexpr double kTerminal = kFallTerminalSpeed;
    const double atTerminal = (kTerminal - v) * kInverseG;
    if (!(down > atTerminal)) {
        return down;
    }
    const double dropAtTerminal = (v + (atTerminal * kHalfGStored)) * atTerminal;
    return atTerminal + ((static_cast<double>(drop) - dropAtTerminal) / kTerminal);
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
void PlayerController::moveAfterLanding(std::uint32_t frameMs, const GroundMotion& keyMotion,
                                        const glm::vec2& keyVelocity, const CollisionFn& collide) {
    if (m_landedAfter < 0.0f || m_airborne) {
        return;
    }
    const auto usedMs = static_cast<std::uint32_t>(std::nearbyint(m_landedAfter * 1000.0f));
    if (usedMs < frameMs) {
        const float left = static_cast<float>(frameMs - usedMs) * 0.001f;
        // The landing restarted the move (CMovement_Land): the rest is the offset after those ms from where it landed.
        const bool plain = keyMotion.speed != 0.0f && !m_flying && !swimming();
        move(left, plain ? stepToTarget(frameMs - usedMs, keyMotion) : keyVelocity * left, collide);
    }
}

// orig: CMovement_RequestStop @ 0x0098C8D0, on letting go of forward or backward: a climb (+0x44 0x04000000) ends,
// and unless FUN_006EABA0 says the unit cannot fall (swimming, flying, falling, rooted; or a transport's flags, which
// we do not have) it falls from rest where it is (CMovement_StartJump(0)). Falling now, the stop waits for the landing
// (PendingStop 0x4000, CMovement_ApplyPendingOnLanding): the fall keeps the held keys' motion and momentum.
// Dead: we lie where we fell and nothing moves us. The ghost the server makes of us afterwards is a different thing -
// it walks, slowly - so only the death itself takes the keys away.
void PlayerController::updateDead(PlayerInput in, float dt) {
    in.forward = in.backward = in.strafeLeft = in.strafeRight = false;
    in.jump = false;
    m_airborne = m_jumped = false;
    m_verticalSpeed = 0.0f;
    updateMoveState(in, kNoMotion, glm::vec2(0.0f), false, false, dt);
    updateModelYaw(dt, in);
    // No updateAnimation() call: the death pose stays until we are back on our feet.
    updateCombat(dt);
}

void PlayerController::requestStop() {
    if (!m_stepping) {
        return;
    }
    m_stepping = false;
    if (!m_airborne && !swimming() && !m_flying && !rooted) {
        const GroundMotion held = m_keyMotion;
        fallFrom(glm::vec3(0.0f));
        m_airMotion = m_heldKeys;
        setAirMomentum(held);
    }
}

void PlayerController::jump() {
    m_airborne = m_jumped = true;
    m_verticalSpeed = kJumpVelocity;
    m_stateTime = 0.0f;
    beginFall(m_position.z);
    m_move.launch.reset();
    m_move.takeoffPosition = m_position;
}

// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per movement mode, in the client's order
void PlayerController::update(float frameSeconds, const PlayerInput& input, const CollisionFn& collide) {
    const std::uint32_t ms = advanceClock(frameSeconds);
    const float dt = static_cast<float>(ms) * 0.001f;
    PlayerInput in = input;
    if (rooted) {
        in.forward = in.backward = in.strafeLeft = in.strafeRight = in.jump = false;
    }
    if (m_dead) {
        updateDead(in, dt);
        return;
    }
    // On a server spline the server moves us: no keys, just the run (the app places us every frame).
    if (m_onServerPath) {
        updateMoveState(kNoKeys, kNoMotion, glm::vec2(0.0f), false, false, dt);
        updateModelYaw(dt, {});
        m_animation = serverPathAnimation();
        m_readyChosen = false; // moving: CGUnit_C_MoveAnimation chose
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
    if (fwd == 0.0f && (m_heldKeys.forward || m_heldKeys.backward)) {
        requestStop();
    }
    const bool wasAirborne = m_airborne;
    m_stateTime += dt;
    // While swimming the key ascends instead (Script_JumpOrAscendStart 0x005FBF80: no jump while swimming or flying);
    // hovering it does nothing (CMovement_Jump 0x009883F0 refuses the key's jump with Hover unless swimming).
    // orig: CMovement_Jump @ 0x009883F0 (docs/re/vehicles.md): a mover with MovementFlags2 0x2 (a vehicle) refuses
    // the key's jump outright (the flag2 & 2 == 0 gate before CMovement_StartJump).
    if (!m_flying && !swimming() && !m_airborne && !hover && !noJumping && in.jump) {
        jump();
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
    const auto keyMotion = groundMotion(fwd, side, in.walk);
    const bool keysPlain = velocity == keyMotion.direction * keyMotion.speed;
    m_keyMotion = keysPlain ? keyMotion : GroundMotion{}; // what a landing this frame moves on with (land())
    if (wasAirborne && m_airborne) {
        if (m_airMotion == MoveState::Motion{} && moving) {
            m_airMotion = keys;
            setAirMomentum(groundMotion(fwd, side, true));
            m_moveRestart = true; // orig: CMovement_StartForwardBackward 0x00988A20 restarts the move
            airStart = true;
        }
        velocity = m_airVelocity;
    }
    if (!wasAirborne) {
        // a jump's or a fall's momentum, which moveInAir() turns along what it slides on
        setAirMomentum(keysPlain
                           ? keyMotion
                           : GroundMotion{
                                 .direction = glm::length(velocity) > 0.0f ? glm::normalize(velocity) : glm::vec2(0.0f),
                                 .speed = glm::length(velocity),
                             });
    }
    // On the ground with the keys' own motion, and in the air with the momentum, the step is the client's: toward the
    // move start plus its offset (turning follows arcs there, CMovement_OffsetAt's other cases, which we do not port:
    // we restart the move every frame).
    const bool chained = !m_flying && !swimming() && (m_airborne || (!wasAirborne && keysPlain));
    if (chained) {
        if (!m_airborne && in.turnLeft != in.turnRight && !in.steer) {
            m_moveRestart = true;
        }
        move(dt, stepToTarget(ms, m_airborne ? m_airMomentum : keyMotion), collide);
    } else {
        m_moveRestart = true;
        move(dt, velocity * dt, collide);
    }
    const bool keysOwnMotion = keyVelocity == keyMotion.direction * keyMotion.speed;
    moveAfterLanding(ms, keysOwnMotion ? keyMotion : GroundMotion(), keyVelocity, collide);
    updateCameraWater(dt, in);
    // Jumped, or a fall move() started: the fall start is where it began (CMovement_StartJump @ 0x00988370 copies
    // the position the step had reached into +0x84), set there.
    if (!wasAirborne && m_airborne) {
        m_airMotion = keys;
    }
    m_heldKeys = keys;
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
// NOLINTEND(readability-function-cognitive-complexity)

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
    m_readyChosen = !moving && m_attacking; // the ready stance of a swimmer is SwimIdle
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

// A reported swing (swing()) takes precedence over the movement animation while it plays: the client plays it there
// too (CGUnit_C_PlayAnimation's split puts it on the upper body of a moving unit), and it keeps walking either way.
// The swing's end (CGUnit_C_OnModelAnimationEnd 0x0073BBD0 -> the chooser): a waiting swing plays when the chooser
// reaches CGUnit_C_EmoteStateAnimation 0x0071E0D0 (we have an attack target, and nothing before it chose).
void PlayerController::updateCombat(float dt) {
    if (m_swingHold > 0.0f) {
        m_swingHold = std::max(0.0f, m_swingHold - dt);
        if (m_swingHold > 0.0f) {
            m_animation = m_swingAnim;
            return;
        }
        m_swingRate = 1.0f;
        const auto queued = std::exchange(m_swingQueued, std::uint16_t{0});
        if (queued != 0 && m_readyChosen && !m_dead) {
            m_swingAnim = queued;
            m_swingHold = m_queuedSeconds;
            m_animation = queued;
            m_standAnimation.reset();
            return;
        }
    }
    if (isAttackSwing(m_animation)) {
        m_animation = m_spellAnimation.value_or(m_attacking && m_ready ? *m_ready : anim::kStand);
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
PlayerController::GroundMotion PlayerController::groundMotion(float fwd, float side, bool walk) const {
    glm::vec2 dir(fwd, side);
    if (dir == glm::vec2(0.0f)) {
        return {};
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
    return {.direction = glm::vec2(c * dir.x - s * dir.y, s * dir.x + c * dir.y), .speed = speed};
}

glm::vec2 PlayerController::groundVelocity(float fwd, float side, bool walk) const {
    const auto m = groundMotion(fwd, side, walk);
    return m.direction * m.speed;
}

// orig: CMovement_MoveFrame @ 0x006EAC40 and CMovement_MoveToOffset @ 0x006E9E20 (docs/re/collision.md "The move
// start"): the client does not step speed * ms. It adds the frame's ms to those since the move began (+0x60), takes the
// offset from the move start after that long (CMovement_OffsetLinear 0x009876B0: direction * float(ms * 0.001) * speed,
// stored as floats), and moves by (start + offset) - position, that sum in double and the step stored as floats. A step
// the collision shortened is made up next frame unless the move restarted.
glm::vec2 PlayerController::stepToTarget(std::uint32_t ms, const GroundMotion& motion) {
    const auto here = glm::vec2(glm::vec3(m_position));
    if (m_moveRestart || motion.direction != m_moveMotion.direction || motion.speed != m_moveMotion.speed) {
        m_moveStart = here;
        m_moveMotion = motion;
        m_moveMs = 0;
        m_moveRestart = false;
    }
    m_moveMs += ms;
    const auto seconds = static_cast<double>(static_cast<float>(m_moveMs) * 0.001f);
    glm::vec2 step(0.0f);
    for (int i = 0; i < 2; ++i) {
        const auto offset =
            static_cast<float>(static_cast<double>(motion.direction[i]) * seconds * static_cast<double>(motion.speed));
        // CMovement_MoveToOffset keeps the target on the x87 stack (0x006E9E38 FST stores a copy): only the step is a
        // float.
        const double target = static_cast<double>(m_moveStart[i]) + static_cast<double>(offset);
        step[i] = static_cast<float>(target - static_cast<double>(here[i]));
    }
    return step;
}

namespace {

// orig: CMovement_ExecuteMove @ 0x00762E00 (0x00762E80..0x00762EE5): the move it hands the ground and fall steps is a
// float unit direction (the step times 1 / its length, on the x87 stack) and a float length, the frame's seconds times
// the step's speed (its length over those seconds, stored as a float at 0x00762EB7).
struct ClientMove {
    glm::vec2 unit{0.0f};
    float length = 0.0f;
};
ClientMove clientMove(const glm::vec2& step, float dt) {
    const double stepLength =
        std::sqrt((static_cast<double>(step.y) * step.y) + (static_cast<double>(step.x) * step.x));
    if (stepLength < static_cast<double>(kCameraPullInMin)) {
        return {};
    }
    const auto ms = static_cast<float>(std::lround(dt * 1000.0f));
    const double seconds = static_cast<double>(ms) * static_cast<double>(0.001f);
    const auto speed = static_cast<float>(stepLength / seconds);
    const double inverse = 1.0 / stepLength;
    return {
        .unit = glm::vec2(static_cast<float>(step.x * inverse), static_cast<float>(step.y * inverse)),
        .length = static_cast<float>(seconds * static_cast<double>(speed)),
    };
}

} // namespace

// orig: CMovement_GatherMoveCollision @ 0x0075FF90 (the box at 0x00CA1660, docs/re/collision.md "The gather box"): the
// shape's bounds at the unit's float position (CMovement_CollisionBounds 0x0075CD00); falling, joined with them moved
// by the step (its z the fall's own) and widened by -1.18666613 (0x00A37F80) times a drop; on the ground, joined with
// them moved by the step-up probe plus the step and with a flat square at the step's middle (radius * sqrt 2,
// 0x00A37F7C, plus half the step), raised by max(step, two step heights) and lowered by the step * tan 50 plus a step
// height; then grown by the skin. Relative to m_position.
std::pair<glm::vec3, glm::vec3> PlayerController::gatherBox(const glm::vec2& step, float dt) const {
    const glm::vec3 pos(m_position);
    const float r = m_shape.radius;
    const glm::vec3 baseLo(pos.x - r, pos.y - r, pos.z);
    const glm::vec3 baseHi(pos.x + r, pos.y + r, m_shape.height + pos.z);
    glm::vec3 lo = baseLo;
    glm::vec3 hi = baseHi;
    const auto unite = [&](const glm::vec3& a, const glm::vec3& b) {
        lo = glm::min(lo, a);
        hi = glm::max(hi, b);
    };
    const auto moved = [](const glm::vec3& v, const glm::dvec3& by) { return glm::vec3(glm::dvec3(v) + by); };
    const auto split = clientMove(step, dt);
    const auto length = static_cast<double>(split.length);
    if (m_airborne) {
        const glm::dvec3 motion(static_cast<double>(split.unit.x) * length, static_cast<double>(split.unit.y) * length,
                                static_cast<double>(fallStepRise(m_position.z, dt)));
        unite(moved(baseLo, motion), moved(baseHi, motion));
        const float widen = static_cast<float>(motion.z) * -1.18666613f;
        if (widen > 0.0f) {
            lo.x -= widen;
            hi.x += widen;
            lo.y -= widen;
            hi.y += widen;
        }
    } else {
        const double probe =
            static_cast<double>(std::max(r + kCollisionSkin, m_shape.stepHeight * kStepProbe)) + length;
        const glm::dvec3 ahead(static_cast<double>(split.unit.x) * probe, static_cast<double>(split.unit.y) * probe,
                               0.0);
        unite(moved(baseLo, ahead), moved(baseHi, ahead));
        const float half = split.length * 0.5f;
        const glm::vec3 middle((split.unit.x * half) + pos.x, (split.unit.y * half) + pos.y, (0.0f * half) + pos.z);
        const float across = (r * std::numbers::sqrt2_v<float>)+half;
        unite({middle.x - across, middle.y - across, middle.z}, {middle.x + across, middle.y + across, middle.z});
        const double up = std::max(length, static_cast<double>(m_shape.stepHeight + m_shape.stepHeight));
        hi.z = static_cast<float>(up + static_cast<double>(hi.z));
        lo.z = static_cast<float>(static_cast<double>(lo.z) - ((length * static_cast<double>(kStepProbe)) +
                                                               static_cast<double>(m_shape.stepHeight)));
    }
    lo -= glm::vec3(kCollisionSkin);
    hi += glm::vec3(kCollisionSkin);
    return {glm::vec3(glm::dvec3(lo) - m_position), glm::vec3(glm::dvec3(hi) - m_position)};
}

// The frame's movement against the triangles it can reach, gathered relative to the start position
// (the client gathers them the same way, once per move: CMovement_GatherMoveCollision @ 0x0075FF90).
void PlayerController::move(float dt, const glm::vec2& step, const CollisionFn& collide) {
    m_position = glm::dvec3(glm::vec3(m_position)); // the client's unit holds its position as floats (addMove)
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
    // A hover looks twice its height down for the ground and may rise by its rate (CMovement_HoverStep's probe).
    const bool hovering = hover && !m_airborne;
    const float rise = hovering ? kHoverRate * dt : 0.0f;
    m_triangles.clear();
    auto [lo, hi] = gatherBox(step, dt);
    if (hovering) {
        lo.z = std::min(lo.z, -((2.0f * hoverHeight) + rise + kGatherMargin));
        hi.z = std::max(hi.z, m_shape.height + m_shape.stepHeight + rise + kGatherMargin);
    }
    const bool loaded = collide(m_position, lo, hi, m_triangles);
    if (loaded) {
        gatherWaterWalkCollision(lo, hi);
    }
    // CMovement_GatherMoveCollision keeps the box it queried (0x00CA1660), in world floats; the sweeps check it.
    m_cacheLo = glm::vec3(m_position + glm::dvec3(lo));
    m_cacheHi = glm::vec3(m_position + glm::dvec3(hi));
    m_collide = loaded ? &collide : nullptr;
    struct ForgetCollide { // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members) a scope guard on the member
        explicit ForgetCollide(const CollisionFn*& c) : collide(c) {}
        ForgetCollide(const ForgetCollide&) = delete;
        ForgetCollide(ForgetCollide&&) = delete;
        ForgetCollide& operator=(const ForgetCollide&) = delete;
        ForgetCollide& operator=(ForgetCollide&&) = delete;
        ~ForgetCollide() { collide = nullptr; }
        const CollisionFn*& collide;
    };
    const ForgetCollide forget{m_collide};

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
        // FallStep 0x007618B0 multiplies ExecuteMove's direction and length back on the x87 stack (clientMove).
        const auto split = clientMove(step, dt);
        const glm::vec2 horizontal(static_cast<float>(static_cast<double>(split.unit.x) * split.length),
                                   static_cast<float>(static_cast<double>(split.unit.y) * split.length));
        moveInAir(p, glm::vec3(horizontal, fallStepRise(m_position.z + p.z, dt)), dt, vz);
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
    m_readyChosen = false;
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
    } else if (m_spellAnimation) {
        m_animation = *m_spellAnimation;
    } else if (m_attacking && m_ready) {
        // orig: CGUnit_C_EmoteStateAnimation 0x0071E0D0, ahead of turning and the stand state: SwimIdle while the
        // flags have Swimming or Flying (0x2200000), else FUN_00714DD0's stance (setReady).
        m_readyChosen = true;
        m_animation = (flags & (moveFlag::kSwimming | moveFlag::kFlying)) != 0 ? anim::kSwimIdle : *m_ready;
    } else if (turning && m_standState == stand::kStand) {
        m_animation = *turning;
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
    // orig: CMovement_Land 0x00988490 restarts the move where it lands, with the direction and speed from the keys.
    m_moveRestart = true;
    setAirMomentum(m_keyMotion);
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
    // The client's x87 arithmetic (0x0075E29E..0x0075E3A3): the unit outward vector stays on the stack (its float
    // copies are not used), the push-off and the horizontal cap are worked there too; only the result is stored.
    double outX = n.x;
    double outY = n.y;
    const double out2 = (outY * outY) + (outX * outX);
    if (static_cast<double>(kAngleEpsilon) < out2) {
        const double inverse = 1.0 / std::sqrt(out2);
        outX *= inverse;
        outY *= inverse;
    }
    double into = (((-static_cast<double>(n.y) * dir.y) + (-static_cast<double>(n.z) * dir.z)) +
                   (-static_cast<double>(n.x) * dir.x)) *
                  static_cast<double>(length);
    const double across = ((static_cast<double>(n.y) * outY) + (static_cast<double>(n.x) * outX)) +
                          (static_cast<double>(n.z) * 0.0); // n.z * 0x009E418C (0)
    if (std::abs(across) >= static_cast<double>(kAngleEpsilon)) {
        into /= across;
    }
    const double push = into + static_cast<double>(kMinMove);
    glm::vec2 offset(static_cast<float>(outX * push), static_cast<float>(outY * push));
    const double forwardX = static_cast<double>(dir.x) * length;
    const double forwardY = static_cast<double>(length) * dir.y;
    const double totalX = forwardX + offset.x;
    const double totalY = forwardY + offset.y;
    const double total2 = (totalX * totalX) + (totalY * totalY);
    const auto cap = static_cast<double>(horizontalLeft);
    if (cap * cap < total2) {
        const double scale = cap / std::sqrt(total2);
        offset =
            glm::vec2(static_cast<float>((totalX * scale) - forwardX), static_cast<float>((totalY * scale) - forwardY));
    }
    return {offset, 0.0f};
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
        if (overTriangle(t, glm::dvec3(glm::vec3(m_position + glm::dvec3(p))))) {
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
float PlayerController::climbOffset(const glm::vec3& dir, float& length, const SweepHit& hit, glm::vec3 n,
                                    double z) const {
    constexpr float kHuge = 1e30f;
    if (n.z <= kWalkableNormalZ) {
        const auto ride = pyramidContactNormal(hit);
        if (ride && glm::dot(*ride, *ride) >= kAngleEpsilon) {
            n = -*ride;
        }
    }
    // 0x0075E143..0x0075E1AF: the rise on the x87 stack, ((-nz dz + -ny dy) + -nx dx) * length / nz, kept as a float;
    // a clamp scales the length by (length / rise) * limit there too.
    const double along = (((-static_cast<double>(n.z) * dir.z) + (-static_cast<double>(n.y) * dir.y)) +
                          (-static_cast<double>(n.x) * dir.x)) *
                         static_cast<double>(length);
    float rise = 0.0f;
    if (std::abs(n.z) >= kAngleEpsilon) {
        rise = static_cast<float>(along / static_cast<double>(n.z));
    } else {
        rise = along < 0.0 ? -kHuge : kHuge;
    }
    if (m_stepping && rise < 0.0f) {
        length = 0.0f;
        return stepHeightLeft(z);
    }
    const float left = stepHeightLeft(z);
    if (rise > left) {
        length = static_cast<float>((static_cast<double>(length) / rise) * left);
        rise = left;
    } else if (rise < -m_shape.stepHeight) {
        length = static_cast<float>(-((static_cast<double>(length) / rise) * m_shape.stepHeight));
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
    bool airborne, jumped, stepping, fallReset, moveRestart;
    float verticalSpeed, stateTime, fallStartSpeed, fallSeconds;
    double fallStartZ, stepStartZ;
    glm::vec2 airVelocity;
    GroundMotion airMomentum;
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
        .moveRestart = m_moveRestart,
        .verticalSpeed = m_verticalSpeed,
        .stateTime = m_stateTime,
        .fallStartSpeed = m_fallStartSpeed,
        .fallSeconds = m_fallSeconds,
        .fallStartZ = m_fallStartZ,
        .stepStartZ = m_stepStartZ,
        .airVelocity = m_airVelocity,
        .airMomentum = m_airMomentum,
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
    m_moveRestart = s.moveRestart;
    m_verticalSpeed = s.verticalSpeed;
    m_stateTime = s.stateTime;
    m_fallStartSpeed = s.fallStartSpeed;
    m_fallSeconds = s.fallSeconds;
    m_fallStartZ = s.fallStartZ;
    m_stepStartZ = s.stepStartZ;
    m_airVelocity = s.airVelocity;
    m_airMomentum = s.airMomentum;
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

namespace {

// How far CMovement_Sweep @ 0x0075F9D0 says the shape moved: the contact's distance, else the whole length; either way
// under the 1/720-yard skin it is 0 (T-0548), so a move shorter than the skin moves nothing even with nothing in the
// way. 0x0076245B: `left` less the horizontal length of the float copies of a move, summed and rooted on the x87 stack.
float lessMoved(float left, const glm::vec3& moved) {
    return static_cast<float>(static_cast<double>(left) - std::sqrt((static_cast<double>(moved.y) * moved.y) +
                                                                    (static_cast<double>(moved.x) * moved.x)));
}

// `v` times `inverse` on the x87 stack, each component stored as a float (FallMove's and FallSweep's unit directions).
glm::vec3 timesInverse(const glm::vec3& v, double inverse) {
    return {static_cast<float>(v.x * inverse), static_cast<float>(v.y * inverse), static_cast<float>(v.z * inverse)};
}

float sweptDistance(const std::optional<SweepHit>& hit, float length) {
    if (hit) {
        return hit->distance;
    }
    return length >= kCollisionSkin ? length : 0.0f;
}

} // namespace

// orig: CMovement_Sweep @ 0x0075F9D0 as the ground, climb and fall steps call it (no start point): first
// CMovement_GatherCollision @ 0x0075F0A0. The unit's bounds where the sweep starts (CMovement_CollisionBounds
// 0x0075CD00: radius about x and y, height up), moved by the motion (the direction times the length, at least 1/36
// yard, 0x00A3F854), must lie inside the box the cache was gathered for (CAaBox_ContainsPoint 0x0075B5B0, both corners,
// bounds included); else the cache is gathered again for that moved box grown by 1/6 yard (0x00A33B7C) and joined with
// the cache's box (FUN_00715130), which is the box from then on. All in world floats.
std::optional<SweepHit> PlayerController::moveSweep(const glm::vec3& from, const glm::vec3& dir, float length) {
    if (m_collide != nullptr) {
        constexpr float kMinMotion = 0x1.c71c72p-6f; // 1/36
        constexpr float kPad = 0x1.555556p-3f;       // 1/6
        const float reach = std::max(length, kMinMotion);
        const glm::vec3 motion(reach * dir.x, dir.y * reach, dir.z * reach);
        const glm::vec3 at(m_position + glm::dvec3(from));
        const glm::vec3 lo(at.x - m_shape.radius, at.y - m_shape.radius, at.z);
        const glm::vec3 hi(at.x + m_shape.radius, at.y + m_shape.radius, m_shape.height + at.z);
        const glm::vec3 a = lo + motion;
        const glm::vec3 b = hi + motion;
        const auto inside = [&](const glm::vec3& q) {
            return glm::all(glm::lessThanEqual(m_cacheLo, q)) && glm::all(glm::lessThanEqual(q, m_cacheHi));
        };
        if (!inside(a) || !inside(b)) {
            // FUN_00715130: the grown box joined with the cache's old one (0x0075F2E2).
            const glm::vec3 qlo = glm::min(a - glm::vec3(kPad), m_cacheLo);
            const glm::vec3 qhi = glm::max(b + glm::vec3(kPad), m_cacheHi);
            const glm::vec3 rlo(glm::dvec3(qlo) - m_position);
            const glm::vec3 rhi(glm::dvec3(qhi) - m_position);
            m_triangles.clear();
            if ((*m_collide)(m_position, rlo, rhi, m_triangles)) {
                gatherWaterWalkCollision(rlo, rhi);
            }
            m_cacheLo = qlo;
            m_cacheHi = qhi;
        }
    }
    return sweep(m_convex, from, dir, length, m_triangles, m_position);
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
        const auto face = moveSweep(p, glm::vec3(into, 0.0f), probe);
        if (face && m_triangles[face->triangle].normal == n) {
            forward = into;
        }
    }
    const double z = m_position.z + p.z;
    const float left = stepHeightLeft(z);
    const auto up = moveSweep(p, {0.0f, 0.0f, 1.0f}, left);
    float rise = sweptDistance(up, left);
    const float climbed = rise + (m_stepping ? static_cast<float>(z - m_stepStartZ) : 0.0f);
    if (std::abs(climbed) < kAngleEpsilon) {
        m_stepping = false;
        return true;
    }
    // The probe is a copy of the unit's float world position, rounded as it moves (addMove).
    glm::vec3 q = p;
    addMove(q, glm::vec3{0.0f, 0.0f, rise});
    const auto ahead = moveSweep(q, glm::vec3(forward, 0.0f), probe);
    float moved = sweptDistance(ahead, probe);
    addMove(q, glm::vec3(forward * moved, 0.0f));
    std::optional<SweepHit> last = ahead;
    bool fallFlag = false;
    if (timeLeft(moved, probe) && ahead && walkableContact(m_triangles[ahead->triangle], q, fallFlag)) {
        float rest = probe - moved;
        const glm::vec3 fwd3(forward, 0.0f);
        const float lift = climbOffset(fwd3, rest, *ahead, m_triangles[ahead->triangle].normal, m_position.z + q.z);
        glm::vec3 m = (fwd3 * rest) + glm::vec3(0.0f, 0.0f, lift);
        const float ml = glm::length(m);
        if (ml != 0.0f) {
            m /= ml;
            last = moveSweep(q, m, ml);
            m *= sweptDistance(last, ml);
            moved += glm::length(glm::vec2(m));
            addMove(q, m);
            rise += m.z;
        }
    }
    if (!last || m_shape.radius < moved) {
        const auto land = moveSweep(q, {0.0f, 0.0f, -1.0f}, rise);
        const float down = sweptDistance(land, rise);
        addMove(q, glm::vec3{0.0f, 0.0f, -down});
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
    // A copy: StepUp's sweeps may gather the cache again (GroundStep copies the plane, 0x007624C6).
    const CollisionTriangle t = m_triangles[hit.triangle];
    const glm::vec3 n = t.normal;
    const auto climb = [&] {
        const float before = len;
        const glm::vec3 offset(0.0f, 0.0f, climbOffset(dir, len, hit, n, m_position.z + p.z));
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
// orig: GroundStep with an empty collision cache: StartJump(0), and none of the frame is used. CMovement_BeginFall
// restarted the move here (+0x4C, +0x60 = 0); ExecuteMove then puts the milliseconds the step left, all of them, on the
// new move's clock (0x00763108..0x0076311C): the fall step that follows in this frame does not count again, and next
// frame's target is this start plus the frame's and the next one's.
void PlayerController::fallFromEmptyCache(const glm::vec3& p, float dt) {
    fallFrom(p);
    m_moveRestart = false;
    m_moveStart = glm::vec2(glm::vec3(m_position + glm::dvec3(p)));
    m_moveMotion = m_airMomentum;
    m_moveMs = static_cast<std::uint32_t>(std::lround(dt * 1000.0f));
}

// GroundStep's rise budget (0x007622C4..): a move that rises more than what is left of it is cut to fit. True: cut.
bool PlayerController::holdToRiseBudget(glm::dvec3& move, float& distance, float& riseBudget) {
    if (move.z <= static_cast<double>(riseBudget)) {
        riseBudget = static_cast<float>(static_cast<double>(riseBudget) - move.z);
        return false;
    }
    const double scale = static_cast<double>(riseBudget) / move.z;
    move *= scale;
    distance = static_cast<float>(static_cast<double>(distance) * scale);
    riseBudget = 0.0f;
    return true;
}

// 0x0076275C: a climb's next move rising `rise` from `p`: its top as a float against the cap (+0x88 plus the step
// height) on the x87 stack; above it the move is shortened to the cap. False: too short to go on (the unit falls).
bool PlayerController::capClimb(const glm::vec3& p, float rise, float& len, bool& cutShort) const {
    const auto top = static_cast<float>(static_cast<double>(rise) + (m_position.z + p.z));
    const double cap = static_cast<double>(m_shape.stepHeight) + static_cast<double>(static_cast<float>(m_stepStartZ));
    if (cap < static_cast<double>(top)) {
        const double allowed = cap - (m_position.z + p.z);
        len = static_cast<float>((allowed / static_cast<double>(rise)) * static_cast<double>(len));
        cutShort = cutShort || timeLeft(static_cast<float>(allowed), rise);
        return len >= kMinMove;
    }
    return true;
}

bool PlayerController::moveOnGround(glm::vec3& p, const glm::vec2& step, float dt) {
    constexpr int kStuckContacts = 6;
    constexpr int kMaxContacts = 256;        // the time accounting ends the loop; this only guards rounding
    const auto split = clientMove(step, dt); // ExecuteMove's direction and length
    const float length = split.length;
    if (length < kMoveEpsilon) {
        // Not the client's: it runs no ground step for a unit standing still. Ours still checks the ground just below
        // (what boards a transport moving under us and keeps water walking on its surface); kept from before T-0568.
        standOnGround(p);
        return false;
    }
    if (m_triangles.empty()) {
        fallFromEmptyCache(p, dt);
        return false;
    }
    const float frameMs = dt * 1000.0f;
    const glm::vec2 input = split.unit;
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
    auto hit = moveSweep(p, dir, len);
    // GroundStep copies the hit triangle's GUID right after each sweep (0x00762317, 0x007623A8): a later sweep may
    // gather the cache again.
    std::uint32_t hitOwner = hit ? m_triangles[hit->triangle].owner : 0;
    for (int contact = 0; contact < kMaxContacts; ++contact) {
        float distance = sweptDistance(hit, len);
        // 0x00762310..0x007623A6: the move's products stay on the x87 stack for the position's sum (addMove); its
        // float copies go to the horizontal bookkeeping.
        glm::dvec3 move = glm::dvec3(dir) * static_cast<double>(distance);
        cutShort = holdToRiseBudget(move, distance, riseBudget) || cutShort;
        addMove(p, move);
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
            hit = moveSweep(p, dir, len);
            hitOwner = hit ? m_triangles[hit->triangle].owner : hitOwner;
            continue;
        }
        const float progressMs = (distance / len) * segmentMs;
        len -= distance;
        horizontalLeft = lessMoved(horizontalLeft, glm::vec3(move));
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
        // 0x0076264F..0x0076272A: the motion on the x87 stack (its float copies kept), its length rooted from the
        // unrounded sum, the direction the copies times 1 / that length, the heading the copies' x and y over their own
        // length.
        const glm::dvec3 exact = (glm::dvec3(dir) * static_cast<double>(len)) + glm::dvec3(*offset);
        const glm::vec3 motion(exact);
        len = static_cast<float>(std::sqrt((exact.x * exact.x) + ((exact.y * exact.y) + (exact.z * exact.z))));
        if (len < kMinMove) {
            cutShort = true;
            break;
        }
        heading = glm::vec2(motion);
        const double inverse = 1.0 / static_cast<double>(len);
        dir = glm::vec3(static_cast<float>(motion.x * inverse), static_cast<float>(motion.y * inverse),
                        static_cast<float>(motion.z * inverse));
        const double horizontalExact =
            std::sqrt((static_cast<double>(heading.y) * heading.y) + (static_cast<double>(heading.x) * heading.x));
        const auto horizontal = static_cast<float>(horizontalExact);
        if (std::abs(horizontal) >= kAngleEpsilon) {
            const double toUnit = 1.0 / horizontalExact;
            heading = glm::vec2(static_cast<float>(heading.x * toUnit), static_cast<float>(heading.y * toUnit));
        }
        if (static_cast<double>(horizontalLeft) - horizontalExact > static_cast<double>(kMoveEpsilon)) {
            cutShort = true;
        }
        horizontalLeft = horizontal;
        if (m_stepping && motion.z > kMoveEpsilon && !capClimb(p, motion.z, len, cutShort)) {
            fallFrom(p);
            return true;
        }
        hit = moveSweep(p, dir, len);
        hitOwner = hit ? m_triangles[hit->triangle].owner : hitOwner;
    }
    // Ended on a contact: stays here.
    if (cutShort) {
        m_fallStartZ = static_cast<float>(m_position.z + p.z); // orig: CMovement_BeginFall(0); the move restarts here
        m_moveRestart = true;
    }
    if (hit) {
        m_transportContact.ground = hitOwner;
    }
    return true;
}
// NOLINTEND(readability-function-cognitive-complexity)

// orig: the unit's position (+0x10, +0x14, +0x18) is three floats in world coordinates, and every step function adds
// its sub-moves to them in place (CMovement_GroundStep 0x007620F0, CMovement_FallMove 0x007612B0, CMovement_SwimStep
// 0x00760B40, CMovement_HoverStep 0x00762980): far from the origin each sub-move lands on the float grid (2^-10 yard
// at |x| 8192 to 16384), which slows a wall slide's creep there by a tenth (T-0600). `p` is the move since
// m_position, which move() keeps on that grid, so the world sum is exact in double before it is rounded.
void PlayerController::addMove(glm::vec3& p, const glm::dvec3& move) const {
    for (int i = 0; i < 3; ++i) {
        const double world = m_position[i] + static_cast<double>(p[i]) + move[i];
        p[i] = static_cast<float>(static_cast<double>(static_cast<float>(world)) - m_position[i]);
    }
}

void PlayerController::addMove(glm::vec3& p, const glm::vec3& move) const { addMove(p, glm::dvec3(move)); }

// A unit standing still: down to the ground within 0.05 yards (and the skin); nothing there is a fall.
void PlayerController::standOnGround(glm::vec3& p) {
    constexpr float kProbe = 0.05f + kCollisionSkin;
    const auto ground = sweep(m_convex, p, {0.0f, 0.0f, -1.0f}, kProbe, m_triangles, m_position);
    if (!ground) {
        if (m_stepping) {
            addMove(p, glm::vec3{0.0f, 0.0f, -kProbe});
        } else {
            fallFrom(p);
        }
        return;
    }
    addMove(p, glm::vec3{0.0f, 0.0f, -ground->distance});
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
    const auto ground = moveSweep(p, {0.0f, 0.0f, -1.0f}, down);
    addMove(p, glm::vec3{0.0f, 0.0f, -sweptDistance(ground, down)});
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
        m_fallStartZ = static_cast<float>(m_position.z + p.z); // CMovement_BeginFall(0)
        m_moveRestart = true;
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
            addMove(p, motion);
            break;
        }
        addMove(p, dir * hit->distance);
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
    // 0x00761687..0x007616DF: the slid motion's horizontal length on the x87 stack, the direction its x and y times
    // 1 / that (stored as floats, but the cosine with the old direction +0x70/+0x74 uses the unrounded values), the
    // speed +0x8C times that cosine; none when it turned back or the motion has no horizontal part.
    const double l = std::sqrt((static_cast<double>(slid.y) * slid.y) + (static_cast<double>(slid.x) * slid.x));
    if (std::abs(l) < static_cast<double>(kCameraPullInMin)) {
        setAirMomentum({.direction = slid, .speed = 0.0f});
        return;
    }
    const double inverse = 1.0 / l;
    const double x = inverse * slid.x;
    const double y = slid.y * inverse;
    const double cosine = (y * m_airMomentum.direction.y) + (static_cast<double>(m_airMomentum.direction.x) * x);
    const auto speed = static_cast<float>(cosine * static_cast<double>(m_airMomentum.speed));
    setAirMomentum(
        {.direction = glm::vec2(static_cast<float>(x), static_cast<float>(y)), .speed = std::max(speed, 0.0f)});
}

void PlayerController::setAirMomentum(const GroundMotion& momentum) {
    m_airMomentum = momentum;
    m_airVelocity = momentum.direction * momentum.speed;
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
    // FallMove's own length on the x87 stack: stored as a float on entry (0x0076135C), kept unrounded after a slide
    // (0x00761723) or a straight-down restart (0x00761661).
    double moveLength = length;
    float used = 0.0f;
    float accounted = dt; // the time added to the fall clock (all of it, unless the unit lands)
    int stuck = 0;
    bool straightDown = false;
    bool slidAny = false;
    const GroundMotion momentumAtStart = m_airMomentum;
    // orig: FallMove 0x00761845..0x00761889: a jump (zSpeed +0xB8 not 0) with a direction key gets its momentum back
    // after the step, and a slide restarts the move.
    const auto finish = [&] {
        if (m_airborne && zSpeed != 0.0f && m_airMotion != MoveState::Motion{}) {
            setAirMomentum(momentumAtStart);
        }
        if (slidAny) {
            m_moveRestart = true;
        }
    };
    for (int contact = 0; contact < kMaxContacts && length >= kMoveEpsilon; ++contact) {
        // FallMove 0x007613BD..0x007613ED: the unit direction is the motion times 1/length on the x87 stack (not a
        // division, and the inverse is not rounded), stored as floats.
        const glm::vec3 dir = timesInverse(motion, 1.0 / static_cast<double>(length));
        // FallSweep (0x00761111) divides by the float length for the sweep and the slide; FallMove (0x007613BD)
        // keeps its own direction, from its own length, for what follows the contact.
        const glm::vec3 moveDir = timesInverse(motion, 1.0 / moveLength);
        const float timeSpent = fallTime + used;
        const auto hit = moveSweep(p, dir, length);
        if (!hit) {
            addMove(p, motion);
            break;
        }
        // CMovement_FallSweep: the motion up to the contact, then the landing, the restart, or the slide.
        motion = dir * hit->distance;
        const glm::vec3 from = p;
        const bool landed = walkableContactUnder(*hit, p, motion);
        // orig: CMovement_FallSweep 0x00760FC0 with Collide_HasTopContactPlane 0x0075DE40: moving up, before the
        // jump's top (CMovement_TimeToJumpTop 0x00986E80 less the fall time so far), no further than that time at the
        // horizontal speed, and the top face among the contact planes. No test of the hit's normal.
        const bool restart = !landed && headOnCeiling(*hit, dir, (zSpeed * (-1.0f / kGravity)) - timeSpent);
        const glm::vec3 slide =
            landed || restart ? glm::vec3(0.0f)
                              : fallSlide(*hit, m_triangles, m_convex, dir, hit->distance, length, from, &m_position);
        // FallMove times every contact, the landing's and the restart's too, before it moves the unit.
        float moved = hit->distance;
        const double spent = fallContactTime(dt - used, timeSpent, restart, from, motion, moved, horizontal);
        addMove(p, motion);
        used = static_cast<float>(used + spent); // 0x00761467: on the x87 stack, the sum stored as a float
        if (restart) {
            restartFall(m_position.z + p.z); // p is the frame's move so far, which move() adds; no time is added
            finish();
            fallOnAfterRestart(p, dt, used);
            return;
        }
        if (landed) {
            landOn(*hit, used);
            finish();
            return;
        }
        if (dt <= used + kNoProgress) {
            break;
        }
        slidAny = true; // local_40: the move restarts after the step (CMovement_BeginFall(0))
        // 0x0076149F: length - moved on the x87 stack, a float copy stored; the motion below goes on with the
        // unrounded value.
        const double remaining = static_cast<double>(length) - static_cast<double>(moved);
        length = static_cast<float>(remaining);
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
                setAirMomentum({.direction = m_airMomentum.direction, .speed = 0.0f}); // +0x8C = 0
                motion = glm::vec3(0.0f, 0.0f, moveDir.z * length);
                length = std::abs(motion.z);
                moveLength = length;
                continue;
            }
        } else {
            stuck = 1;
        }
        // 0x007614BE: dir * length plus the slide on the x87 stack, stored as floats.
        motion = glm::vec3(glm::dvec3(moveDir) * remaining + glm::dvec3(slide.x, slide.y, 0.0));
        if (slideCarriedTooFar(contact, frameStart, glm::vec2(p), glm::vec2(motion), startHorizontal, startVertical)) {
            accounted = used;
            land();
            m_landedAfter = used;
            break;
        }
        horizontal = wideLength(glm::vec2(motion));
        turnAirMomentum(glm::vec2(motion));
        moveLength = std::sqrt(glm::dot(glm::dvec3(motion), glm::dvec3(motion)));
        length = static_cast<float>(moveLength);
    }
    if (m_airborne) {
        addFallClock(accounted);
    }
    finish();
}
// NOLINTEND(readability-function-cognitive-complexity,misc-no-recursion)

// orig: FallMove 0x00761582..0x0076159E: the fall clock (+0x80) is whole milliseconds; it gains the frame's time times
// 1000 (0x009EA080), stored as a float and rounded to the nearest (FISTP). FallMove reads it back as float(ms * 0.001f)
// (0x007612E8), which is what m_fallSeconds holds.
void PlayerController::addFallClock(float seconds) {
    const long ms = std::lrint(static_cast<double>(m_fallSeconds) * 1000.0) +
                    std::lrint(static_cast<float>(static_cast<double>(seconds) * 1000.0));
    m_fallSeconds = static_cast<float>(static_cast<double>(ms) * static_cast<double>(0.001f));
}

// After a fall restart: CMovement_ExecuteMove @ 0x00762E00 runs the fall step again with the milliseconds FallMove did
// not use (it returns the whole milliseconds it spent), a fall from rest at the kept momentum; the move's milliseconds
// (+0x60) give those back (FallMove 0x00761424). A restart that spent none ends the frame.
// NOLINTNEXTLINE(misc-no-recursion) one level: the restarted fall
void PlayerController::fallOnAfterRestart(glm::vec3& p, float dt, float used) {
    const float left = dt - used;
    m_moveMs -= static_cast<std::uint32_t>(std::lround(left * 1000.0f));
    if (left > 0.0f && left < dt) {
        m_verticalSpeed = -kGravity * left;
        moveInAir(p, glm::vec3(m_airVelocity * left, fallStepRise(m_position.z + p.z, left)), left, 0.0f);
        if (m_landedAfter >= 0.0f) {
            m_landedAfter += used; // the restarted fall's landing, counted from the frame's start
        }
    }
}

// orig: CMovement_FallSweep 0x00760FC0 with Collide_HasTopContactPlane 0x0075DE40: moving up, before the jump's top
// (`toTop`: CMovement_TimeToJumpTop 0x00986E80 less the fall time so far), no further than that time at the horizontal
// speed, and the top face among the contact planes. No test of the hit's normal.
bool PlayerController::headOnCeiling(const SweepHit& hit, const glm::vec3& dir, float toTop) const {
    return dir.z > 0.0f && toTop > 0.0f && hit.distance <= toTop * glm::length(m_airVelocity) &&
           std::ranges::any_of(std::span(hit.planes).first(hit.planeCount),
                               [](const auto& c) { return std::abs(c.normal.z - 1.0f) < kMoveEpsilon; });
}

// A fall's landing on `hit` after `used` seconds; CMovement_FallMove 0x007612B0 hands the landing's GUID on only when
// it is not 0.
void PlayerController::landOn(const SweepHit& hit, float used) {
    land();
    m_landedAfter = used;
    if (m_triangles[hit.triangle].owner != 0) {
        m_transportContact.ground = m_triangles[hit.triangle].owner;
    }
}

// orig: CMovement_FallContactTime @ 0x0075EB00. The fall time a contact's `motion` (from `from`, `moved` long)
// spends: the time the drop below the fall's start says (CMovement_FallTimeFromDrop 0x00988280, the way-up root while
// FUN_0075E040 allows it) less the time already spent, at most `timeLeft`. A contact no later than that is no motion
// at all. When the horizontal share of the time left (the motion's horizontal part over `horizontal`) is longer, the
// motion's x and y shrink to the time the drop allows.
double PlayerController::fallContactTime(float timeLeft, float timeSpent, bool restart, const glm::vec3& from,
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
    // 0x0075EB3F..0x0075EB5D: the horizontal share of the time left, on the x87 stack and stored as a float.
    float share = 0.0f;
    if (kMoveEpsilon < horizontal) {
        const double h =
            std::sqrt((static_cast<double>(motion.x) * motion.x) + (static_cast<double>(motion.y) * motion.y));
        share = static_cast<float>(h / horizontal * timeLeft);
    }
    // 0x0075EB60..0x0075EB70: start z less the unit's z less the motion's, rounded once as the float argument.
    const auto z = static_cast<float>(m_position.z + from.z);
    const auto drop = static_cast<float>((static_cast<double>(m_fallStartZ) - z) - motion.z);
    const double at = fallTimeFromDrop(drop, zSpeed, rising);
    if (at <= static_cast<double>(timeSpent)) {
        motion = glm::vec3(0.0f);
        moved = 0.0f;
        return 0.0;
    }
    // From here on all of it on the x87 stack: the time spent, the scale, and the new length from the unrounded
    // products (0x0075EBA0..0x0075EBF2).
    const double spent = at - timeSpent;
    if (static_cast<double>(timeLeft) < spent) {
        return timeLeft;
    }
    if (spent < static_cast<double>(share)) {
        const double scale = spent / share;
        const double x = motion.x * scale;
        const double y = scale * motion.y;
        motion.x = static_cast<float>(x);
        motion.y = static_cast<float>(y);
        const double z2 = static_cast<double>(motion.z) * motion.z;
        moved = static_cast<float>(std::sqrt(z2 + ((y * y) + (x * x))));
    }
    return spent;
}

// orig: CMovement_IsWalkableContactUnder @ 0x0075D340: the contact triangle is walkable (normal above cos 50) and the
// point the motion reaches, `at`, is over it (CMovement_IsOverTriangle 0x0075D0A0: within 1/12 yard, 0x00A37F38, of
// each edge's side plane). A walkable face met edge-on by a side of the box (the abbey door's plinth top, T-0553) is
// no landing.
bool PlayerController::walkableContactUnder(const SweepHit& hit, const glm::vec3& from, const glm::vec3& motion) const {
    const auto& t = m_triangles[hit.triangle];
    if (!(t.normal.z > kWalkableNormalZ)) {
        return false;
    }
    // The point the motion reaches, stored as floats (0x0075D349..0x0075D366).
    const glm::vec3 position(m_position + glm::dvec3(from));
    glm::dvec3 point;
    for (int i = 0; i < 3; ++i) {
        point[i] = static_cast<float>(static_cast<double>(position[i]) + static_cast<double>(motion[i]));
    }
    return overTriangle(t, point);
}

// orig: CMovement_IsOverTriangle @ 0x0075D0A0 in the client's world floats: FUN_0075BC50 builds a plane through each
// edge of the cached triangle extruded straight up ((0, 0, 1), the vector at [EBP-0x10], not the triangle's normal):
// the edge crossed with it on the x87 stack, made unit and stored, d from the unrounded normal, turned away from the
// third vertex. The point is over the triangle when no plane has it more than 1/12 yard (0x00A37F38) outside: a
// point-in-triangle test in x and y only.
bool PlayerController::overTriangle(const CollisionTriangle& t, const glm::dvec3& point) const {
    std::array<glm::dvec3, 3> v{};
    for (std::size_t k = 0; k < 3; ++k) {
        v[k] = glm::dvec3(t.exactWorld ? t.world[k] : glm::vec3(m_position + glm::dvec3(t.v[k])));
    }
    constexpr std::array<std::array<std::size_t, 3>, 3> kEdges{{{0, 1, 2}, {1, 2, 0}, {2, 0, 1}}};
    for (const auto& [a, b, other] : kEdges) {
        const glm::dvec3 e = v[b] - v[a];
        const glm::dvec3 c(e.y, -e.x, 0.0); // e x (0, 0, 1)
        const double l2 = (c.x * c.x) + (c.y * c.y) + (c.z * c.z);
        if (l2 < static_cast<double>(kCameraPullInMin)) {
            return false;
        }
        const glm::dvec3 u = c * (1.0 / std::sqrt(l2));
        glm::dvec3 plane(static_cast<float>(u.x), static_cast<float>(u.y), static_cast<float>(u.z));
        double d = static_cast<float>(-((u.x * v[a].x) + (u.y * v[a].y) + (u.z * v[a].z)));
        const glm::dvec3 toOther = v[other] - v[a];
        if (0.0 < (u.x * toOther.x) + (u.z * toOther.z) + (toOther.y * u.y)) {
            plane = -plane;
            d = -d;
        }
        const double side = (((plane.z * point.z) + (plane.x * point.x)) + (plane.y * point.y)) + d;
        if (static_cast<double>(1.0f / 12.0f) < side) {
            return false;
        }
    }
    return true;
}

// orig: CMovement_FallMove 0x007612B0 at 0x007617AB: FallingFar (+0x44 | 0x2000), fall time +0x80 = 0, zSpeed +0xB8 =
// 0, fall start z +0x84 = here. The packets from now on carry zSpeed 0 and the momentum (+0x70/+0x74, +0x8C) as it is.
void PlayerController::restartFall(double z) {
    m_verticalSpeed = 0.0f;
    const bool restartMove = m_moveRestart;
    beginFall(z);
    m_moveRestart = restartMove; // orig: FallMove's restart sets +0x84/+0x80/+0xB8, not the move start (+0x4C)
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
    m_moveRestart = true;                 // CMovement_BeginFall restarts the move here
    m_fallStartZ = static_cast<float>(z); // +0x84 is a float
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
            addMove(p, dir * length);
            break;
        }
        const auto& t = m_triangles[hit->triangle];
        if (t.owner != 0) {
            owner = t.owner;
        }
        addMove(p, dir * hit->distance);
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
