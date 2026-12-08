#pragma once

// Player movement: walking with collision (walls, slopes, steps), jumping/falling, the third-person
// camera and the animation that goes with the movement state. Speeds are the client's defaults
// (MovementInfo speeds as sent by the server for a fresh character). The collision follows the
// client's CMovement (docs/re/collision.md).

#include "ow/core/function_ref.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/unit_motion.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

namespace ow::world {

// MovementFlags and MovementFlags2 bits the client's water-walking collision query reads
// (CMovement_CollisionQueryFlags 0x0075E3D0). Kept here so ow_world needs no dependency on ow/net.
namespace waterWalkFlag {
inline constexpr std::uint32_t kMovement = 0x10000000; // WaterWalking, SMSG_MOVE_WATER_WALK
inline constexpr std::uint32_t kSwimming = 0x200000;   // the query refuses to add liquids while swimming
inline constexpr std::uint16_t kPitch2 = 0x0200;       // flags2 bit accepted instead of a high pitch
// CMovement +0x24 is the movement's pitch; 0x00A37F60 holds -0.6457718f (-37 degrees, big-endian bytes
// bf 25 51 4d). The comparison in 0x0075E3D0 is strict: const < pitch.
inline constexpr float kMinPitch = -0.6457718f;
inline constexpr std::uint32_t kLiquidQuery = 0x10000;
} // namespace waterWalkFlag

// The exact gate from 0x0075E3D0: WaterWalking set, Swimming clear, and either the mover's pitch is above
// -0.6457718 or flags2 has 0x200. When it holds, the query adds 0x10000 and CMap's liquid step keeps only
// LiquidType flag-4 instances (0x007A5A60 / 0x007C94B0; docs/re/collision.md, T-0464).
[[nodiscard]] constexpr bool waterWalkAddsLiquids(std::uint32_t flags, std::uint16_t flags2, float pitch) noexcept {
    using namespace waterWalkFlag;
    return (flags & kMovement) != 0 && (flags & kSwimming) == 0 && (pitch > kMinPitch || (flags2 & kPitch2) != 0);
}

struct PlayerInput {
    bool forward = false, backward = false;
    bool turnLeft = false, turnRight = false;     // A/D (strafe instead while steering with the mouse)
    bool strafeLeft = false, strafeRight = false; // Q/E
    bool jump = false;
    bool sink = false;                // swim down while in water (the crouch key, as in the client)
    bool walk = false;                // walk instead of run
    bool steer = false;               // right mouse: the character faces the camera direction
    float lookX = 0.0f, lookY = 0.0f; // mouse delta (pixels) while a mouse button is held
    float zoom = 0.0f;                // wheel steps, positive = closer
};

// AnimationData.dbc ids used by the controller.
namespace anim {
inline constexpr std::uint16_t kStand = 0, kDeath = 1, kWalk = 4, kRun = 5, kWalkBackwards = 13, kShuffleLeft = 11,
                               kShuffleRight = 12, kJumpStart = 37, kJump = 38, kJumpEnd = 39, kFall = 40;
// AnimationData.dbc row 143 "Sprint": moving faster than 11 yards a second (moveAnimation).
inline constexpr std::uint16_t kSprint = 143;
// The melee swings of the common animation set, played while we are attacking. The ids are
// AnimationData.dbc's (`owtool dbc dump AnimationData`: 16 AttackUnarmed, 17 Attack1H, 18 Attack2H,
// 19 Attack2HL, 46 AttackBow, 85 Attack1HPierce, 87 AttackOff, 88 AttackOffPierce, 117 AttackUnarmedOff).
// The client picks by the equipped weapon's class and subclass (FUN_00755130, T-0459);
// meleeSwingAnimations() implements that choice, UnitAnimator::swingAnimations() the model-only fallback.
inline constexpr std::uint16_t kAttackUnarmed = 16, kAttack1 = 17, kAttack2 = 18, kAttack2HL = 19, kAttackPierce = 85,
                               kAttackOff = 87, kAttackOffPierce = 88, kAttackUnarmedOff = 117;
// The combat ready stances (AnimationData.dbc rows 25..28): what a unit with an attack target stands in between swings
// (readyAnimation()).
inline constexpr std::uint16_t kReadyUnarmed = 25, kReady1H = 26, kReady2H = 27, kReady2HL = 28;
// Swimming (AnimationData.dbc rows 41..45, `owtool dbc dump AnimationData`): idle at the surface,
// moving forward, strafing left/right and backwards.
inline constexpr std::uint16_t kSwimIdle = 41, kSwim = 42, kSwimLeft = 43, kSwimRight = 44, kSwimBackwards = 45;
// The stand states' animations (AnimationData.dbc rows 96..104 and 114..116): sitting on the ground,
// sleeping and kneeling each go down, hold and come back up; the three chair heights only hold.
inline constexpr std::uint16_t kSitGroundDown = 96, kSitGround = 97, kSitGroundUp = 98, kSleepDown = 99, kSleep = 100,
                               kSleepUp = 101, kSitChairLow = 102, kSitChairMed = 103, kSitChairHigh = 104,
                               kKneelStart = 114, kKneelLoop = 115, kKneelEnd = 116;
} // namespace anim

struct Equipment;

// The melee swings a player with `equipment` plays, by the client's weapon rules: {main hand, off hand}.
// `play` gives the animation the unit plays for one it is asked to (0 for none): the client's
// CGUnit_C_MapAnimation (0x007176F0), so a missing swing goes down AnimationData's Fallback chain
// (Attack2HL 19 -> 18 -> 17 -> 16, AttackOff 87 -> 88 -> 16, AttackUnarmedOff 117 -> 87 -> 88 -> 16; T-0529). orig:
// FUN_00755130 (called from NetClient_HandleCombat 0x00756800 on SMSG_ATTACKERSTATEUPDATE; visible items from
// 0x006E04D0, item class/subclass from 0x00758D30/0x00758D80; the off hand is hitInfo & 0x4), docs/protocol/combat.md
// (T-0459).
[[nodiscard]] std::pair<std::uint16_t, std::uint16_t>
meleeSwingAnimations(const Equipment& equipment, core::FunctionRef<std::uint16_t(std::uint16_t)> play);

// The ready stance of a unit with `equipment` while it has an attack target, mapped through `play` as
// meleeSwingAnimations() is. orig: FUN_00714DD0 (CGUnit_C_EmoteStateAnimation 0x0071E0D0's choice,
// docs/re/unit-animation.md "The ready stance"): the main hand's item when it is a weapon, else the off hand's; by its
// subclass 26 Ready1H, 27 Ready2H (26 while the off hand holds any item), 28 Ready2HL; 25 ReadyUnarmed otherwise.
[[nodiscard]] std::uint16_t readyAnimation(const Equipment& equipment,
                                           core::FunctionRef<std::uint16_t(std::uint16_t)> play);

// UNIT_FIELD_BYTES_1 byte 0, the unit's stand state (the server's UnitStandStateType). Dead (7) is
// drawn from the health instead, and Submerged (9) has no animation of its own.
namespace stand {
inline constexpr std::uint8_t kStand = 0, kSit = 1, kSitChair = 2, kSleep = 3, kSitLowChair = 4, kSitMediumChair = 5,
                              kSitHighChair = 6, kDead = 7, kKneel = 8, kSubmerged = 9;
} // namespace stand

struct StandAnimation {
    std::uint16_t animation = anim::kStand;
    bool loop = true; // false for the going-down and getting-up one-shots
};
// The animation a unit in stand state `state` plays when it has nothing better to do, given the state
// it was in before (`previous`, the same as `state` once a change has played out); nullopt when the
// state has none and the unit just stands. Sitting down from standing goes through SitGroundDown,
// standing up from a seat through SitGroundUp, and so on. Plain SitChair (2) has no animation in the
// client either: the server sits a player on a chair with one of the three heights.
// orig: 0x0071E1F0 (CGUnit_C's stand-state case of the animation chooser 0x00724500; docs/re/stand-state.md)
std::optional<StandAnimation> standAnimation(std::uint8_t state, std::uint8_t previous);

// Plays a unit's stand state the way the client does: when the state changes, the transition
// (standAnimation(new, old)) once to its end, then the held animation (standAnimation(new, new)). The
// client remembers the previous state per unit (CGUnit_C + 0x9F8) and updates it as soon as it picked
// the transition; the one-shot's end makes it pick again.
class StandAnimator {
public:
    // `state` is this frame's stand state. `idle`: nothing else (moving, a swing, a spell) is playing,
    // so the stand state may. `finished`: the one-shot the unit is playing has reached its end. Returns
    // the animation to play while idle; nullopt means stand (or what else is playing).
    std::optional<StandAnimation> update(std::uint8_t state, bool idle, bool finished);
    [[nodiscard]] std::uint8_t state() const { return m_state.value_or(stand::kStand); }
    // Whether update() has run: before it, state() is a default, not something the server said.
    [[nodiscard]] bool known() const { return m_state.has_value(); }

private:
    std::optional<std::uint8_t> m_state;        // what we last saw; empty before the first update
    std::optional<StandAnimation> m_transition; // the one-shot playing out, if any
};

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
    // Where our own jump began. MSG_MOVE_JUMP carries it: the client's jump runs between frames (CMovement_Jump from
    // a key or from CGUnit_C_UpdateSwimState's queued event), before the next frame moves the jumper, while ours
    // starts in the frame that already moves it.
    glm::dvec3 takeoffPosition{};
    // A knockback's jump block as the server sent it (zSpeed in the packets' sign, negative is up; the direction's
    // cos and sin; the horizontal speed), which the packets carry unchanged; empty for our own jump or fall.
    struct Launch {
        float zSpeed = 0, cosAngle = 1, sinAngle = 0, xySpeed = 0;
    };
    std::optional<Launch> launch;
    // What moves us, which in the air is not what the keys say: the client keeps the take-off's
    // direction and speed while falling (CMovement_UpdateDirection 0x00987EF0 is skipped) and only
    // notes key changes as pending, applied on landing (0x006EB3B0). On the ground it equals the keys.
    struct Motion {
        bool forward = false, backward = false, strafeLeft = false, strafeRight = false;
        bool operator==(const Motion&) const = default;
    } motion;
    // MovementFlag FallingFar 0x2000: a fall without a jump that has lasted 500 ms, or a jump that has
    // come down more than 1/9 yard below where it started (FUN_0075CF80, 0x007617EA).
    bool fallingFar = false;
    // Swimming: the client sends MSG_MOVE_START_SWIM/STOP_SWIM when this flips. `rising`/`sinking` are the
    // vertical control while swimming, `pitch` the swim pitch (radians, positive up; the movement's +0x5C),
    // which the movement info carries while swimming and MSG_MOVE_SET_PITCH sends when it changes.
    bool swimming = false;
    bool swimBackward = false;
    bool flying = false; // Flying 0x2000000; `rising`/`sinking` are its ascend/descend too
    bool rising = false, sinking = false;
    // This frame the ascend key was let go that had jumped out of the water and was held through the fall back in:
    // the original's AscendStop still sends MSG_MOVE_STOP_ASCEND (capture 2026-11-02-204223, 306.2 s).
    bool ascendReleased = false;
    // This frame a rising jump met a ceiling and its fall started over (CMovement_FallMove 0x007612B0's restart): the
    // client sends CMSG_MOVE_FALL_RESET when the server last heard of us falling (0x0071F2C0).
    bool fallReset = false;
    float pitch = 0.0f;
};

