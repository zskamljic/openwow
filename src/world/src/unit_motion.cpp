#include "ow/world/unit_motion.hpp"

#include "ow/world/player.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace ow::world {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kHalfPi = kPi / 2.0f;    // 0x009E8D88
constexpr float kQuarterPi = kPi / 4.0f; // 0x009EA28C
constexpr float kTwoPi = 2.0f * kPi;     // 0x009F193C

// -pi..pi (orig: 0x007156C0)
float wrap(float a) {
    if (a > kPi) {
        return std::fmod(a + kPi, kTwoPi) - kPi;
    }
    if (a < -kPi) {
        return std::fmod(a - kPi, kTwoPi) + kPi;
    }
    return a;
}

// `a` moved by a whole turn to within pi of `near` (the unwrapping 0x00719660 does before it compares).
float near(float a, float near) {
    if (near > a + kPi) {
        return a + kTwoPi;
    }
    if (near < a - kPi) {
        return a - kTwoPi;
    }
    return a;
}

// The server spline's flags, when it has one that moves the unit (not NoSpline): the tests 0x004F5290, 0x0071C720
// and 0x0071C6C0 share.
std::optional<std::uint32_t> movingSpline(const MotionState& state) {
    if (!state.splineFlags || (*state.splineFlags & splineFlag::kNoSpline) != 0) {
        return std::nullopt;
    }
    return state.splineFlags;
}

} // namespace

// orig: 0x00717050. The client tests the strafe bits only for the swim direction: on the ground a
// strafe is run or walk, and the model yaw (UnitModelYaw) turns it towards the motion.
std::optional<std::uint16_t> moveAnimation(std::uint32_t flags, float speed, float walkSpeed,
                                           const MotionState& state) {
    using namespace moveFlag;
    if ((flags & (kForward | kBackward | kStrafeLeft | kStrafeRight)) == 0) {
        return std::nullopt;
    }
    if ((flags & (kSwimming | kFlying)) != 0) {
        if ((flags & (kStrafeLeft | kStrafeRight)) == 0) {
            return (flags & kBackward) != 0 ? anim::kSwimBackwards : anim::kSwim;
        }
        return (flags & kStrafeLeft) != 0 ? anim::kSwimLeft : anim::kSwimRight;
    }
    if (const auto spline = movingSpline(state); spline && (*spline & splineFlag::kFlying) != 0) {
        return anim::kFly; // 0x004F5290
    }
    if ((flags & kBackward) != 0) {
        return anim::kWalkBackwards;
    }
    if (state.creeping) {
        return anim::kStealthWalk;
    }
    constexpr float kSprintSpeed = 11.0f; // 0x00A34B20
    if (speed > kSprintSpeed) {
        return anim::kSprint;
    }
    return speed > walkSpeed + walkSpeed ? anim::kRun : anim::kWalk;
}

namespace {

// orig: 0x0071C720 (`last` 0x42200000: swimming, flying or hovering stops a turn) and 0x0071C6C0 (`last`
// 0x40000000: hovering idles in Hover). A falling spline skips the flags2 and DisableGravity tests.
bool hoverLike(std::uint32_t flags, const MotionState& state, std::uint32_t last) {
    const auto spline = movingSpline(state);
    if (!spline || (*spline & splineFlag::kFalling) == 0) {
        if (spline && (*spline & splineFlag::kFlying) != 0) {
            return true;
        }
        constexpr std::uint16_t kFlags2NoGravityChecks = 0x4; // AzerothCore's MOVEMENTFLAG2_UNK3
        if ((state.flags2 & kFlags2NoGravityChecks) != 0 || (flags & moveFlag::kDisableGravity) != 0) {
            return true;
        }
    }
    return (flags & last) != 0;
}

} // namespace

// AnimationData BehaviorIDs CGUnit_C_PlayAnimation's 0x00737EF0 keeps in +0xA38 until the animation-ended callback
// 0x0073B510 (or 0x0073BBD0) clears them: 39 JumpEnd 0x4, 127 Birth 0x8, 201 Submerge 0x400000. openwow reads the
// animation the model plays instead of keeping the bits.
constexpr std::uint32_t kBehaviorJumpEnd = 39, kBehaviorBirth = 127, kBehaviorSubmerge = 201;
constexpr std::uint32_t kBehaviorSettle = 0x1D0; // 464 Settle

std::optional<std::uint16_t> idleAnimation(std::uint32_t flags, const MotionState& state,
                                           std::uint32_t currentBehavior) {
    using namespace moveFlag;
    // +0xA38 & 0x800004: JumpEnd plays out (0x800000 is not kept: the flying JumpStart openwow does not play).
    // Then 0x0071E340's argument 0 (CGUnit_C_ChooseAnimation's call): a playing Settle is the idle (0x0071E386).
    if (currentBehavior == kBehaviorJumpEnd || currentBehavior == kBehaviorSettle) {
        return std::nullopt;
    }
    if ((flags & (kSwimming | kFlying)) != 0) {
        return anim::kSwimIdle;
    }
    if (state.creeping) {
        return anim::kStealthStand;
    }
    return hoverLike(flags, state, kHover) ? anim::kHover : anim::kStand;
}

