#pragma once

// Click-to-move: the client walking our character to something by itself. With the `autoInteract` cvar on, a
// right-click on a corpse or an NPC out of reach starts it (loot: action 6, NPC: 5, skin: 9) and the interaction
// runs on arrival; so do a right click on the ground (4) and on a unit to attack (10, or 2 to turn within reach);
// /follow is 3. This is the state machine alone (the globals at 0x00CA11A8..0x00CA126C); Hud drives it with our
// position and applies what it asks for. docs/re/click-to-move.md.

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

namespace ow::app {

// g_clickToMoveAction 0x00CA11F4. Only the actions whose callers we have read are named; the table below has all.
enum class ClickToMoveAction : std::uint8_t {
    TurnOnly = 2,      // turn to a facing and stop (0x0072B660: an attack right-click within reach)
    Follow = 3,        // /follow (Script_FollowUnit)
    Point = 4,         // a place on the ground (GameUI_OnWorldClick 0x00527360 -> 0x0072B6D0)
    Npc = 5,           // talk to an NPC (CGPlayer_C_InteractNpc 0x006DDBB0)
    Loot = 6,          // loot a corpse (CGPlayer_C_LootUnit 0x006DAD90, CGPlayer_C_LootCorpse 0x006DAC40)
    GameObject = 7,    // use a game object
    Action8 = 8,       // client action 8, meaning not yet RE'd (0x007317A0, table 0x00ADAAB8)
    Skin = 9,          // cast the skinning spell (0x006D6F40)
    Attack = 10,       // walk to where a unit stood, then attack it (0x0072EE20)
    RangedAttack = 11, // the same with autoRangedCombat and a ranged auto attack: walks after the unit
    None = 13,
};

// The per-action table at 0x00ADAAB8, 12 bytes each.
struct ClickToMoveRule {
    bool moves = false;      // +0: the action walks (the others only turn)
    float maxDistanceSq = 0; // +4: refused at the start, and given up, at this distance or more; 0: no limit
    bool stuckCheck = false; // +8: give up after standing still for five updates
    bool noArrival = false;  // +9: never arrives
};
inline constexpr ClickToMoveRule kClickToMoveTurnOnly;
inline constexpr auto kClickToMoveRules = std::to_array<ClickToMoveRule>({
    kClickToMoveTurnOnly,
    kClickToMoveTurnOnly,
    kClickToMoveTurnOnly,
    {.moves = true, .maxDistanceSq = 900.0f},
    {.moves = true, .stuckCheck = true},
    {.moves = true, .maxDistanceSq = 6400.0f, .stuckCheck = true},
    {.moves = true, .maxDistanceSq = 6400.0f, .stuckCheck = true},
    {.moves = true, .maxDistanceSq = 6400.0f, .stuckCheck = true},
    {.moves = true, .stuckCheck = true, .noArrival = true},
    {.moves = true, .maxDistanceSq = 6400.0f, .stuckCheck = true},
    {.moves = true, .maxDistanceSq = 6400.0f, .stuckCheck = true},
    {.moves = true, .stuckCheck = true},
});
static_assert(kClickToMoveRules.size() == 12);

// Where a follow stops running: 3 yards (orig: 0x0071B3B0 case 3, 9.0 squared at 0x00ADAAA0).
inline constexpr float kFollowArrival = 3.0f;
// Where the walk to a place ends: half a yard (0.25 squared at 0x00ADAAAC), scaled by our speed as the walk goes.
inline constexpr float kPointArrival = 0.5f;
// Where the walk to an NPC ends: half its combat reach + 2 yards (orig: 0x0071B3B0 case 5).
[[nodiscard]] float clickToMoveNpcArrival(float targetCombatReach);
// Where the walk to a corpse ends: the melee range (ow::client::lootRange) less 4/3 (orig: 0x0071B3B0 case 6).
[[nodiscard]] float clickToMoveLootArrival(float meleeRange);
// Where the walk to a corpse to skin ends: 0.9 of the skinning spell's maximum range (orig: 0x0071B3B0 case 9,
// the factor is the float at 0x00A02A34).
[[nodiscard]] float clickToMoveSkinArrival(float spellMaxRange);

class ClickToMove {
public:
    // Our mover this frame.
    struct Mover {
        glm::vec3 position{};
        float facing = 0;          // radians
        bool moving = false;       // MovementFlags & 3: forward or backward
        bool swimsOrFlies = false; // MovementFlags & 0x2200000: distances are 3D then
        float speed = 7.0f;        // the run speed, or the walk speed while walking (MovementFlags & 0x100)
    };
    struct Arrival {
        ClickToMoveAction action = ClickToMoveAction::None;
        std::uint64_t guid = 0;
    };
    // What one update asks of the mover.
    struct Step {
        std::optional<float> facing;    // turn to this now
        bool forward = false;           // keep running forward this frame
        std::optional<Arrival> arrival; // we are there: stop, and act once we stand
    };

