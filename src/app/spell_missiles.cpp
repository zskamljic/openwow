// SpellVisuals' missiles: the client's CMissile (Missile_C.cpp). docs/re/spell-visuals.md "Missiles" has the
// addresses and what each step does; the comments here say where ours differs.

#include "ow/app/missile_trajectory.hpp"
#include "ow/app/spell_visuals.hpp"
#include "ow/client/spells.hpp"
#include "ow/core/log.hpp"
#include "ow/net/spell.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace ow::app {

namespace {

using world::UnitPoint;

// orig: 0x00734390: a queue leaves at most this long after its last missile was queued.
constexpr std::uint32_t kReleaseAfterMs = 2000;
// How long a released missile waits for its model's file (read on the world's loader thread) before the spell lands
// without it (ours: the client's models load where they are made).
constexpr std::uint32_t kMaxModelWaitMs = 1000;
// orig: 0x00703410: the missile's sound fades out over 0.15 s (float 0x009F23D4).
constexpr float kSoundFadeSeconds = 0.15f;
// orig: 0x006FF6D0: without the destination attachment a missile flies to 0.75 of the target's height (0x009E9EE4).
constexpr float kHeightFraction = 0.75f;
// orig: 0x007022D0: a missile released late flies faster to land on time, at most twice its speed.
constexpr float kMaxCatchUp = 2.0f;
constexpr float kEpsilon = 1e-6f; // 0x00A32B48
constexpr std::uint16_t kAnimInFlight = 144, kAnimImpact = 191;

// The model events a queue leaves at (0x00732650 -> 0x00715A50), and the bow release.
constexpr std::uint32_t kEventCastLeft = 0x4C534324, kEventCastRight = 0x52534324, kEventCastTorso = 0x54534324;
constexpr std::uint32_t kEventBowRelease = 0x52574224; // "$BWR"
constexpr std::uint32_t kBowAttachment = 0x23, kRifleAttachment = 0x24;
// orig: 0x007022D0: the target's model must have the destination attachment, else these in turn, else none.
constexpr std::array<std::uint32_t, 2> kDestinationFallbacks{0x0F, 0x13};

// orig: 0x0071DCC0: an animation the queue waits through (AnimationData_IsSpellCast's 2, 32, 33, 53, 54, and the
// behaviours 0x6B, 0x2E, 0x31).
bool castAnimation(std::uint32_t behavior) {
    static constexpr std::array<std::uint32_t, 8> kCast{2, 32, 33, 53, 54, 0x6B, 0x2E, 0x31};
    return std::ranges::contains(kCast, behavior);
}
// orig: AnimationData_IsBow 0x0071DA60 / IsRifle 0x0071DAA0 (the animationHoldsTurn lists).
bool bowAnimation(std::uint32_t behavior) { return behavior == 46 || behavior == 105 || behavior == 109; }
bool rifleAnimation(std::uint32_t behavior) { return behavior == 49 || behavior == 106 || behavior == 110; }

// orig: Unit_GetCastEventPoint 0x0071A720: $CSL, $CSR, $CST, else the unit's position (a passenger's seat point,
// 0x007446C0, is not done).
std::optional<glm::dvec3> castEventPoint(std::uint32_t unit, const ModelHost& world) {
    for (const auto id : kCastEvents) {
        if (const auto at = world.unitPoint(unit, {.kind = UnitPoint::Kind::Event, .id = id, .offset = {}})) {
            return at;
        }
    }
    const auto b = world.unitBounds(unit);
    return b ? std::optional(b->position) : std::nullopt;
}

// The attachment id of a SpellVisual attachment field: an index into 0x00ADAA20, or the raw id with flags 0x200.
std::optional<std::uint32_t> attachmentOf(std::int32_t field, std::uint32_t visualFlags) {
    constexpr std::uint32_t kRawAttachments = 0x200;
    if ((visualFlags & kRawAttachments) != 0) {
        return field < 0 ? std::nullopt : std::optional(static_cast<std::uint32_t>(field));
    }
    return missileAttachmentId(field);
}

// orig: Unit_GetMissileCastPoint 0x00720BF0: the visual's missile attachment with its cast offset (y negated); with
// no attachment but an offset, attachment 0x26 with it, or the unit's position plus the offset turned by its facing;
// nullopt (the caller's point) when neither.
std::optional<glm::dvec3> missileCastPoint(std::uint32_t unit, const SpellVisualData& v, const ModelHost& world) {
    const glm::vec3 offset(v.missileCastOffset.x, -v.missileCastOffset.y, v.missileCastOffset.z);
    if (v.missileAttachment != -1) {
        const auto id = attachmentOf(v.missileAttachment, v.flags);
        return id ? world.unitPoint(unit, {.kind = UnitPoint::Kind::Attachment, .id = *id, .offset = offset})
                  : std::nullopt;
    }
    if (offset == glm::vec3(0.0f)) {
        return std::nullopt;
    }
    constexpr std::uint32_t kOffsetAttachment = 0x26; // 0x00ADAA50
    if (const auto at =
            world.unitPoint(unit, {.kind = UnitPoint::Kind::Attachment, .id = kOffsetAttachment, .offset = offset})) {
        return at;
    }
    const auto b = world.unitBounds(unit);
    if (!b) {
        return std::nullopt;
    }
    const glm::mat3 r(glm::normalize(b->axes[0]), glm::normalize(b->axes[1]), glm::normalize(b->axes[2]));
    return b->position + glm::dvec3(r * offset);
}

// A uniform [0, 1) from a 32-bit xorshift (the client's CRandom 0x00B2FA30 is a different generator; only the
// spread matters to the motion scripts).
double nextRandom(std::uint32_t& seed) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return static_cast<double>(seed & 0x7FFFFF) / static_cast<double>(0x800000);
}