// How deep the player is in the water (T-0125). The server's own hint is UNIT_FLAG_SWIMMING (0x8000 in
// UNIT_FIELD_FLAGS, AC's Unit::SetSwim). The depth test is the client's (0x00730D10, T-0236): swimming starts when
// the water over the feet is deeper than 0.75 of the unit's height and stops 1/36 yard shallower; a swimmer stays at
// its depth, under the surface's ceiling 0.75 of its height down (player.cpp).
enum class SwimState : std::uint8_t {
    Land,    // no liquid under us
    Wade,    // the surface above the feet, shallow enough to walk in it
    Surface, // swimming within a third of a yard of the surface's ceiling, where rising jumps out
    Under,   // swimming, below the surface
};

// Camera_Update's fade of the unit the camera looks at (orig: 0x00606F90 -> 0x004F8660 ->
// CGUnit_C_SetCameraFadeAlpha 0x00737390; docs/re/camera.md "The fade as it closes in"): from the camera's distance
// after collision less its near clip, 255 from 1.8315 yards on, 0 within 1/360, a cosine blend between. Looking up
// from under the pivot height (pitch past 68 degrees) stretches the start. `pitch` is ours (positive looks up).
[[nodiscard]] std::uint8_t cameraProximityFade(float distance, float pitch, float pivotHeight);

// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding) one per session; members grouped by what they do
class PlayerController {
public:
    // The client's speeds: yards/s for the three translations, rad/s for the turn. These are the
    // same values as net::kDefaultMoveSpeeds, kept as literals so ow_world does not have to
    // depend on ow/net for four numbers; tests/player_test.cpp pins them to that one copy.
    static constexpr float kRunSpeed = 7.0f, kWalkSpeed = 2.5f, kBackwardSpeed = 4.5f;
    // The client's swim and flight speeds (net::kDefaultMoveSpeeds); the server sends ours.
    static constexpr float kSwimSpeed = 4.722222f, kSwimBackSpeed = 2.5f, kFlightSpeed = 7.0f, kFlightBackSpeed = 4.5f;
    static constexpr float kTurnRate = std::numbers::pi_v<float>;
    // kGravity is the client's float exactly (0x00A32F74, 0x419A542F); 19.2911f is a different float.
    static constexpr float kJumpVelocity = 7.95577f, kGravity = 19.2911053f; // yards/s, yards/s^2
    // A jump while swimming: the swimmer's jump out at the surface (orig: kSwimJumpZSpeed 0x00AA33E0, CMovement_Jump).
    static constexpr float kSwimJumpVelocity = 9.096748f;

    // Appends the collision triangles inside the box [lo, hi] to `out`, positions relative to
    // `origin` (World::collisionTriangles). Returns false where the world isn't loaded yet.
    using CollisionFn = std::function<bool(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                           std::vector<CollisionTriangle>& out)>;
    // The surface height of the water under (x, y), nullopt when there is none. The app wires this to
    // World::liquidSurfaceAt() (T-0125); without it the player never swims.
    using LiquidFn = std::function<std::optional<float>(const glm::dvec2& xz)>;
    void setLiquidFn(LiquidFn fn) { m_liquid = std::move(fn); }
    // The liquid surfaces' triangles in a box, as CollisionFn gives the world's (World::liquidTriangles):
    // the camera stops at water, from above and from below (cameraWaterCollision, T-0215).
    using LiquidTrianglesFn = std::function<void(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                                 std::vector<CollisionTriangle>& out)>;
    void setLiquidTrianglesFn(LiquidTrianglesFn fn) { m_liquidTriangles = std::move(fn); }
    // Every liquid's surface triangles in a box, terrain and WMO (World::liquidCollisionTriangles): the client's
    // world query with flag 0x20000, which a swimmer's move sweeps against as a ceiling (CMovement_SwimStep).
    void setLiquidCollisionFn(LiquidTrianglesFn fn) { m_liquidCollision = std::move(fn); }
    // Walkable liquids' surface triangles in a box (World::waterWalkCollisionTriangles): only the instances whose
    // LiquidType has flag 0x4, which are the ones query flag 0x10000 keeps. The controller adds them to its ground
    // query while water walking (CMovement_CollisionQueryFlags 0x0075E3D0; T-0464).
    void setWaterWalkCollisionFn(LiquidTrianglesFn fn) { m_waterWalkCollision = std::move(fn); }
    // The flight bounds' triangles in a box (World::flightBoundTriangles): a flier's move collides with them and with
    // the liquids' surfaces besides the world (CMovement_CollisionQueryFlags 0x0075E3D0 adds 0x200 and 0x20000 for
    // Flying).
    void setFlightBoundsFn(LiquidTrianglesFn fn) { m_flightBounds = std::move(fn); }

    explicit PlayerController(glm::dvec3 position = {}, float orientation = 0.0f);

    // Where the world isn't loaded yet the player keeps its height instead of falling.
    // `frameSeconds` is the time since the last update; the move itself steps the whole milliseconds the client would
    // (see update()), so a frame under a millisecond may move nothing and its time counts towards the next.
    void update(float frameSeconds, const PlayerInput& input, const CollisionFn& collide);

    // Server-driven: put the player somewhere (teleport, login) standing, no momentum.
    void teleport(const glm::dvec3& position, float orientation);
    // How many times teleport() has moved us: what was walking us somewhere compares it (click-to-move ends).
    [[nodiscard]] std::uint32_t teleports() const { return m_teleports; }
    // Server-driven: a spline moves us (Charge, a flight path). Each frame the app puts us where it is; the
    // keys do nothing meanwhile and update() only animates. endServerPath() leaves us at its end falling,
    // as the client does (CMSG_MOVE_SPLINE_DONE carries Falling; the landing follows on the next frame).
    void followServerPath(const glm::dvec3& position, float orientation);
    void endServerPath();
    // Server-driven: SMSG_MOVE_KNOCK_BACK throws us (orig CMovement knockback FUN_006E9FF0): swimming or flying
    // stops, and we jump with `verticalSpeed` (the packet's sign, negative is up), flying along `direction`
    // (cos, sin) at `horizontalSpeed` with Forward as the motion, whatever the keys say. The client also marks a
    // pending stop (Forward | PendingStop); ours follows from the keys against that motion (MovementSender), so
    // with forward held the landing keeps running where the client's would stop.
    void knockBack(glm::vec2 direction, float horizontalSpeed, float verticalSpeed);
    [[nodiscard]] bool onServerPath() const { return m_onServerPath; }

