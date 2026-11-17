#include "ow/app/missile_trajectory.hpp"

#include "ow/db/dbc.hpp"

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
    return {
        .id = row.getUInt32(0),
        .flags = row.getUInt32(4),
        .pitchMin = row.getFloat(8),
        .pitchMax = row.getFloat(12),
        .speedMin = row.getFloat(16),
        .speedMax = row.getFloat(20),
        .facingSpreadMin = row.getFloat(24),
        .facingSpreadMax = row.getFloat(28),
        .pitchSpreadMin = row.getFloat(32),
        .pitchSpreadMax = row.getFloat(36),
        .speedSpreadMin = row.getFloat(40),
        .speedSpreadMax = row.getFloat(44),
        .gravity = row.getFloat(48),
        .maxDuration = row.getFloat(52),
        .collisionRadius = row.getFloat(56),
    };
}

// orig: 0x006FCD60 with its last argument 0 (the aim's call: the random spread, no list of points). Not done: an $AIM
// event's orientation turning the direction (a unit with movement flags 0x2200000 clear and model flag 0x8000:
// 0x006F1D20, 0x0057C2E0) and the collision-radius sweep, which only the call with that argument set makes.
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

    const float stepLength = out.speed * kStep;
    glm::vec3 velocity(std::cos(facing) * std::cos(out.pitch) * stepLength,
                       std::sin(facing) * std::cos(out.pitch) * stepLength, std::sin(out.pitch) * stepLength);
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