// orig: 0x00732650 -> 0x00715A50: where a fired event sends the queue - a hand event's own point, or for $BWR the
// bow's (0x23) or rifle's (0x24) attachment while the unit plays a bow or rifle animation, else the event's point.
std::optional<glm::dvec3> firedReleasePoint(std::uint32_t unit, std::uint32_t event, std::uint32_t behavior,
                                            const ModelHost& world) {
    const auto eventPoint = [&] {
        return world.unitPoint(unit, {.kind = UnitPoint::Kind::Event, .id = event, .offset = {}});
    };
    if (event == kEventCastLeft || event == kEventCastRight || event == kEventCastTorso) {
        return eventPoint();
    }
    if (event != kEventBowRelease) {
        return std::nullopt;
    }
    std::optional<std::uint32_t> attachment;
    if (bowAnimation(behavior)) {
        attachment = kBowAttachment;
    } else if (rifleAnimation(behavior)) {
        attachment = kRifleAttachment;
    }
    if (attachment) {
        if (const auto at =
                world.unitPoint(unit, {.kind = UnitPoint::Kind::Attachment, .id = *attachment, .offset = {}})) {
            return at;
        }
    }
    return eventPoint();
}

// orig: 0x00734390: where a caster's queue leaves this frame, nullopt while it waits.
std::optional<glm::dvec3> queueReleasePoint(std::uint32_t unit, std::uint32_t queuedAt, const ModelHost& world,
                                            std::uint32_t now) {
    const auto behavior = world.unitAnimationBehavior(unit);
    for (const auto& fired : world.firedEvents()) {
        if (fired.unit == unit) {
            if (const auto at = firedReleasePoint(unit, fired.id, behavior, world)) {
                return at;
            }
        }
    }
    if (now - queuedAt >= kReleaseAfterMs || !castAnimation(behavior)) {
        return castEventPoint(unit, world);
    }
    return std::nullopt;
}

// orig: 0x007022D0: the target's model must have the destination attachment, else 0x0F, else 0x13, else none.
std::optional<std::uint32_t> destinationAttachment(std::uint32_t target, std::uint32_t wanted, const ModelHost& world) {
    const auto has = [&](std::uint32_t id) {
        return world.unitPoint(target, {.kind = UnitPoint::Kind::Attachment, .id = id, .offset = {}}).has_value();
    };
    if (has(wanted)) {
        return wanted;
    }
    const auto* const it = std::ranges::find_if(kDestinationFallbacks, has);
    return it != kDestinationFallbacks.end() ? std::optional(*it) : std::nullopt;
}

// orig: 0x007022D0: the speed for the flight left after `elapsedMs` on the caster: (distance / speed) - elapsed
// seconds left, at most twice the speed.
float catchUpSpeed(float speed, double distance, std::uint32_t elapsedMs) {
    const double left = distance / speed - elapsedMs / 1000.0;
    const auto most = speed * kMaxCatchUp;
    return left > 0.0 ? std::min(static_cast<float>(distance / left), most) : most;
}