    // What this frame's move hands the client's CMovement_UpdateTransport (0x006EC7B0, docs/re/transports.md):
    // `airStep`, a jump, fall, swim or flight step ran (CMovement_FallStep 0x007618B0 and CMovement_SwimStep
    // 0x00760B40 ask to leave a transport first); `ground`, the owner (CollisionTriangle::owner) of the ground a ground
    // or hover step ended on (CMovement_GroundStep 0x007620F0 at its end, CMovement_HoverStep 0x00762980 when it slid
    // along nothing), or of a transport's floor a fall landed on (CMovement_FallMove 0x007612B0 skips a GUID of 0).
    struct TransportContact {
        bool airStep = false;
        std::optional<std::uint32_t> ground;
    };
    [[nodiscard]] const TransportContact& transportContact() const { return m_transportContact; }
    // Moves us with a transport (the client keeps a passenger's position in the transport's frame, so the world
    // position follows it): position and facing change, nothing else (speeds, the fall, the camera's own angle).
    void carry(const glm::dvec3& position, float orientation);

    // Turn the character to `angle` (as orientation(), radians) and leave the camera where it is:
    // what the client does when a swing starts (MSG_MOVE_SET_FACING goes out on the next frame).
    void faceToward(float angle);

    // Melee (T-0631): a swing of ours the server reported (SMSG_ATTACKERSTATEUPDATE; NetClient_HandleCombat 0x00756800
    // plays it in the packet's frame through CGUnit_C_PlayMeleeSwingAnimation 0x00755130, whose choice is
    // meleeSwingAnimations()). It wins the animation for `seconds`, the swing's length. Not while dead.
    // orig: CGUnit_C_PlayAnimation 0x007385C0 (0x007387AF) does not start a combat animation over a playing one: the
    // playing one goes on at twice its speed (0x00735CC0 -> 0x00827000 with 2.0) and the new one waits in +0xB88,
    // which the chooser plays when that ends while we still have an attack target (setReady); otherwise it is lost.
    void swing(std::uint16_t animation, float seconds);
    // The ready stance (readyAnimation(); nullopt for none) and whether we have an attack target. orig:
    // CGUnit_C_EmoteStateAnimation 0x0071E0D0, the chooser's source after moving, looting and a spell kit and before
    // turning and the stand state: a unit with an attack target (+0xA20: set as CMSG_ATTACKSWING goes out and by
    // SMSG_ATTACKSTART, cleared by SMSG_ATTACKSTOP) stands in the waiting swing (+0xB88), else SwimIdle swimming or
    // flying, else the stance.
    void setReady(std::optional<std::uint16_t> ready) { m_ready = ready; }
    void setAttacking(bool attacking) { m_attacking = attacking; }
    // Where the unit we are attacking is (empty when we are not attacking one). While it is set the
    // controller faces it and walks towards it while it is further away than the melee reach, which
    // is what the client does when you attack something across a field: the server refuses the
    // swing until you are close enough (SMSG_ATTACKSWING_NOTINRANGE), and the client keeps trying.
    void setCombatTarget(std::optional<glm::dvec3> position);

    // A spell's animation (T-0126): the precast kit's loop while we cast, the cast kit's one-shot
    // when it goes off (SpellVisualKit AnimId: 51 ReadySpellDirected, 53 SpellCastDirected, ...);
    // nullopt when no spell has one for us. It plays while we stand; moving wins (the server stops
    // the cast anyway) and so does a melee swing.
    void setSpellAnimation(std::optional<std::uint16_t> animation, bool loop) {
        m_spellAnimation = animation;
        m_spellLoop = loop;
    }

    // Our own stand state (UNIT_FIELD_BYTES_1 byte 0, from the server) and whether the animation the
    // model plays has reached its end (World::unitAnimationFinished). While we stand still, sitting,
    // sleeping and kneeling play their animations; moving wins, and the session asks the server to
    // stand us up when we start (Session::updateMover).
    void setStandState(std::uint8_t state, bool animationFinished) {
        m_standState = state;
        m_animationFinished = animationFinished;
    }