// orig: 0x0071D940 (the emotes), 0x0071D380 (the spell casts), 0x0071DA20 (thrown), 0x0071DA60 (bow) and 0x0071DAA0
// (rifle), each over AnimationData_BehaviorId 0x007176B0.
bool animationHoldsTurn(std::uint32_t behaviorId) {
    static constexpr std::array<std::uint16_t, 31> kEmotes{
        60, 61, 62, 63, 64, 65, 66, 67,  68,  69,  70,  71,  72,  73,  74,  76,
        77, 78, 80, 81, 82, 83, 84, 113, 136, 137, 138, 178, 185, 186, 195,
    };
    static constexpr std::array<std::uint16_t, 14> kCastsAndRanged{
        2,   32,  33,  53, 54, // Spell .. SpellCastOmni
        107, 111, 112,         // thrown attack, hold, load
        46,  105, 109,         // bow
        49,  106, 110,         // rifle
    };
    return std::ranges::contains(kEmotes, behaviorId) || std::ranges::contains(kCastsAndRanged, behaviorId);
}

// orig: VehicleKit_HoldsTurn 0x007571C0 (kit +0x58 & 0x4000000; the row's flags & 0x10000 with +0xA38 bit 10 or
// +0xFA4 != -1).
bool vehicleKitHoldsTurn(const MotionState& state) {
    if (!state.vehicle) {
        return false;
    }
    return state.vehicle->seatAnimation ||
           ((state.vehicle->flags & vehicleFlag::kSpellHoldsTurn) != 0 && state.spellKit);
}

// orig: 0x0071E180 (the shuffle) and 0x0071DE90 (whether the unit turns in place; 0x0071C720 says no
// for these flags, then the vehicle kit 0x007571C0, the current animation and +0xA38 & 0x40000C).
std::optional<std::uint16_t> turnAnimation(std::uint32_t flags, TurnInPlace turn, const MotionState& state,
                                           std::uint32_t currentBehavior) {
    using namespace moveFlag;
    const bool turning = (flags & (kTurnLeft | kTurnRight)) != 0 || turn != TurnInPlace::None;
    const bool landing = currentBehavior == kBehaviorJumpEnd || currentBehavior == kBehaviorBirth ||
                         currentBehavior == kBehaviorSubmerge;
    if (!turning || hoverLike(flags, state, kSwimming | kFlying | kHover) || vehicleKitHoldsTurn(state) ||
        animationHoldsTurn(currentBehavior) || landing) {
        return std::nullopt;
    }
    return (flags & kTurnLeft) != 0 || turn == TurnInPlace::Left ? anim::kShuffleLeft : anim::kShuffleRight;
}

// orig: 0x00719660. A critically damped spring from the yaw towards `target` (stiffness 20, 0x009F281C,
// the usual rational approximation of exp(-x)), mixed with the target by the weight; the yaw first
// stays within ~pi/2 of the facing (0x00A34BBC).
void UnitModelYaw::spring(float target, float dt) {
    constexpr float kMaxLag = 1.5704f; // 0x3FC90590
    const float facing = near(m_facing, m_yaw);
    m_yaw = wrap(std::clamp(m_yaw, facing - kMaxLag, facing + kMaxLag));
    const float t = near(target, m_yaw);
    constexpr float kStiffness = 20.0f;
    const float x = dt * kStiffness;
    const float decay = 1.0f / (x * x * 0.48f + x * x * x * 0.235f + x + 1.0f); // 0x00A32F68, 0x00A32F6C
    const float change = m_yaw - t;
    const float step = (change * kStiffness + m_velocity) * dt;
    m_yaw = (change + step) * decay + t;
    m_velocity = (m_velocity - step * kStiffness) * decay;
    m_yaw = m_yaw * m_weight + (1.0f - m_weight) * t;
}