glm::quat facingOf(const glm::dvec3& direction) {
    const double flat = std::hypot(direction.x, direction.y);
    const auto facing = static_cast<float>(std::atan2(direction.y, direction.x));
    const auto pitch = static_cast<float>(std::atan2(direction.z, flat));
    return glm::angleAxis(facing, glm::vec3(0.0f, 0.0f, 1.0f)) * glm::angleAxis(-pitch, glm::vec3(0.0f, 1.0f, 0.0f));
}

} // namespace

void SpellVisuals::queueMissiles(const SpellVisualData& v, const client::SpellEvent& e, std::uint64_t target,
                                 std::optional<glm::dvec3> destination, std::uint32_t now) {
    // orig: 0x00733E20: one CMissile per copy of the motion (0x00702B60), each knowing its index and the count.
    for (std::uint32_t i = 0; i < v.missileCount; ++i) {
        Missile m;
        m.visual = &v;
        m.spellId = e.spellId;
        m.caster = e.caster;
        m.target = target;
        m.speed = m.baseSpeed = v.speed;
        m.scale = v.missileScale > 0.0f ? v.missileScale : 1.0f;
        m.index = i;
        m.count = v.missileCount;
        m.queuedAt = now;
        m.motion = v.motionId != 0 && !v.motionScript.empty();
        m.followGround = (v.followGroundFlags & 1) != 0;
        m.destAttachment = attachmentOf(v.missileDestinationAttachment, v.flags);
        m.impactOffset = glm::vec3(v.missileImpactOffset.x, -v.missileImpactOffset.y, v.missileImpactOffset.z);
        // cast_flag::AdjustMissile (0x00733E20: flags 0x10800, pitch +0x118, arrival +0x134 = queued + delay).
        // (0x008022D0 for a point takes an arc only with the go's trajectory speed, which AzerothCore never sends.)
        if ((e.castFlags & net::cast_flag::AdjustMissile) != 0 && !destination) {
            m.trajectory = true;
            m.pitch = e.missileElevation;
            m.arrivalAt = now + e.missileDelay;
        }
        if (destination) {
            m.dest = *destination;
            m.hits = e.hits;
            // orig: 0x008022D0 launches a missile aimed at a point at once.
            m.releasedAt = now;
        }
        m_queued.push_back(m);
    }
}

// orig: 0x00734390 per caster with a queue: where it leaves this frame (nullopt: the caster is gone and its queue
// with it); a caster whose queue waits is not in the map.
std::unordered_map<std::uint64_t, std::optional<glm::dvec3>>
SpellVisuals::releasePoints(const ModelHost& world, const UnitOf& unitOf, std::uint32_t now) const {
    std::unordered_map<std::uint64_t, std::uint32_t> lastQueued; // the caster's +0x9E8
    for (const auto& m : m_queued) {
        auto& t = lastQueued[m.caster];
        t = std::max(t, m.queuedAt);
    }
    std::unordered_map<std::uint64_t, std::optional<glm::dvec3>> release;
    for (const auto& [caster, queuedAt] : lastQueued) {
        const auto unit = unitOf(caster);
        if (unit == 0) {
            release[caster] = std::nullopt;
            continue;
        }
        // The cast kit's animation reaches the model on the frame after the go (ObjectPresenter sets it); the client
        // sets it before it queues. So a queue is looked at from the next frame on.
        if (queuedAt == now) {
            continue;
        }
        if (const auto at = queueReleasePoint(unit, queuedAt, world, now)) {
            release[caster] = at;
        }
    }
    return release;
}

void SpellVisuals::releaseMissiles(ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    if (m_queued.empty()) {
        return;
    }
    const auto release = releasePoints(world, unitOf, now);
    std::erase_if(m_queued, [&](Missile& m) {
        if (!m.releasedAt) {
            const auto it = release.find(m.caster);
            if (it != release.end() && !it->second) {
                return true;
            }
            // SpellVisual flags 4 (0x00733E20's end): it leaves at once, from the cast event point.
            if (it == release.end() && (m.visual->flags & 4) == 0) {
                return false;
            }
            if (it != release.end()) {
                m.releasePoint = it->second;
            } else if (const auto unit = unitOf(m.caster); unit != 0) {
                m.releasePoint = castEventPoint(unit, world);
            }
            m.releasedAt = now;
        }
        if (!world.modelReady(m.visual->missileModel) && now - *m.releasedAt <= kMaxModelWaitMs) {
            return false;
        }
        if (!sendOff(m, world, unitOf, now) && m.target != 0) {
            impact(m.spellId, m.target, m.caster, world, unitOf, now);
        }
        return true;
    });
}