    // Speeds from the server (MovementInfo speeds, SMSG_FORCE_*_SPEED_CHANGE); defaults are the client's.
    [[nodiscard]] float runSpeed() const noexcept { return m_runSpeed; }
    [[nodiscard]] float walkSpeed() const noexcept { return m_walkSpeed; }
    [[nodiscard]] float backwardSpeed() const noexcept { return m_backwardSpeed; }
    [[nodiscard]] float turnRate() const noexcept { return m_turnRate; }
    void setSpeeds(float run, float walk, float backward, float turnRate) noexcept {
        m_runSpeed = run;
        m_walkSpeed = walk;
        m_backwardSpeed = backward;
        m_turnRate = turnRate;
    }
    // Server-set inputs, public like the speeds above.
    // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes,misc-non-private-member-variables-in-classes)
    float swimSpeed = kSwimSpeed, swimBackSpeed = kSwimBackSpeed;
    float flightSpeed = kFlightSpeed, flightBackSpeed = kFlightBackSpeed;
    bool rooted = false; // SMSG_FORCE_MOVE_ROOT: no walking or jumping
    // SMSG_MOVE_SET_CAN_FLY: the jump key takes off and ascends instead of jumping. Taking it away in the air
    // ends the flight in a fall (the original acks SMSG_MOVE_UNSET_CAN_FLY with Falling, T-0203).
    bool canFly = false;
    // SMSG_MOVE_SET_CAN_TRANSITION_BETWEEN_SWIM_AND_FLY (MovementFlags2 0x4000): while set, a flier's collision
    // query drops the liquids so it can dive into water (move event 0x38/0x39 in CGUnit_ApplyMoveEvent 0x006ED0F0;
    // CGUnit_C CollisionQueryFlags 0x0075E3D0; T-0465). Cleared by 0x33F, not by taking off/landing.
    bool canTransitionSwimFly = false;
    // SMSG_MOVE_WATER_WALK / SMSG_MOVE_LAND_WALK (MovementFlag 0x10000000): with it, and when
    // waterWalkAddsLiquids()'s pitch gate passes, the ground query includes the walkable liquids' surfaces
    // (0x10000). Server-driven like canFly; Session::moverWaterWalk feeds it (T-0464).
    bool waterWalking = false;
    // The mover's MovementFlags2 from its server state. Only bit 0x200 is read here (the pitch gate's alternative);
    // Session::moverFlags2 feeds it. T-0465's 0x4000 stays in canTransitionSwimFly above.
    std::uint16_t moverFlags2 = 0;
    // SMSG_MOVE_SET_HOVER (MovementFlag Hover 0x40000000): on the ground we float `hoverHeight` above it
    // (UNIT_FIELD_HOVERHEIGHT; orig: CMovement +0xB4 is CGUnit_C +0x83C, which the field's callback 0x0071CA10
    // copies; the client's default is 1) and the jump key does nothing (CMovement_Jump 0x009883F0).
    bool hover = false;
    float hoverHeight = 1.0f;
    // MovementFlags2 0x2 (NoJumping) on the active mover, e.g. a vehicle: the client's CMovement_Jump 0x009883F0
    // refuses the jump key's jump with it, so no Falling flag, jump block or MSG_MOVE_JUMP is sent (T-0462).
    bool noJumping = false;
    // What the animation choice reads besides the keys (T-0396, docs/re/unit-motion.md): stealth's creep flag
    // (UNIT_FIELD_BYTES_1 byte 2 & 0x02), the server spline's flags while one moves us (followServerPath), the
    // BehaviorID of the animation our model plays (World::unitAnimationBehavior), whether a click-to-move action
    // is on (the spine then takes the whole lag), and whether a loot window is open (no catch-up shuffle).
    bool creeping = false;
    std::optional<std::uint32_t> serverSplineFlags;
    std::uint32_t currentAnimationBehavior = kNoBehavior;
    bool clickToMove = false;
    bool looting = false;
    // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes,misc-non-private-member-variables-in-classes)

    // Dead (our own UNIT_FIELD_HEALTH reached 0): we lie where we fell and no input moves us. The
    // ghost the server turns us into afterwards is a separate thing and does walk - setDead(false)
    // for it, with the server's (slower) speeds.
    void setDead(bool dead) {
        if (m_dead == dead) {
            return;
        }
        m_dead = dead;
        if (!dead) {
            return;
        }
        m_swingHold = 0.0f;
        m_swingQueued = 0;
        m_combatTarget.reset();
        m_animation = anim::kDeath; // a one-shot; animationLoops() knows it does not loop
    }
    [[nodiscard]] bool dead() const { return m_dead; }
    // What our model has to twist (key bones 4 SpineLow, 6 Head) and whether we ride: the model yaw lags the
    // facing only on a model with either bone, and a mount takes no spine twist (UnitModelYaw).
    void setModel(bool hasSpine, bool hasHead, bool mounted) {
        m_hasSpine = hasSpine;
        m_hasHead = hasHead;
        m_mounted = mounted;
    }
    // This frame's MovementInfo flags as the animation reads them (moveFlag: direction, turning, falling,
    // swimming, flying); the network layer builds its own from moveState().
    [[nodiscard]] std::uint32_t movementFlags() const;
    // The yaw our model is drawn at (radians) and its spine and head twist, from update() (UnitModelYaw).
    [[nodiscard]] const UnitModelYaw::Result& modelPose() const { return m_modelPose; }
    // A ghost, for the look: the client draws it with the model's ghost (GhostModel.dbc) instead of
    // the character itself. Only the app's renderer cares.
    void setGhost(bool ghost) { m_ghost = ghost; }
    [[nodiscard]] bool ghost() const { return m_ghost; }

    [[nodiscard]] const MoveState& moveState() const { return m_move; }
    // Swimming (T-0125): the state and the surface height it is compared against.
    [[nodiscard]] SwimState swimState() const { return m_swim; }
    [[nodiscard]] bool swimming() const { return m_swim == SwimState::Surface || m_swim == SwimState::Under; }
    // Flying (MovementFlag Flying 0x2000000): taken off with canFly (CMovement_StartFlying 0x00989890).
    [[nodiscard]] bool flying() const { return m_flying; }
    [[nodiscard]] std::optional<float> liquidHeight() const { return m_liquidHeight; }
    // The pitch we swim along (radians, positive up): the view's while steering with the mouse, level at the
    // surface while the view looks less than 18 degrees down (cameraDive).
    [[nodiscard]] float swimPitch() const { return m_swimPitch; }
    [[nodiscard]] const glm::dvec3& position() const { return m_position; }
    [[nodiscard]] float orientation() const { return m_orientation; }
    [[nodiscard]] bool airborne() const { return m_airborne; }
    [[nodiscard]] std::uint16_t animation() const { return m_animation; }
    // The one-shots that play once and hold their last frame until something else starts.
    [[nodiscard]] bool animationLoops() const {
        if (m_dead) {
            return false; // lying there is the end of the death animation
        }
        if (m_spellAnimation && m_animation == *m_spellAnimation) {
            return m_spellLoop;
        }
        if (m_standAnimation && m_animation == m_standAnimation->animation) {
            return m_standAnimation->loop;
        }
        return m_animation != anim::kJumpStart && m_animation != anim::kJumpEnd && !isAttackSwing(m_animation);
    }
    // Any of the weapon swings the client's chooser can play (0x00755130): one-shots, so the controller
    // holds their last frame until the next swing instead of cutting back to the stand animation.
    static constexpr bool isAttackSwing(std::uint16_t animation) {
        return animation == anim::kAttackUnarmed || animation == anim::kAttack1 || animation == anim::kAttack2 ||
               animation == anim::kAttack2HL || animation == anim::kAttackPierce || animation == anim::kAttackOff ||
               animation == anim::kAttackOffPierce || animation == anim::kAttackUnarmedOff;
    }
    // How long the swing playing now has left, in seconds (0 when none plays).
    [[nodiscard]] float swingLeft() const { return m_swingHold; }
    // The speed animation() plays at: twice for a swing another one cut short (swing()).
    [[nodiscard]] float animationRate() const {
        return m_swingHold > 0.0f && m_animation == m_swingAnim ? m_swingRate : 1.0f;
    }