// Steps 1-3 of 0x0073DAB0: the yaw follows the facing, or turns towards a strafe.
void UnitModelYaw::follow(const Input& in, bool strafing) {
    using namespace moveFlag;
    constexpr float kWeightRate = 2.5f; // 0x009EDCE8, per second
    // Also a passenger boarding or leaving, and a vehicle whose Vehicle.dbc flags have 0x200 or 0x1000.
    const bool fixedYaw = in.boarding || (in.vehicleFlags & (vehicleFlag::kPitchSpine | vehicleFlag::kNoModelLag)) != 0;
    if (!in.alive || fixedYaw || (in.flags & (kSwimming | kFlying)) != 0 || (!in.hasSpine && !in.hasHead)) {
        m_yaw = m_facing;
        m_velocity = 0.0f;
        m_weight = 0.0f;
        return;
    }
    if (strafing) {
        // Towards the strafe: a quarter turn straight, an eighth on a diagonal; right of the facing
        // for a strafe right and for backwards-left.
        float offset = (in.flags & (kForward | kBackward)) == 0 ? kHalfPi : kQuarterPi;
        const auto side = in.flags & (kBackward | kStrafeLeft);
        if (side == (kBackward | kStrafeLeft) || side == 0) {
            offset = -offset;
        }
        m_weight = 1.0f;
        spring(wrap(wrap(m_facing - m_yaw + offset) + m_yaw), in.dt);
    } else if ((in.flags & (kForward | kBackward | kFalling)) == 0) {
        if (m_weight < 1.0f) {
            m_weight += in.dt * kWeightRate;
        }
    } else if (m_weight <= 0.0f) {
        m_yaw = m_facing;
        m_velocity = 0.0f;
    } else {
        m_weight = std::min(m_weight - in.dt * kWeightRate, 1.0f);
        spring(m_facing, in.dt);
    }
}

// Step 4: how far the yaw turns this frame towards the facing it lags by `delta`.
float UnitModelYaw::catchUp(const Input& in, bool strafing, float delta) const {
    const float lag = std::abs(delta);
    float step = lag > kHalfPi ? std::copysign(lag - kHalfPi, delta) : 0.0f;
    if (!strafing && !m_holdLag) {
        // One frame's time since the setter ran (it runs every frame): the legs catch up with a turn that has stopped.
        const auto sinceMs = static_cast<float>(in.nowMs - m_facingMs);
        const float catchUp = std::min(sinceMs * 0.001f * in.turnRate * 8.0f, lag); // 0x009E2EC8
        step += std::copysign(catchUp, delta);
    }
    return step;
}

// Step 5: the spine and head take up the lag that is left, a quarter turn each at most.
void UnitModelYaw::twist(const Input& in, float delta, Result& out) const {
    const float rest = std::abs(wrap(m_facing - m_yaw));
    constexpr float kMinTwist = 1e-5f; // 0x009EA558
    if (rest < kMinTwist) {
        return;
    }
    float left = rest;
    if (in.hasSpine && !in.mounted) {
        // Half the rest unless our player is on a click-to-move (g_clickToMoveAction not 0xD, none).
        const float spine = std::min(in.self && in.clickToMove ? rest : rest * 0.5f, kQuarterPi);
        out.spineTwist = std::copysign(spine, delta);
        left = rest - spine;
    }
    if (in.hasHead) {
        out.headTwist = std::copysign(std::min(left, kQuarterPi), delta);
    }
}

UnitModelYaw::Result UnitModelYaw::update(const Input& in) {
    using namespace moveFlag;
    if (!m_started) {
        m_yaw = in.facing;
        m_facingMs = in.nowMs;
        m_started = true;
    }
    m_facing = in.facing;
    const bool strafing = (in.flags & (kStrafeLeft | kStrafeRight)) != 0;
    follow(in, strafing);

    Result out;
    const float delta = wrap(m_facing - m_yaw);
    float step = 0.0f;
    constexpr float kMinLag = 0.001f; // 0x009E1134
    if (std::abs(delta) >= kMinLag) {
        step = catchUp(in, strafing, delta);
        m_yaw = wrap(m_yaw + step);
        twist(in, delta, out);
    }
    out.yaw = m_yaw;
    // After the twist: Vehicle flag 0x200 turns key bone 4 about y by minus the pitch (0x0073DAB0 at 0x0073E273). The
    // client sets that override over the twist's; the yaw is the facing then, so there is no twist to replace.
    if ((in.vehicleFlags & vehicleFlag::kPitchSpine) != 0) {
        out.spinePitch = -in.pitch;
    }
    // The facing setter 0x00735F60 runs for every unit every frame, after this update: Camera_Update
    // (0x00604490) for the camera's unit, the world frame's update (0x004FA5F0 -> 0x007395C0) for the rest.
    // Turning by keys or by the mouse holds the lag; otherwise it restarts the catch-up clock.
    m_holdLag = (in.flags & (kTurnLeft | kTurnRight)) != 0 || in.steering;
    if (!m_holdLag) {
        m_facingMs = in.nowMs;
    }
    // 0x0073DAB0's end: the yaw catching up while the unit stands counts as turning in place (+0xA38
    // 0x800 left, 0x1000 right); not for our player while a loot window is open (its guid at +0x18E0). The
    // client also asks vtable +0x138, not read.
    constexpr std::uint32_t kMoving = kForward | kBackward | kStrafeLeft | kStrafeRight | kFalling | kSwimming |
                                      kAscending | kDescending | kFlying; // 0x02E0100F
    constexpr float kMinTurn = 1e-5f;
    if ((in.flags & kMoving) == 0 && in.standing && !(in.self && in.looting) && std::abs(step) > kMinTurn) {
        out.turn = step > 0.0f ? TurnInPlace::Left : TurnInPlace::Right;
    }
    return out;
}

} // namespace ow::world
