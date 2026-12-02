#include "ow/app/missile_trajectory.hpp"

#include "ow/db/dbc.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace ow::app {
namespace {
constexpr float kStep = 0.1f;          // s per step (0x009E3004)
constexpr float kGravityScale = 0.01f; // gravity times a step squared (0x00A32E24)
constexpr int kMaxSteps = 200;
constexpr float kNoDuration = 1e-4f; // 0x009E8CD0
constexpr float kStepsPerSecond = 10.0f;
} // namespace

SpellMissile readSpellMissile(const db::RecordView& row) {
    using S = db::schema::SpellMissile;
    return {
        .id = row.getUInt32(S::kId),
        .flags = row.getUInt32(S::kFlags),
        .pitchMin = row.getFloat(S::kPitchMin),
        .pitchMax = row.getFloat(S::kPitchMax),
        .speedMin = row.getFloat(S::kSpeedMin),
        .speedMax = row.getFloat(S::kSpeedMax),
        .facingSpreadMin = row.getFloat(S::kFacingSpreadMin),
        .facingSpreadMax = row.getFloat(S::kFacingSpreadMax),
        .pitchSpreadMin = row.getFloat(S::kPitchSpreadMin),
        .pitchSpreadMax = row.getFloat(S::kPitchSpreadMax),
        .speedSpreadMin = row.getFloat(S::kSpeedSpreadMin),
        .speedSpreadMax = row.getFloat(S::kSpeedSpreadMax),
        .gravity = row.getFloat(S::kGravity),
        .maxDuration = row.getFloat(S::kMaxDuration),
        .collisionRadius = row.getFloat(S::kCollisionRadius),
    };
}