    // The collision size (CreatureModelData of the player's model); defaults to a human's.
    void setShape(const UnitShape& shape);
    [[nodiscard]] const UnitShape& shape() const { return m_shape; }

    // Third-person camera orbiting the head (eyeHeight above the feet), as the client collides it: the
    // pivot drops under a low ceiling, and the camera stops short of walls and the ground behind.
    Camera camera(const CollisionFn& collide);
    [[nodiscard]] float eyeHeight() const noexcept { return m_eyeHeight; }
    void setEyeHeight(float height) noexcept { m_eyeHeight = height; }
    // Added to eyeHeight while we ride a mount (app::MountRig::cameraLift; orig: 0x00604E00). Not done: the client
    // eases the pivot to a new height (0x00603D30, cameraHeightSmoothSpeed); this one takes effect at once.
    void setCameraLift(float lift) noexcept { m_cameraLift = lift; }
    // The spell kits' camera shake this frame (orig: Camera_Update 0x00606F90 adds 0x00606970's offset to the focus
    // it hands Camera_Collide): the pivot and the whole view move by it.
    void setCameraShake(const glm::vec3& offset) noexcept { m_cameraShake = offset; }
    [[nodiscard]] float cameraDistance() const noexcept { return m_cameraDistance; }
    void setCameraDistance(float distance) noexcept { m_cameraDistance = distance; }
    // The camera's pitch (radians, positive looks up), as the mouse sets it.
    void setCameraPitch(float pitch);
    // FlipCameraYaw (orig: 0x005FF2C0 adds to the camera's +0x12C): the camera orbits by `radians`, the facing stays.
    void turnCamera(float radians) noexcept { m_cameraYaw += radians; }
    [[nodiscard]] float cameraPitch() const noexcept { return m_cameraPitch; }
    // The window's width / height: the shape of the camera's frustum test (T-0214).
    void setCameraAspect(float aspect) { m_cameraAspect = aspect; }
    // The fade the last camera() gives the unit it looks at (0..255; 255: far enough), see cameraProximityFade().
    [[nodiscard]] std::uint8_t cameraFade() const noexcept { return m_cameraFade; }

private:
    // moveOnGround()'s cut of a rising sub-move at the step height while climbing (`z` where it starts); nothing
    // when too little is left, which ends the climb.
    // updateSwim()'s part in water deep enough to swim: speeds, pitch, the move flags.
    void swimStep(PlayerInput& in, glm::vec2& velocity, float surface);
    // update()'s parts: closing on a combat target out of reach, and taking off or ending a flight.
    void chaseCombatTarget(const glm::dvec3& target, PlayerInput& in);
    void updateFlying(const PlayerInput& in);
    // camera()'s parts: the world's and the water's triangles in the probe box (the water in both windings), and
    // the eye moved off a water surface it would sit too close to.
    void gatherCameraTriangles(const CollisionFn& collide, const glm::vec3& lo, const glm::vec3& hi);
    [[nodiscard]] glm::vec3 offWater(glm::vec3 eye, const glm::vec3& from, const glm::vec3& back, float distance) const;
    float m_runSpeed = kRunSpeed, m_walkSpeed = kWalkSpeed, m_backwardSpeed = kBackwardSpeed, m_turnRate = kTurnRate;
    float m_eyeHeight = 1.8f;
    float m_cameraLift = 0.0f;     // setCameraLift
    glm::vec3 m_cameraShake{0.0f}; // setCameraShake
    float m_cameraDistance = 6.0f;
    std::uint8_t m_cameraFade = 255;
    // The steps of update().
    void steer(float dt, const PlayerInput& in);
    [[nodiscard]] glm::vec2 groundVelocity(float fwd, float side, bool walk) const;
    // The keys' ground motion split as the client keeps it: the unit direction (CMovement +0x64) and the speed (+0x8C).
    struct GroundMotion {
        glm::vec2 direction{0.0f};
        float speed = 0.0f;
    };
    [[nodiscard]] GroundMotion groundMotion(float fwd, float side, bool walk) const;
    // The frame's ground step toward the move start plus the motion's offset after the move's milliseconds so far.
    [[nodiscard]] glm::vec2 stepToTarget(std::uint32_t ms, const GroundMotion& motion);
    // The whole milliseconds this frame steps (see update()).
    std::uint32_t advanceClock(float frameSeconds);
    void move(float dt, const glm::vec2& step, const CollisionFn& collide);
    // A landing's leftover milliseconds, as a ground step at the keys' velocity.
    void moveAfterLanding(std::uint32_t frameMs, const GroundMotion& keyMotion, const glm::vec2& keyVelocity,
                          const CollisionFn& collide);
    void updateMoveState(const PlayerInput& in, const MoveState::Motion& keys, const glm::vec2& velocity,
                         bool wasAirborne, bool airStart, float dt);
    void updateAnimation(bool walk);
    [[nodiscard]] MotionState motionState() const; // what moveAnimation/turnAnimation read besides the flags
    [[nodiscard]] std::uint16_t serverPathAnimation() const;
    void updateModelYaw(float dt, const PlayerInput& in);
    // The water: work out how deep we are and the vertical speed that floats us at the surface or
    // lets the keys take us down. Returns the factor the horizontal velocity is scaled by (wading).
    void updateSwim(PlayerInput& in, glm::vec2& velocity);
    void updateSwimPitch(const PlayerInput& in);
    void updateFlight(const PlayerInput& in, float fwd, float side, glm::vec2& velocity);
    // The camera and the water (orig 0x006049C0): none, the unit at the surface (camera flag 0x100000) or
    // under it (0x200000), and the pitch the view turns to when that changes, if it still is.
    enum class CameraWater : std::uint8_t { None, Surface, Submerged };
    // The water state the camera keeps (orig 0x006049C0) and its turn of the view on a change.
    void updateCameraWater(float dt, const PlayerInput& in);
    [[nodiscard]] CameraWater cameraWater() const;
    void updateSwimAnimation(bool moving);

