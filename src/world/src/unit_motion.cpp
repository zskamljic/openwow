#include "ow/world/unit_motion.hpp"

#include "ow/world/player.hpp"

#include <algorithm>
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

} // namespace

// orig: 0x00717050. The client tests the strafe bits only for the swim direction: on the ground a
// strafe is run or walk, and the model yaw (UnitModelYaw) turns it towards the motion.
std::optional<std::uint16_t> moveAnimation(std::uint32_t flags, float speed, float walkSpeed) {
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
    if ((flags & kBackward) != 0) {
        return anim::kWalkBackwards;
    }
    constexpr float kSprintSpeed = 11.0f; // 0x00A34B20
    if (speed > kSprintSpeed) {
        return anim::kSprint;
    }
    return speed > walkSpeed + walkSpeed ? anim::kRun : anim::kWalk;
}

// orig: 0x0071E180 (the shuffle) and 0x0071DE90 (whether the unit turns in place; 0x0071C720 says no
// for these flags).
std::optional<std::uint16_t> turnAnimation(std::uint32_t flags, TurnInPlace turn) {
    using namespace moveFlag;
    const bool turning = (flags & (kTurnLeft | kTurnRight)) != 0 || turn != TurnInPlace::None;
    if (!turning || (flags & (kDisableGravity | kSwimming | kFlying | kHover)) != 0) {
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
    if (!in.alive || (in.flags & (kSwimming | kFlying)) != 0 || (!in.hasSpine && !in.hasHead)) {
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
        const float spine = std::min(in.self ? rest : rest * 0.5f, kQuarterPi);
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
    // The facing setter 0x00735F60 runs for every unit every frame, after this update: Camera_Update
    // (0x00604490) for the camera's unit, the world frame's update (0x004FA5F0 -> 0x007395C0) for the rest.
    // Turning by keys or by the mouse holds the lag; otherwise it restarts the catch-up clock.
    m_holdLag = (in.flags & (kTurnLeft | kTurnRight)) != 0 || in.steering;
    if (!m_holdLag) {
        m_facingMs = in.nowMs;
    }
    // 0x0073DAB0's end: the yaw catching up while the unit stands counts as turning in place (+0xA38
    // 0x800 left, 0x1000 right).
    constexpr std::uint32_t kMoving = kForward | kBackward | kStrafeLeft | kStrafeRight | kFalling | kSwimming |
                                      kAscending | kDescending | kFlying; // 0x02E0100F
    constexpr float kMinTurn = 1e-5f;
    if ((in.flags & kMoving) == 0 && in.standing && std::abs(step) > kMinTurn) {
        out.turn = step > 0.0f ? TurnInPlace::Left : TurnInPlace::Right;
    }
    return out;
}

} // namespace ow::world