// orig: the $AIM turn in 0x006FCD60. 0x006F1D20 reads `transform` from (model+0x28)+0xC4, refreshed from the
// model+0xB4 frame written by CM2Model_SetLocalTransform (0x0082DD80); the solve
// skips it unless the unit's movement flags lack 0x2200000 and its loaded model has +0x10 flag 0x8000 (the caller's
// `aimOrientation`), then scales the three columns by 1/length(column 0) (0x004C1BF0), drops the translation,
// right-multiplies Rz(-facing) (0x004C3380) and applies the upper 3x3 to the direction (0x0057C2E0). The raw [2][2]
// >= 1 guard is the client's: those transforms leave the direction alone.
std::optional<glm::vec3> aimDirection(glm::vec3 direction, const glm::mat4& transform, float facing) {
    if (transform[2][2] >= 1.0f) {
        return std::nullopt;
    }
    const float scale = 1.0f / std::sqrt(glm::dot(glm::vec3(transform[0]), glm::vec3(transform[0])));
    glm::mat3 rotation(transform);
    rotation[0] *= scale;
    rotation[1] *= scale;
    rotation[2] *= scale;
    // 0x004C3290's rotation by -facing, as columns (the client's matrix is column-major).
    const float c = std::cos(facing);
    const float s = std::sin(facing);
    const glm::mat3 unrotate(glm::vec3(c, -s, 0.0f), glm::vec3(s, c, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    return rotation * unrotate * direction;
}

// orig: 0x006FCD60 with its last argument 0 (the aim's call: the random spread, no list of points). With a supplied
// $AIM matrix the direction is turned by it first (T-0463, below); the gate and the matrix come from the caller. Not
// done: the collision-radius sweep, which only the call with that argument set makes.
Trajectory solveTrajectory(const SpellMissile& m, const TrajectoryCaster& caster, SegmentHit hit, Uniform01 random) {
    constexpr std::uint32_t kAimAngle = 0x10;
    constexpr std::uint32_t kAimLimits = 0x40;
    constexpr std::uint32_t kAimPower = 0x800;
    Trajectory out;
    if ((caster.vehicleFlags & kAimAngle) != 0) {
        out.pitch = caster.aimAngle;
        if ((caster.vehicleFlags & kAimLimits) != 0) {
            out.pitch = std::clamp(out.pitch, caster.vehiclePitchMin, caster.vehiclePitchMax);
        }
    } else {
        out.pitch = (m.pitchMax + m.pitchMin) * 0.5f;
    }
    out.speed = (caster.vehicleFlags & kAimPower) != 0 ? (m.speedMax - m.speedMin) * caster.aimPower + m.speedMin
                                                       : (m.speedMax + m.speedMin) * 0.5f;
    out.source = caster.source;
    // The spread, then a jitter, in the client's order of draws.
    out.pitch += m.pitchSpreadMin;
    out.pitch += random() * (m.pitchSpreadMax - m.pitchSpreadMin);
    out.speed += m.speedSpreadMin;
    out.speed += random() * (m.speedSpreadMax - m.speedSpreadMin);
    const float facing = m.facingSpreadMin + random() * (m.facingSpreadMax - m.facingSpreadMin) + caster.facing;
    out.pitch += random() * 0.02f - 0.01f;
    out.speed += random() * 0.02f - 0.01f;
    out.source.x += random() * 0.2f - 0.1f;
    out.source.y += random() * 0.2f - 0.1f;
    out.source.z += random() * 0.02f - 0.01f;

    glm::vec3 direction(std::cos(facing) * std::cos(out.pitch), std::sin(facing) * std::cos(out.pitch),
                        std::sin(out.pitch));
    if (caster.aimOrientation && caster.aimTransform) {
        if (const auto aimed = aimDirection(direction, *caster.aimTransform, facing)) {
            direction = *aimed;
            // 0x0088D9B0 is asin: the packet's pitch follows the turned direction, not the row's aim angle.
            out.pitch = std::asin(direction.z);
        }
    }
    glm::vec3 velocity = direction * (out.speed * kStep);
    const float fall = m.gravity * kGravityScale;
    velocity.z -= fall * 0.5f;
    const int steps = m.maxDuration > kNoDuration
                          ? std::min(static_cast<int>(m.maxDuration * kStepsPerSecond), kMaxSteps)
                          : kMaxSteps;

    // A wall between the caster's middle and the source: the missile lands where it starts.
    if (hit(caster.base, out.source)) {
        out.dest = out.source;
        out.time = 0.0f;
        return out;
    }
    glm::vec3 a = out.source;
    glm::vec3 b = a + velocity;
    int left = steps;
    float flown = 0.0f;
    for (;;) {
        if (const auto t = hit(a, b)) {
            out.dest = a + (b - a) * *t;
            flown = static_cast<float>(steps - left) + *t;
            break;
        }
        if (--left < 1) {
            out.dest = b;
            flown = static_cast<float>(steps);
            break;
        }
        velocity.z -= fall;
        a = b;
        b = a + velocity;
    }
    out.time = flown * kStep;
    return out;
}

namespace {
constexpr float kTiny = 1e-4f;        // kParticleMinScale 0x009E8CD0
constexpr float kLeastSquare = 0.01f; // kOneHundredth 0x009F1968
} // namespace

Ballistic solveBallistic(float pitch, glm::vec3 delta, float gravity) {
    const float c = std::cos(pitch);
    const float s = std::sin(pitch);
    const float h = std::hypot(delta.x, delta.y);
    if (std::abs(c) < kTiny || std::abs(h) < kTiny || std::abs(gravity) < kTiny) {
        return {.kind = Ballistic::Kind::Degenerate};
    }
    // The time t from z(t) = h tan(pitch) - g t^2 / 2 = dz at the horizontal distance.
    const float square = 2.0f * (h * s / c - delta.z) / gravity;
    if (square <= kLeastSquare) {
        return {};
    }
    const float time = std::sqrt(square);
    const float speed = h / time / c;
    return {
        .kind = Ballistic::Kind::Solved,
        .speed = speed,
        .time = time,
        .velocity = glm::vec3(speed * delta.x / h * c, speed / h * c * delta.y, s * speed),
    };
}

float ballisticTime(float pitch, float speed, glm::vec3 delta, float gravity) {
    const float c = std::cos(pitch);
    if (c * speed > kTiny) {
        return std::hypot(delta.x, delta.y) / (c * speed);
    }
    if (speed > kTiny && std::abs(gravity) <= kTiny) {
        return std::abs(delta.z) / speed;
    }
    if (speed <= kTiny && std::abs(gravity) <= kTiny) {
        return -1.0f;
    }
    // dz = v t - g t^2 / 2 with v the vertical speed: the root that is not negative, the smaller if both.
    const float v = std::sin(pitch) * speed;
    const float disc = v * v - 2.0f * delta.z * gravity;
    if (disc < 0.0f) {
        return -1.0f;
    }
    const float root = std::sqrt(disc);
    const float a = (root - v) * (-1.0f / gravity);
    const float b = (-v - root) * (-1.0f / gravity);
    return (a >= 0.0f && (b < 0.0f || a < b)) ? a : b;
}

std::optional<std::uint32_t> missileAttachmentId(std::int32_t index) {
    // 0x00ADAA20: SpellVisual's attachment index -> M2 attachment id.
    constexpr std::array<std::uint32_t, 13> kIds{
        0x14, 0x22, 0x13, 0x15, 0x16, 0x11, 0x17, 0x18, 0x19, 0x0F, 0x10, 0x25, 0x26,
    };
    if (index < 0 || static_cast<std::size_t>(index) >= kIds.size()) {
        return std::nullopt;
    }
    return kIds.at(static_cast<std::size_t>(index));
}

} // namespace ow::app