// orig: 0x0072DF00: a released missile leaves from its caster's missile cast point, else where it was released;
// false (the spell lands at once) when its model did not arrive in time or it cannot be placed.
bool SpellVisuals::sendOff(Missile& m, ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    if (!world.modelReady(m.visual->missileModel)) {
        return false;
    }
    const auto caster = unitOf(m.caster);
    auto from = m.releasePoint;
    if (caster != 0) {
        if (const auto cast = missileCastPoint(caster, *m.visual, world)) {
            from = cast;
        } else if (!from) {
            from = castEventPoint(caster, world);
        }
    }
    if (!from || !launch(m, *from, world, unitOf, now)) {
        return false;
    }
    m_missiles.push_back(m);
    return true;
}

bool SpellVisuals::launch(Missile& m, const glm::dvec3& from, ModelHost& world, const UnitOf& unitOf,
                          std::uint32_t now) {
    m.unit = world.addModel(m.visual->missileModel);
    if (m.unit == 0) {
        return false;
    }
    m.start = m.position = m.lastDrawn = from;
    if (const auto target = m.target != 0 ? unitOf(m.target) : 0u; target != 0 && m.destAttachment) {
        m.destAttachment = destinationAttachment(target, *m.destAttachment, world);
    }
    aimAt(m, world, unitOf, now);
    m.launchedAt = m.last = now;
    m.startDistance = glm::length(m.dest - m.start);
    if (m.trajectory) {
        aimTrajectory(m, now);
    }
    for (auto& r : m.rand) {
        r = nextRandom(m_randomSeed);
    }
    // The speed re-solved for the time already spent on the caster: (distance / speed) - elapsed seconds left, at
    // most twice the speed. SpellVisual flags 0x80 measures from the missile, otherwise from the caster.
    if (m.speed > 0.0f) {
        const auto caster = unitOf(m.caster);
        const auto b = (m.visual->flags & 0x80) == 0 && caster != 0 ? world.unitBounds(caster) : std::nullopt;
        m.speed = catchUpSpeed(m.speed, b ? glm::length(m.dest - b->position) : m.startDistance, now - m.queuedAt);
    }
    // The InFlight animation (the client fits its rate to the flight when the sequence does not loop; ours plays
    // it at its own rate).
    world.setUnitAnimation(m.unit, kAnimInFlight, true);
    // MissileTargetingKit: on the target (kit kind 2). Aimed at a point the client plays it there (kind 7), which
    // ours does not: kits are only placed on units.
    if (m.target != 0) {
        if (const auto* k = kit(m.visual->missileTargetingKit)) {
            startKit(*k, m.target, world, unitOf, now, false, m.spellId);
        }
    }
    if (m.visual->missileSound != 0 && m_playKitSound) {
        m.voice = m_playKitSound(m.visual->missileSound);
    }
    placeMissile(m, m.dest, world, now);
    log::debug("spell visuals: missile {} ({}/{}) leaves {:.2f} {:.2f} {:.2f} for {:.2f} {:.2f} {:.2f} at {:.1f} y/s, "
               "{} ms after its go",
               m.spellId, m.index + 1, m.count, m.start.x, m.start.y, m.start.z, m.dest.x, m.dest.y, m.dest.z, m.speed,
               now - m.queuedAt);
    return true;
}

// orig: 0x006FF6D0's point: the target's destination attachment with the impact offset, else its position plus the
// offset with z raised by 0.75 of its height, through its matrix.
std::optional<glm::dvec3> SpellVisuals::destinationOf(const Missile& m, const ModelHost& world, const UnitOf& unitOf) {
    if (m.target == 0) {
        return m.dest;
    }
    const auto unit = unitOf(m.target);
    if (unit == 0) {
        return std::nullopt;
    }
    if (m.destAttachment) {
        if (const auto at = world.unitPoint(
                unit, {.kind = UnitPoint::Kind::Attachment, .id = *m.destAttachment, .offset = m.impactOffset})) {
            return at;
        }
    }
    const auto b = world.unitBounds(unit);
    if (!b) {
        return std::nullopt;
    }
    // The client's height is the unit's (+0xAC times its scale +0x98); ours the model box's.
    const float height = (b->max.z - b->min.z) * glm::length(b->axes[2]);
    const glm::mat3 r(glm::normalize(b->axes[0]), glm::normalize(b->axes[1]), glm::normalize(b->axes[2]));
    return b->position + glm::dvec3(r * (m.impactOffset + glm::vec3(0.0f, 0.0f, height * kHeightFraction)));
}

