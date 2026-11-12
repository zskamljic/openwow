#pragma once

// How a unit's movement shows on its model, for our player and remote units alike: which movement
// animation it plays (run, walk, a swim direction, the turn-in-place shuffle) and the model's yaw,
// which lags behind the facing and turns towards a strafe while the spine and head keep to the facing.
// docs/re/unit-motion.md.

#include <cstdint>
#include <numbers>
#include <optional>

namespace ow::world {

// MovementInfo flags, as the client keeps them (CMovement +0x44, CGUnit_C +0x7CC).
namespace moveFlag {
inline constexpr std::uint32_t kForward = 0x1, kBackward = 0x2, kStrafeLeft = 0x4, kStrafeRight = 0x8;
inline constexpr std::uint32_t kTurnLeft = 0x10, kTurnRight = 0x20;
inline constexpr std::uint32_t kWalking = 0x100, kDisableGravity = 0x400, kFalling = 0x1000;
inline constexpr std::uint32_t kSwimming = 0x200000, kAscending = 0x400000, kDescending = 0x800000;
inline constexpr std::uint32_t kFlying = 0x2000000, kHover = 0x40000000;
} // namespace moveFlag

// The M2 key bones a unit twists (UnitModelYaw::Result).
inline constexpr std::uint32_t kKeyBoneSpineLow = 4, kKeyBoneHead = 6;

// The movement animation for these flags (AnimationData ids), nullopt when the unit does not move
// by its flags (orig: 0x00717050). `speed` is the speed it moves at now (CMovement_CurrentSpeed),
// `walkSpeed` its walk speed: a strafe, straight or diagonal, plays the run or walk animation (the
// model turns towards it, UnitModelYaw); backwards plays WalkBackwards; swimming plays the swim
// direction. Not done: the two cases for a vehicle seat (135) and movement +0x112 bit 2 (119).
std::optional<std::uint16_t> moveAnimation(std::uint32_t flags, float speed, float walkSpeed);

// Which way the unit turns in place this frame: from its turn flags (keyboard turning) or from its
// model catching up with the facing (UnitModelYaw::Result::turn).
enum class TurnInPlace : std::uint8_t { None, Left, Right };

// The shuffle animation for a unit turning in place, nullopt when it does not (orig: 0x0071E180 with
// 0x0071DE90): rooted-in-the-air, swimming, flying and hovering units don't shuffle. Not done: the
// vehicle and movement-flags2 cases of 0x0071C720 and the current-animation checks of 0x0071DE90.
std::optional<std::uint16_t> turnAnimation(std::uint32_t flags, TurnInPlace turn);

// The model's yaw and the spine/head twist of one unit, per frame (orig: the model-facing part of
// the unit update 0x0073DAB0, the spring 0x00719660 and the facing setter 0x00735F60; CGUnit_C
// +0xA94 yaw, +0xA98 its velocity, +0xA9C the spring's weight, +0xAA0 the facing, +0xABC the time
// the facing was set, +0xA38 bit 0 "turning by keys or mouse"). Update it once a frame.
class UnitModelYaw {
public:
    struct Input {
        float facing = 0.0f;     // radians, the unit's orientation
        std::uint32_t flags = 0; // moveFlag
        float dt = 0.0f;         // seconds since the last update
        std::uint32_t nowMs = 0; // a millisecond clock (OsGetAsyncTimeMs)
        float turnRate = std::numbers::pi_v<float>;
        bool alive = true;
        bool hasSpine = false, hasHead = false; // the model has key bone 4 / 6 (+0xA38 0x80 / 0x100)
        bool mounted = false;                   // no spine twist on a mount
        bool self = false;                      // our player: the spine takes the whole lag, others half of it
        bool steering = false;                  // our player turning with the right mouse button (0x005FA6B0)
        bool standing = true;                   // stand state 0: only then does catching up count as turning
    };
    struct Result {
        float yaw = 0.0f;                          // the model's yaw, radians
        float spineTwist = 0.0f, headTwist = 0.0f; // about z, key bones 4 and 6
        TurnInPlace turn = TurnInPlace::None;
    };
    [[nodiscard]] Result update(const Input& in);
    void reset() { m_started = false; }

private:
    void spring(float target, float dt); // 0x00719660
    void follow(const Input& in, bool strafing);
    [[nodiscard]] float catchUp(const Input& in, bool strafing, float delta) const;
    void twist(const Input& in, float delta, Result& out) const;
    bool m_started = false;
    float m_facing = 0.0f, m_yaw = 0.0f, m_velocity = 0.0f, m_weight = 0.0f;
    bool m_holdLag = false; // set while the facing turns by keys or the mouse: no catching up
    std::uint32_t m_facingMs = 0;
};

} // namespace ow::world
