#pragma once

// The client's missile trajectory: where a spell with a SpellMissile row of flag 1 (a vehicle's cannon, a jump) goes,
// sent with CMSG_CAST_SPELL's trajectory form (T-0260, docs/re/spell-rules.md "The missile trajectory").
//
// orig: the solve @ 0x006FCD60, called by the aim @ 0x00809F80 from Spell_C_SendCastSpell @ 0x0080AC90. Pitch and
// speed start at the middle of the row's ranges (or the vehicle's aim angle and power), get the row's random spread
// and a jitter of +-0.01, the source +-0.1 across and +-0.01 up; the missile then flies 0.1 s steps from the source
// along the facing under the row's gravity until World_Intersect stops it or the row's duration (at most 200 steps)
// runs out. The destination is where it stopped. With a $AIM transform, the direction is turned by it before the
// flight (T-0463).

#include "ow/core/function_ref.hpp"
#include "ow/formats/m2.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>

namespace ow::db {
class RecordView;
}

namespace ow::app {

// SpellMissile.dbc, as the solve reads it (row offsets +4..+0x38).
struct SpellMissile {
    std::uint32_t id = 0, flags = 0; // flags 1: the cast carries a trajectory
    float pitchMin = 0, pitchMax = 0, speedMin = 0, speedMax = 0;
    float facingSpreadMin = 0, facingSpreadMax = 0, pitchSpreadMin = 0, pitchSpreadMax = 0;
    float speedSpreadMin = 0, speedSpreadMax = 0;
    float gravity = 0, maxDuration = 0, collisionRadius = 0;
    [[nodiscard]] bool trajectory() const { return (flags & 1) != 0; }
};
[[nodiscard]] SpellMissile readSpellMissile(const db::RecordView& row);

// The caster as the solve sees it.
struct TrajectoryCaster {
    glm::vec3 source{0.0f};         // where the missile leaves the caster (missileSource's answer)
    glm::vec3 base{0.0f};           // the start of the line of sight to the source: the model's collision-box middle
    float facing = 0.0f;            // radians
    std::uint32_t vehicleFlags = 0; // Vehicle.dbc flags of the caster's vehicle kit: 0x10 aim angle, 0x40 its limits,
                                    // 0x800 aim power
    float vehiclePitchMin = 0.0f, vehiclePitchMax = 0.0f; // Vehicle.dbc +0x10/+0x14
    float aimAngle = 0.0f;                                // the unit's aim angle (+0x7AC; VehicleAimGetAngle)
    float aimPower = 0.0f;                                // VehicleAimGetNormPower (0x00C24958)
    // The client turns the direction by the combined unit/model matrix only when its movement flags do not have
    // 0x2200000 (swimming/flying) and its loaded model has +0x10 flag 0x8000. Callers set this from the mover's flags
    // and a loaded model with $AIM; unset leaves the direction as before (T-0260, T-0564).
    bool aimOrientation = false;
    // The combined matrix the client builds at 0x006F1D20: unit+0xF4 * (model+0x28)+0xC4, i.e. the unit's instance
    // transform times the model's local/vehicle transform (model+0xB4..+0xF0, not an M2 bone). A nullopt means the
    // unit has no loaded model with an $AIM event. The solve uses its rotation only; its translation is ignored.
    std::optional<glm::mat4> aimTransform = std::nullopt;
};

struct Trajectory {
    float pitch = 0.0f, speed = 0.0f;
    glm::vec3 source{0.0f}, dest{0.0f};
    float time = 0.0f; // s
};

// The first surface on the segment from `a` to `b` (World_Intersect flags 0x100111): its fraction of the way, nullopt
// for none.
using SegmentHit = core::FunctionRef<std::optional<float>(const glm::vec3& a, const glm::vec3& b)>;
// A uniform random number in [0, 1) (the client's CRandom at 0x00B2FA30, as (r & 0x7FFFFF | 1.0f) - 1).
using Uniform01 = core::FunctionRef<float()>;

[[nodiscard]] Trajectory solveTrajectory(const SpellMissile& missile, const TrajectoryCaster& caster, SegmentHit hit,
                                         Uniform01 random);

// orig: the $AIM turn in Spell_C_SolveTrajectory @ 0x006FCD60 (the matrix from 0x006F1D20, its columns scaled by
// 0x004C1BF0, right-multiplied by Rz(-facing) through 0x004C3380, then applied by 0x0057C2E0). Returns nullopt when
// the client skips the turn: the raw matrix has [2][2] >= 1.
[[nodiscard]] std::optional<glm::vec3> aimDirection(glm::vec3 direction, const glm::mat4& transform, float facing);

// A ballistic shot at `pitch` (radians) over `delta` under `gravity` (orig: 0x0076C070). Kind::Degenerate when the
// pitch is vertical, the horizontal distance or the gravity is ~0 (below 1e-4; nothing is written); Kind::None when no
// speed reaches (2 (h tan(pitch) - dz) / g <= 0.01); else the launch speed, the flight time and the velocity.
struct Ballistic {
    enum class Kind : std::uint8_t { None, Degenerate, Solved };
    Kind kind = Kind::None;
    float speed = 0.0f, time = 0.0f;
    glm::vec3 velocity{0.0f};
};
[[nodiscard]] Ballistic solveBallistic(float pitch, glm::vec3 delta, float gravity);
// The flight time of a shot at `pitch` and `speed` over `delta` under `gravity` (orig: 0x0076BF80): horizontal
// distance / horizontal speed, else (straight up or down) the time to cover dz; -1 when it never gets there.
[[nodiscard]] float ballisticTime(float pitch, float speed, glm::vec3 delta, float gravity);

// SpellVisual's MissileAttachment (+0x40) as the M2 attachment id it names (orig: the table at 0x00ADAA20 read by
// 0x0071A7F0/0x0071A860; index 13, a mount's, is not done: nullopt), or nullopt for -1 and out of range.
[[nodiscard]] std::optional<std::uint32_t> missileAttachmentId(std::int32_t index);

// The M2 events a missile leaves a unit's model from, in the order the client tries them (0x0071A720): $CSL, $CSR,
// $CST; and $AIM (0x4D494124), which the solve tries first.
inline constexpr std::uint32_t kEventAim = formats::kEventAim;
inline constexpr std::array<std::uint32_t, 3> kCastEvents{0x4C534324, 0x52534324, 0x54534324};

} // namespace ow::app