namespace {

// orig: 0x006FF6D0's lead: the point where a missile at `from` flying at `speed` meets a target moving at `velocity`
// (held to the missile's speed, then halved - the client leads by half the target's motion): the smallest positive
// root of |d + v t| = s t below FLT_MAX, else the point itself.
glm::dvec3 leadPoint(const glm::dvec3& point, const glm::dvec3& from, glm::vec3 velocity, float speed) {
    const glm::vec3 d(point - from);
    if (glm::dot(velocity, velocity) > speed * speed) {
        velocity = glm::normalize(velocity) * speed;
    }
    velocity *= 0.5f;
    const float a = glm::dot(velocity, velocity) - speed * speed;
    const float b = 2.0f * glm::dot(velocity, d);
    const float disc = b * b - glm::dot(d, d) * a * 4.0f;
    constexpr float kLeastSquare = 1e-5f; // 0x009EA558
    if (disc < 0.0f || a * a < kLeastSquare) {
        return point;
    }
    const float root = std::sqrt(disc);
    const float t1 = (-b - root) * (0.5f / a);
    const float t2 = (root - b) * (0.5f / a);
    float t = std::numeric_limits<float>::max(); // 0x009EA8FC
    if (t1 > 0.0f && t1 < t) {
        t = t1;
    }
    if (t2 > 0.0f && t2 < t) {
        t = t2;
    }
    return t == std::numeric_limits<float>::max() ? point : point + glm::dvec3(velocity * t);
}

} // namespace

// orig: 0x006FF6D0: where the missile flies now. A target that is gone leaves it flying to where it last aimed
// (0x006FF320's stored +0x44). FollowGroundFlags 1+8 put the point's z at the target's plus the follow height; a
// unit target is led by its motion (ours: its velocity from its drawn positions frame to frame; the client reads its
// movement direction and speed).
void SpellVisuals::aimAt(Missile& m, const ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    auto point = destinationOf(m, world, unitOf);
    if (!point) {
        return;
    }
    if (m.target == 0) {
        m.dest = *point;
        return;
    }
    const auto unit = unitOf(m.target);
    const auto b = world.unitBounds(unit);
    if (b && (m.visual->followGroundFlags & 9) == 9) {
        point->z = b->position.z + m.visual->followGroundHeight;
    }
    glm::vec3 velocity(0.0f);
    if (b) {
        if (m.targetSeenAt && now > *m.targetSeenAt) {
            velocity = glm::vec3((b->position - m.targetSeen) / ((now - *m.targetSeenAt) / 1000.0));
        }
        m.targetSeen = b->position;
        m.targetSeenAt = now;
    }
    m.dest = m.speed > 0.0f ? leadPoint(*point, m.position, velocity, m.speed) : *point;
}

