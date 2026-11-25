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

// The movement animation ids these functions answer besides the anim:: ones in player.hpp (AnimationData.dbc).
namespace anim {
inline constexpr std::uint16_t kStealthWalk = 119, kStealthStand = 120, kFly = 135, kHover = 193;
}

// MoveSpline flags the animation choice reads (CMovement +0xBC's +0x20; AzerothCore's MoveSplineFlag names).
namespace splineFlag {
inline constexpr std::uint32_t kFalling = 0x200, kNoSpline = 0x400, kFlying = 0x2000;
}

// Vehicle.dbc flags the animation and model yaw read (the unit's vehicle kit +0xF5C, its row +0xC, flags +4).
// AzerothCore has no names for these three; ours say what the client does with them.
namespace vehicleFlag {
inline constexpr std::uint32_t kPitchSpine = 0x200;       // yaw = facing; key bone 4 turns by the unit's pitch
inline constexpr std::uint32_t kNoModelLag = 0x1000;      // yaw = facing
inline constexpr std::uint32_t kSpellHoldsTurn = 0x10000; // no turn in place while a spell kit plays
} // namespace vehicleFlag

// The unit's vehicle kit (CGUnit_C +0xF5C), when it has one with a Vehicle.dbc row.
struct VehicleKitState {
    std::uint32_t flags = 0; // Vehicle.dbc flags (vehicleFlag)
    // kit +0x58 bit 26: a seat's vehicle animation (VehicleSeat VehicleEnterAnim, VehicleExitAnim, VehicleRideAnimLoop)
    // plays on the whole model (bone slot 26; 0x00756F80). openwow plays none of these yet, so it is never set.
    bool seatAnimation = false;
};

// What the animation choice reads of a unit besides its movement flags.
struct MotionState {
    std::uint16_t flags2 = 0;                 // MovementFlags2 (CMovement +0x48); 0x4 is read
    std::optional<std::uint32_t> splineFlags; // the server spline moving it (CMovement +0xBC), its flags
    bool creeping = false;                    // UNIT_FIELD_BYTES_1 byte 2 & 0x02 (UNIT_VIS_FLAGS_CREEP): stealthed
    std::optional<VehicleKitState> vehicle;   // its vehicle kit with a Vehicle.dbc row
    // A spell visual kit plays on the unit: its precast kit (+0xA38 0x400, Spell_C_PlayPrecastKit 0x007FA2E0 through
    // 0x00715AF0, cleared at the cast's end) or a kit's animation (+0xFA4 != -1, CGUnit_C_PlayKitAnimAndProcs
    // 0x0073B140).
    bool spellKit = false;
};

// Whether the unit's vehicle kit keeps it from turning in place (orig: VehicleKit_HoldsTurn 0x007571C0): a seat
// animation on its whole model, or Vehicle flag 0x10000 while a spell kit plays. The client also skips a JumpStart
// or Fall animation for it (0x0073ED10's move events 0xBB, 0xF0, 0x346), which openwow's remote units never play.
bool vehicleKitHoldsTurn(const MotionState& state);

// The movement animation for these flags (AnimationData ids), nullopt when the unit does not move
// by its flags (orig: 0x00717050). `speed` is the speed it moves at now (CMovement_CurrentSpeed),
// `walkSpeed` its walk speed: swimming or flying plays the swim direction; a flying server spline
// plays Fly; backwards plays WalkBackwards; stealthed, StealthWalk; else a strafe, straight or
// diagonal, plays the run or walk animation (the model turns towards it, UnitModelYaw).
std::optional<std::uint16_t> moveAnimation(std::uint32_t flags, float speed, float walkSpeed,
                                           const MotionState& state = MotionState());

// AnimationData BehaviorID of an animation with no row, and of a unit with no model (orig: 0x007176B0's 0x1FA).
inline constexpr std::uint32_t kNoBehavior = 0x1FA;

// The idle animation when nothing else plays (orig: CGUnit_C_IdleAnimation 0x0071E340 with 0x0071C6C0), nullopt
// when the unit keeps the animation it plays (`currentBehavior`, its BehaviorID): JumpEnd until it ends (+0xA38 0x4)
// and Settle (0x1D0, which the client returns as the idle itself). Else SwimIdle swimming or flying, StealthStand
// stealthed, Hover for a hovering or gravity-free unit or one on a flying spline, else Stand. Left to the caller: a
// passenger seated with a ride animation keeps it (+0xF60 state 3, 0x00747B20). Not done: +0xA38 0x800000, a flying
// unit's JumpStart (0x0073ED10's move event 0x346), which openwow's units never play.
std::optional<std::uint16_t> idleAnimation(std::uint32_t flags, const MotionState& state = MotionState(),
                                           std::uint32_t currentBehavior = kNoBehavior);

// Whether the animation the model plays (its BehaviorID) keeps the unit from turning in place (orig: the five
// tests in 0x0071DE90): the emotes (0x0071D940), the spell casts (0x0071D380) and the thrown, bow and rifle
// attack/load/hold animations (0x0071DA20, 0x0071DA60, 0x0071DAA0).
bool animationHoldsTurn(std::uint32_t behaviorId);

// Which way the unit turns in place this frame: from its turn flags (keyboard turning) or from its
// model catching up with the facing (UnitModelYaw::Result::turn).
enum class TurnInPlace : std::uint8_t { None, Left, Right };

// The shuffle animation for a unit turning in place, nullopt when it does not (orig: 0x0071E180 with
// 0x0071DE90 and 0x0071C720): rooted-in-the-air (or flags2 0x4), swimming, flying and hovering units and units on
// a flying spline don't shuffle, nor a unit whose vehicle kit holds it (vehicleKitHoldsTurn), nor while the model
// plays an animation animationHoldsTurn names or JumpEnd, Birth or Submerge (`currentBehavior`; +0xA38 & 0x40000C).
std::optional<std::uint16_t> turnAnimation(std::uint32_t flags, TurnInPlace turn,
                                           const MotionState& state = MotionState(),
                                           std::uint32_t currentBehavior = kNoBehavior);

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
        bool self = false;                      // our player (with clickToMove: the spine takes the whole lag)
        bool clickToMove = false;               // our player has a click-to-move action (not 0xD, none)
        bool looting = false;                   // our player has a loot window's guid (+0x18E0): no catch-up shuffle
        bool steering = false;                  // our player turning with the right mouse button (0x005FA6B0)
        bool standing = true;                   // stand state 0: only then does catching up count as turning
        std::uint32_t vehicleFlags = 0;         // Vehicle.dbc flags of its vehicle kit (vehicleFlag), 0 without one
        bool boarding = false;                  // a passenger getting on or off its seat (+0xF60 +0x14 state 2 or 5)
        float pitch = 0.0f;                     // the unit's pitch, radians (vtable +0x14C: +0x7AC, GetUnitPitch)
    };
    struct Result {
        float yaw = 0.0f;                          // the model's yaw, radians
        float spineTwist = 0.0f, headTwist = 0.0f; // about z, key bones 4 and 6
        float spinePitch = 0.0f;                   // about y, key bone 4 (Vehicle flag 0x200: minus the pitch)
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