    [[nodiscard]] bool active() const { return m_action != ClickToMoveAction::None; }
    [[nodiscard]] ClickToMoveAction action() const { return m_action; }
    [[nodiscard]] std::uint64_t target() const { return m_guid; }

    // Starts walking to `guid` at `targetPosition`, to stop `arrival` yards from it. A place (4) and the attack walk
    // (10) go to `targetPosition` itself, whatever the object does afterwards; turning (2) turns to `facing` and
    // ends. False when the action has a range and the target is beyond it (the caller says
    // ERR_AUTOFOLLOW_TOO_FAR, error 0x139); a walk already under way has ended either way. orig: 0x00727400 with
    // 0x00715C70.
    bool start(ClickToMoveAction action, std::uint64_t guid, const glm::vec3& targetPosition, float arrival,
               const Mover& mover, std::uint32_t nowMs, float facing = 0.0f);
    // Ends it without arriving (orig: 0x007272C0(0, 1)): our own movement keys, a teleport, a knockback.
    void stop();
    // Whether a follow (action 3) has ended since the last call: 0x007272C0 fires AUTOFOLLOW_END (event 0x166) for
    // it, however it ended.
    [[nodiscard]] bool takeFollowEnded() { return std::exchange(m_followEnded, false); }
    // Whether the action walks to the place stored at the start rather than after its object (orig: 0x007317A0's
    // cases 4 and 10).
    [[nodiscard]] bool fixedDestination() const {
        return m_action == ClickToMoveAction::Point || m_action == ClickToMoveAction::Attack;
    }
    // One frame. `targetPosition` is the object's: empty when it is gone or no longer one to walk to, which ends the
    // walk unless it goes to a fixed place (fixedDestination), where it only decides what we face on arrival.
    // orig: 0x007317A0 as the player's update calls it while sober (0x006DEB30); the swim pitch is not steered.
    Step update(const Mover& mover, const std::optional<glm::vec3>& targetPosition, std::uint32_t nowMs);

private:
    // update()'s parts: where it goes (2 and 8: 0, 0, 0); one more update that looks stuck, true once there were too
    // many; the arrival at an object or a place.
    [[nodiscard]] glm::vec3 destination(bool towardFacing, const std::optional<glm::vec3>& targetPosition) const;
    bool tooStuck();
    Step arrive(Step step, const Mover& mover, const std::optional<glm::vec3>& targetPosition);
    // Whether to run this update: a stopped follow only once the leader is far enough (`away3`: squared, in 3D).
    [[nodiscard]] bool runs(const Mover& mover, float away3) const;
    // orig: 0x00731650. The facing after this frame's turn toward `wanted`; empty once we face it.
    std::optional<float> turn(float facing, float wanted, float maxStep);

    ClickToMoveAction m_action = ClickToMoveAction::None; // 0x00CA11F4
    std::uint64_t m_guid = 0;                             // 0x00CA11F8
    glm::vec3 m_destination{};                            // 0x00CA1264
    float m_facing = 0;                                   // 0x00CA11EC
    glm::vec3 m_lastPosition{};                           // 0x00CA1258
    std::uint32_t m_lastMs = 0;                           // 0x00CA11F0
    float m_turnRate = 0;                                 // 0x00CA11DC, radians a second; pi until the first turn
    float m_arrival = 0;                                  // 0x00CA11E4
    int m_stuck = 0;                                      // 0x00CA11D4
    bool m_faced = false;                                 // 0x00CA1200 & 2: we have faced the target once
    bool m_followEnded = false;
};

} // namespace ow::app