// orig: 0x00700880: a trajectory missile's arc. The pitch is held to +-pi/2 by reflecting past it; the ballistic
// solve (0x0076C070) under the spell's SpellMissile gravity gives the velocity and flight time; with no solution the
// pitch is nudged by 0.01 towards the side gravity pulls and solved once more; a degenerate shot flies straight with
// the time 0x0076BF80 gives at the packet's speed (none from AzerothCore: 0) or the row's default speeds. Its flight
// is then scaled to land at the arrival time (rate = time / time left, held to 0..2); with no arc at all it flies
// the straight line at the speed that lands then.
void SpellVisuals::aimTrajectory(Missile& m, std::uint32_t now) {
    constexpr float kHalfPi = std::numbers::pi_v<float> / 2.0f;
    const auto reflect = [&](float p) {
        if (p > kHalfPi) {
            return p - 2.0f * (p - kHalfPi);
        }
        return p < -kHalfPi ? p + 2.0f * (-kHalfPi - p) : p;
    };
    const glm::vec3 delta(m.dest - m.start);
    const auto& v = *m.visual;
    float pitch = reflect(m.pitch);
    m.gravity = v.missileGravity;
    auto shot = solveBallistic(pitch, delta, v.missileGravity);
    if (shot.kind == Ballistic::Kind::None) {
        constexpr float kNudge = 0.01f;
        pitch = reflect((v.missileGravity > 0.0f ? kNudge : -kNudge) + m.pitch);
        shot = solveBallistic(pitch, delta, v.missileGravity);
    }
    float time = shot.time;
    glm::vec3 velocity = shot.velocity;
    if (shot.kind == Ballistic::Kind::None || (shot.kind == Ballistic::Kind::Degenerate && !v.hasMissileRow)) {
        m.trajectory = false;
    } else if (shot.kind == Ballistic::Kind::Degenerate) {
        constexpr float kTiny = 1e-4f;
        constexpr float kPacketSpeed = 0.0f; // the go's trajectory speed: AzerothCore sends none
        time = ballisticTime(pitch, kPacketSpeed, delta, v.missileGravity);
        for (const float speed : {v.missileSpeedMin, v.missileSpeedMax}) {
            if (time >= kTiny) {
                break;
            }
            time = ballisticTime(pitch, speed, delta, v.missileGravity);
        }
        m.trajectory = time >= kTiny;
        velocity = m.trajectory ? delta / time : glm::vec3(0.0f);
    }
    const double left = std::max(static_cast<double>(static_cast<std::int32_t>(m.arrivalAt - now)) / 1000.0, 1e-4);
    if (!m.trajectory) {
        m.speed = m.baseSpeed = static_cast<float>(glm::length(delta) / left);
        return;
    }
    m.velocity = velocity;
    m.rate = std::clamp(time / left, 0.0, 2.0);
}

// orig: 0x007015D0's arc (flags 0x10000): at f = (time since launch) * rate along the shot, start + velocity * f, z
// down by g f^2 / 2; false once the arrival time has come.
bool SpellVisuals::flyArc(Missile& m, std::uint32_t now) {
    if (static_cast<std::int32_t>(now - m.arrivalAt) >= 0) {
        return false;
    }
    const double total = static_cast<std::int32_t>(m.arrivalAt - m.launchedAt) / 1000.0;
    const double left = static_cast<std::int32_t>(m.arrivalAt - now) / 1000.0;
    const double f = (total - left) * m.rate;
    m.position = m.start + m.velocity * f;
    m.position.z -= m.gravity * f * f * 0.5;
    if (m.motion && total > 0.0) {
        m.progress = m.flatProgress = 1.0 - left / total;
    }
    return true;
}

// orig: 0x006FFFC0. The step (held to 0..50 yards) goes along the flight's horizontal direction (straight on when it
// is within 0.999 of vertical: +x, as the client's (1, 0, 0)); each world hit on the way puts the missile there and
// FollowGroundHeight higher, and the rest of the step goes on from there, up to four tries or a hit past 0.999 of the
// way. With no hit at all it sinks towards the ground below (FollowGroundHeight + 20 yards down) by DropSpeed per
// yard stepped, never below FollowGroundHeight over it. Past Approach of the flat progress it blends towards the
// destination by ((progress - approach) / (1 - approach))^2 (FollowGroundFlags & 4: towards a point two steps ahead).
void SpellVisuals::followGround(Missile& m, const glm::dvec3& dir, double step, ModelHost& world) {
    constexpr double kMaxStep = 50.0;         // 0x009F22EC
    constexpr double kNearlyVertical = 0.999; // 0x00A32F70
    constexpr double kAhead = 2.0;            // g_defaultStepHeight 0x00A4040C
    constexpr double kDropReach = 20.0;       // 0x009F281C
    constexpr int kTries = 4;
    const auto& v = *m.visual;
    step = std::clamp(step, 0.0, kMaxStep);
    const glm::dvec3 ahead = m.position + dir * step * kAhead;
    glm::dvec3 flat(1.0, 0.0, 0.0);
    if (std::abs(dir.z) <= kNearlyVertical) {
        flat = glm::normalize(glm::dvec3(dir.x, dir.y, 0.0));
    }
    double rest = step;
    int tries = kTries;
    glm::dvec3 end = m.position + flat * rest;
    while (true) {
        end = m.position + flat * rest;
        const auto hit = world.segmentHit(m.position, end);
        if (!hit) {
            break;
        }
        m.position += flat * rest * static_cast<double>(hit->fraction);
        rest *= 1.0 - hit->fraction;
        m.position.z += v.followGroundHeight;
        if (hit->fraction > kNearlyVertical || --tries < 1) {
            break;
        }
    }
    m.position = end;
    if (tries == kTries) {
        const glm::dvec3 below(end.x, end.y, end.z - (v.followGroundHeight + kDropReach));
        if (const auto ground = world.segmentHit(end, below)) {
            const double floor = v.followGroundHeight + ground->point.z;
            const double sunk = m.position.z - (m.position.z - floor) * v.followGroundDropSpeed * step;
            m.position.z = std::max(floor, sunk);
        }
    }
    if (v.followGroundApproach < m.flatProgress) {
        double w = (m.flatProgress - v.followGroundApproach) / (1.0 - v.followGroundApproach);
        w *= w;
        const glm::dvec3 towards = (v.followGroundFlags & 4) == 0 ? m.dest : ahead;
        m.position = m.position * (1.0 - w) + towards * w;
    }
}