    // Movement in coordinates relative to the frame's collision origin (m_triangles).
    // Whether the step used up the frame (orig: GroundStep's returned milliseconds; a fall it starts goes on next
    // frame).
    bool moveOnGround(glm::vec3& p, const glm::vec2& step, float dt);
    void followGroundDown(glm::vec3& p, float length, const glm::vec2& heading, bool cutShort);
    // Adds `move` to the frame's move so far as the client adds it to the unit's float world position.
    [[nodiscard]] std::pair<glm::vec3, glm::vec3> gatherBox(const glm::vec2& step, float dt) const;
    void addMove(glm::vec3& p, const glm::vec3& move) const;
    void addMove(glm::vec3& p, const glm::dvec3& move) const; // a move still on the x87 stack (not rounded to floats)
    std::optional<glm::vec3> groundContactOffset(glm::vec3& p, const SweepHit& hit, const glm::vec2& heading,
                                                 const glm::vec3& dir, float& len, float horizontalLeft,
                                                 float& segmentMs, bool& cutShort);
    void standOnGround(glm::vec3& p);
    bool stepUp(const glm::vec3& p, const glm::vec2& heading, const glm::vec3& n);
    bool stepLandingCarriesOn(const glm::vec3& p, const glm::vec2& forward, const glm::vec3& start, float height);
    void fallFrom(const glm::vec3& p);
    struct FallSnapshot;
    [[nodiscard]] FallSnapshot saveFall() const;
    void restoreFall(const FallSnapshot& s);
    bool walkableContact(const CollisionTriangle& t, const glm::vec3& p, bool& stoppedClimb);
    [[nodiscard]] float stepHeightLeft(double z) const;
    [[nodiscard]] float climbOffset(const glm::vec3& dir, float& length, const SweepHit& hit, glm::vec3 n,
                                    double z) const;
    void moveInAir(glm::vec3& p, glm::vec3 motion, float dt, float verticalAtStart);
    void turnAirMomentum(const glm::vec2& slid);
    void setAirMomentum(const GroundMotion& momentum);
    // moveInAir()'s restart when a rising jump meets a ceiling; `z` is where it starts falling from.
    void restartFall(double z);
    // A fall starts here with the current vertical speed: the start z, speed and time moveInAir() measures from.
    void beginFall(double z);
    // orig: CMovement_FallStep @ 0x007618B0: the fall's vertical motion over the next `dt`, from the fall clock: to
    // where the fall's own curve puts the unit (start z less FUN_00987050's drop at the clock's whole milliseconds).
    [[nodiscard]] float fallStepRise(double z, float dt) const;
    double fallContactTime(float timeLeft, float timeSpent, bool restart, const glm::vec3& from, glm::vec3& motion,
                           float& moved, float horizontal) const;
    [[nodiscard]] bool walkableContactUnder(const SweepHit& hit, const glm::vec3& from, const glm::vec3& motion) const;
    [[nodiscard]] bool overTriangle(const CollisionTriangle& t, const glm::dvec3& point) const;
    std::optional<SweepHit> moveSweep(const glm::vec3& from, const glm::vec3& dir, float length);
    void requestStop();
    void updateDead(PlayerInput in, float dt);
    void jump();
    void fallFromEmptyCache(const glm::vec3& p, float dt);
    static bool holdToRiseBudget(glm::dvec3& move, float& distance, float& riseBudget);
    [[nodiscard]] bool capClimb(const glm::vec3& p, float rise, float& len, bool& cutShort) const;
    void addFallClock(float seconds);
    void fallOnAfterRestart(glm::vec3& p, float dt, float used);
    [[nodiscard]] bool headOnCeiling(const SweepHit& hit, const glm::vec3& dir, float toTop) const;
    void landOn(const SweepHit& hit, float used);
    [[nodiscard]] bool moveSwimming(glm::vec3& p, glm::vec3 motion) const;
    void gatherFlightCollision(const glm::vec3& lo, const glm::vec3& hi);
    // Water-walking query flag 0x10000: appends the flag-4 liquids (turned face-up) to this frame's ground triangles.
    void gatherWaterWalkCollision(const glm::vec3& lo, const glm::vec3& hi);
    struct HoverGround {
        float distance = 0.0f;   // how far below the ground is, at most twice the hover height
        bool nothing = true;     // nothing within twice the hover height: the hover becomes a fall
        std::uint32_t owner = 0; // the ground's CollisionTriangle::owner
    };
    [[nodiscard]] HoverGround hoverGround(const glm::vec3& p) const;
    // Returns false when there is nothing to hover over (the caller starts a fall).
    bool moveHovering(glm::vec3& p, const glm::vec2& step, float dt);
    void swimJump(const glm::vec2& velocity);
    void updateAscendKey(const PlayerInput& in);
    void gatherLiquidCeiling(const glm::vec3& lo, const glm::vec3& hi);
    static ConvexShape swimShape(const UnitShape& shape);
    void startFalling();
    void land();
    // The swing that plays (swing()): it holds the animation until its length has run out.
    void updateCombat(float dt);