void SpellVisuals::flyMissiles(ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    std::erase_if(m_missiles, [&](Missile& m) {
        const double dt = (now - m.last) / 1000.0;
        m.last = now;
        // A target that is gone leaves the missile flying to where it last was (0x006FF320's stored +0x44).
        aimAt(m, world, unitOf, now);
        if (m.trajectory) {
            if (!flyArc(m, now)) {
                land(m, world, unitOf, now);
                return true;
            }
            placeMissile(m, m.dest, world, now);
            return false;
        }
        const double step = dt * m.speed;
        const glm::dvec3 way = m.dest - m.position;
        const double left = glm::length(way);
        if (left <= step) {
            land(m, world, unitOf, now);
            return true;
        }
        if (m.followGround) {
            followGround(m, way / left, step, world);
        } else {
            m.position += way / left * step;
        }
        if (m.motion || m.followGround) {
            // orig: 0x006FFED0: the progress along the whole flight and along the ground, never decreasing.
            const double whole = glm::length(m.dest - m.start);
            m.progress = std::max(m.progress, whole > kEpsilon ? 1.0 - (left - step) / whole : 1.0);
            const glm::dvec2 flatWhole(m.dest - m.start);
            const glm::dvec2 flatLeft(m.dest - m.position);
            const double total = glm::length(flatWhole);
            m.flatProgress = std::max(m.flatProgress, total > kEpsilon ? 1.0 - glm::length(flatLeft) / total : 1.0);
        }
        placeMissile(m, m.dest, world, now);
        return false;
    });
}

// orig: 0x00700350: the missile's motion script for this frame; nullopt without one, or when it fails.
std::optional<MotionOutputs> SpellVisuals::runMotion(const Missile& m, const glm::dvec3& destination,
                                                     std::uint32_t now) {
    if (!m.motion || m_motionFailed) {
        return std::nullopt;
    }
    if (!m_motion) {
        auto motion = MissileMotion::create();
        if (!motion) {
            log::warn("spell visuals: no missile motion VM: {}", motion.error());
            m_motionFailed = true;
            return std::nullopt;
        }
        m_motion.emplace(std::move(*motion));
    }
    const MotionInputs in{
        .progress = m.progress,
        .time = (now - m.launchedAt) / 1000.0,
        .missileIndex = static_cast<double>(m.index),
        .missileCount = static_cast<double>(m.count),
        .distanceToFirePos = glm::length(m.start - m.position),
        .distanceToImpactPos = glm::length(destination - m.position),
        .startDistance = m.startDistance,
        .totalDistance = glm::length(destination - m.start),
        .rand1 = m.rand[0],
        .rand2 = m.rand[1],
        .rand3 = m.rand[2],
        .spellId = static_cast<double>(m.spellId),
    };
    return m_motion->run(m.visual->motionId, m.visual->motionScript, in);
}