    glm::dvec3 m_position;
    float m_orientation;
    float m_cameraYaw, m_cameraPitch = -0.3f;
    bool m_airborne = false;
    float m_verticalSpeed = 0.0f;
    bool m_flying = false;
    UnitModelYaw m_modelYaw;
    UnitModelYaw::Result m_modelPose;
    bool m_hasSpine = false, m_hasHead = false, m_mounted = false;
    // The client's millisecond clock (OsGetAsyncTimeMs 0x0086AE20), run from the frames' seconds: the microseconds
    // they add up to, and the whole milliseconds the last update stepped to.
    std::int64_t m_clockUs = 0;
    std::uint32_t m_nowMs = 0;
    // The seconds into its move() that the last air step landed, or below 0 when it did not land.
    float m_landedAfter = -1.0f;
    float m_stateTime = 0.0f; // seconds in the current airborne/landing phase
    bool m_jumped = false;
    // In the air: the horizontal velocity and the motion of the take-off (or of a standing jump's first
    // key, at walk speed), and the height the fall started at (FallingFar).
    glm::vec2 m_airVelocity{0.0f};
    MoveState::Motion m_airMotion;
    GroundMotion m_airMomentum; // the fall's direction (+0x70/+0x74) and speed (+0x8C); m_airVelocity is their product
    GroundMotion m_keyMotion;   // the frame's key motion, which a landing takes as the new direction and speed
    double m_fallStartZ = 0.0;
    // The client's fall clock (CMovement +0xB8, +0x80): the vertical speed the fall started with at m_fallStartZ
    // (ours upward positive; the client keeps it downward positive) and the time since (beginFall()). The client counts
    // whole milliseconds because its frames are whole milliseconds; ours are not, so the seconds are kept exactly.
    float m_fallStartSpeed = 0.0f;
    // orig: the move start (CMovement +0x4C, x and y), the milliseconds moved since (+0x60), and the motion they belong
    // to; CMovement_BeginFall 0x009881D0 / CMovement_Land 0x00988490 restart it here (m_moveRestart).
    glm::vec2 m_moveStart{0.0f};
    GroundMotion m_moveMotion;
    std::uint32_t m_moveMs = 0;
    bool m_moveRestart = true;
    float m_fallSeconds = 0.0f;
    glm::vec2 m_moveDirection{1.0f, 0.0f}; // CMovement +0x70/+0x74: the ground step's direction
    bool m_fallReset = false;              // moveInAir() restarted the fall this frame (MoveState::fallReset)
    // Swimming: the state and the surface under us (none on land). While swimming,
    // m_verticalSpeed is the swim's vertical speed (downward positive, like the packets).
    SwimState m_swim = SwimState::Land;
    std::optional<float> m_liquidHeight;
    float m_swimPitch = 0.0f;
    LiquidFn m_liquid;
    LiquidTrianglesFn m_liquidTriangles, m_liquidCollision, m_waterWalkCollision, m_flightBounds;
    // The liquid surfaces around this frame's swim move, facing down (the client's cache 0x00ADBA54), and the shape
    // swept against them: the unit's, kSwimStart of its height tall.
    std::vector<CollisionTriangle> m_liquidCeiling;
    // The jump out of the water clears Ascending; the key held since doesn't ascend again until pressed again (the
    // original's AscendStart comes on the key press).
    bool m_ascendKeyUsed = false;
    // The pitch the view turns to after the water state changed, while it still is.
    CameraWater m_cameraWater = CameraWater::None;
    std::optional<float> m_cameraPitchTarget;
    std::vector<CollisionTriangle> m_waterTriangles; // the camera's, both windings, reused per frame
    // Dead or a ghost: see setDead()/setGhost().
    bool m_dead = false, m_ghost = false;
    bool m_onServerPath = false;
    TransportContact m_transportContact; // move(): this frame's
    std::uint16_t m_animation = anim::kStand;
    std::optional<std::uint16_t> m_spellAnimation; // setSpellAnimation
    bool m_spellLoop = true;
    // The stand state (setStandState) and the animation it plays this frame, if any.
    std::uint8_t m_standState = stand::kStand;
    bool m_animationFinished = false;
    StandAnimator m_stand;
    std::optional<StandAnimation> m_standAnimation;
    MoveState m_move;
    // Melee: the swing playing (`m_swingAnim`, for `m_swingHold` more seconds; swing()). `m_combatTarget` is where the
    // attacked unit is; we walk towards it while it is out of reach.
    // A swing that came while one played waits in `m_swingQueued` (`m_queuedSeconds` long) and the playing one goes on
    // at `m_swingRate` 2. `m_ready`, `m_attacking`: setReady(), setAttacking(); `m_readyChosen`: this frame's chooser
    // reached the stance.
    float m_swingHold = 0.0f;
    std::uint16_t m_swingAnim = anim::kAttack1;
    float m_swingRate = 1.0f;
    std::uint16_t m_swingQueued = 0;
    float m_queuedSeconds = 0.0f;
    std::optional<std::uint16_t> m_ready;
    bool m_attacking = false;
    bool m_readyChosen = false;
    std::optional<glm::dvec3> m_combatTarget;
    std::uint32_t m_teleports = 0; // teleports()
    // How close we have to be before a swing is worth sending: the server refuses beyond the
    // target's reach (about 5 yards), so stop just inside it.
    static constexpr double kMeleeReach = 4.5;
    UnitShape m_shape;
    ConvexShape m_convex = ConvexShape::unit(m_shape);
    ConvexShape m_swimConvex = swimShape(m_shape);
    float m_cameraAspect = 1.6f;
    // A climb over a step in progress (the client's movement flag 0x4000000) and the height it began
    // at (CMovement +0x88): set by stepUpProbe, ended on walkable ground or by a fall.
    bool m_stepping = false;
    // The collision cache's box (CMovement_GatherMoveCollision / CMovement_GatherCollision, 0x00CA1660) in world
    // floats, and the world's triangles while move() runs, for the sweeps that gather again (moveSweep).
    glm::vec3 m_cacheLo{0.0f}, m_cacheHi{0.0f};
    const CollisionFn* m_collide = nullptr;
    MoveState::Motion m_heldKeys{}; // last frame's keys (CMovement_RequestStop on letting go)
    double m_stepStartZ = 0.0;
    std::vector<CollisionTriangle> m_triangles; // this frame's, reused to avoid allocating per frame
};

} // namespace ow::world