namespace {

// orig: 0x00700350's speed results.
float motionSpeed(const MotionOutputs& out, float speed, float baseSpeed) {
    if (out.speedAbs > 0.0) {
        speed = static_cast<float>(out.speedAbs);
    }
    if (out.speedScalar > 0.0) {
        speed = static_cast<float>(out.speedScalar) * baseSpeed;
    }
    if (out.speedOffset != 0.0) {
        constexpr float kMinSpeed = 0.01f;
        speed = std::max(kMinSpeed, static_cast<float>(out.speedOffset) + baseSpeed);
    }
    return speed;
}

// orig: 0x00700550: the offsets, on the horizontal line from the launch point to the destination.
glm::dvec3 motionOffset(const MotionOutputs& out, const glm::dvec3& start, const glm::dvec3& destination) {
    glm::dvec2 dir(destination - start);
    const double flat = glm::length(dir);
    dir = flat > kEpsilon ? dir / flat : glm::dvec2(0.0);
    const glm::dvec3 right(-dir.y, dir.x, 0.0);
    const glm::dvec3 front(dir.x, dir.y, 0.0);
    glm::dvec3 offset = right * out.transRight + front * out.transFront + glm::dvec3(0.0, 0.0, out.transUp);
    if (out.transMag != 0.0) {
        const double a = out.transAngle * std::numbers::pi / 180.0;
        offset += right * (out.transMag * std::sin(a)) + glm::dvec3(0.0, 0.0, out.transMag * std::cos(a));
    }
    return offset;
}

// orig: 0x006FEB20: the model's own yaw (z), pitch (y) and roll (x), in degrees, after its facing.
glm::quat motionTurn(const MotionOutputs& out) {
    const auto rad = [](double d) { return static_cast<float>(d * std::numbers::pi / 180.0); };
    return glm::angleAxis(rad(out.modelYaw), glm::vec3(0.0f, 0.0f, 1.0f)) *
           glm::angleAxis(rad(out.modelPitch), glm::vec3(0.0f, 1.0f, 0.0f)) *
           glm::angleAxis(rad(out.modelRoll), glm::vec3(1.0f, 0.0f, 0.0f));
}

} // namespace

void SpellVisuals::placeMissile(Missile& m, const glm::dvec3& destination, ModelHost& world, std::uint32_t now) {
    const auto out = runMotion(m, destination, now);
    glm::dvec3 at = m.position;
    if (out) {
        m.speed = motionSpeed(*out, m.speed, m.baseSpeed);
        at += motionOffset(*out, m.start, destination);
    }
    // orig: 0x00701230: the model faces where it goes; with flags 0x800 (a motion, follow ground or an arc) the way it
    // was drawn since the last frame, else along its line.
    glm::dvec3 facing = destination - m.position;
    if (const auto moved = at - m.lastDrawn;
        (m.motion || m.followGround || m.trajectory) && glm::length(moved) > kEpsilon) {
        facing = moved;
    }
    glm::quat rotation = glm::length(facing) > kEpsilon ? facingOf(facing) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    float scale = m.scale;
    if (out) {
        rotation = rotation * motionTurn(*out);
        constexpr double kMinScale = 0.01; // 0x006FEB20: a scale result > 0 scales the model, at least this
        if (out->scale > 0.0) {
            scale *= static_cast<float>(std::max(out->scale, kMinScale));
        }
    }
    world.setUnitTransform(m.unit, at, rotation, scale);
    m.lastDrawn = at;
}

// orig: 0x00703410 (the sound fades, then the impact) and 0x00700700 (the model plays Impact and is hung on the
// target's destination attachment). Ours removes the flying instance and hangs a copy there for its animation's
// length.
void SpellVisuals::land(Missile& m, ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    if (m.voice != 0 && m_stopSound) {
        m_stopSound(m.voice, kSoundFadeSeconds);
    }
    world.removeUnit(m.unit);
    const auto target = m.target != 0 ? unitOf(m.target) : 0u;
    if (target != 0 && m.destAttachment) {
        if (const auto stuck = world.attachModel(target, *m.destAttachment, m.visual->missileModel); stuck != 0) {
            world.setUnitAnimation(stuck, kAnimImpact, false);
            constexpr std::uint32_t kMinMs = 500;
            constexpr std::uint32_t kMaxMs = 3000;
            m_effects.push_back(
                {.unit = stuck, .until = now + std::clamp(world.unitAnimationDuration(stuck), kMinMs, kMaxMs)});
        }
    }
    if (m.target != 0) {
        impact(m.spellId, m.target, m.caster, world, unitOf, now);
        return;
    }
    // orig: 0x00700E20: a missile aimed at a point plays ImpactAreaKit there and the impacts of the units it hit.
    playAreaKit(m.visual->impactAreaKit, m.dest, world, now);
    for (const auto hit : m.hits) {
        impact(m.spellId, hit, m.caster, world, unitOf, now);
    }
}

} // namespace ow::app
