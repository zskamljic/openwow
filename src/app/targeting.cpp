#include "ow/app/targeting.hpp"

#include "ow/client/session.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace ow::app {

// --- reaction ----------------------------------------------------------------------------------

namespace {

// A 0-terminated list of up to four Faction ids.
bool lists(const std::array<std::uint32_t, 4>& factions, std::uint32_t faction) {
    for (const auto f : factions) {
        if (f == 0) {
            return false;
        }
        if (f == faction) {
            return true;
        }
    }
    return false;
}

} // namespace

// orig: 0x00715440. Enemies first, then friends from either side; a template that neither names
// the other nor shares a group with it is neutral, or hostile when it is flagged 0x1000.
int factionReaction(const FactionTemplateInfo& a, const FactionTemplateInfo& b) {
    if ((a.enemyGroup & b.factionGroup) != 0 || lists(a.enemies, b.faction)) {
        return kReactionHostile;
    }
    if ((a.friendGroup & b.factionGroup) != 0 || lists(a.friends, b.faction)) {
        return kReactionFriendly;
    }
    if ((b.friendGroup & a.factionGroup) != 0 || lists(b.friends, a.faction)) {
        return kReactionFriendly;
    }
    return (a.flags & 0x1000) != 0 ? kReactionHostile : kReactionNeutral;
}

Factions Factions::load(const db::Database& db) {
    using S = db::schema::FactionTemplate;
    Factions out;
    const auto table = db.table<S>();
    if (!table) {
        return out;
    }
    for (const auto row : table->get()) {
        FactionTemplateInfo info;
        info.faction = row.getUInt32(S::kFaction);
        info.flags = row.getUInt32(S::kFlags);
        info.factionGroup = row.getUInt32(S::kFactionGroup);
        info.friendGroup = row.getUInt32(S::kFriendGroup);
        info.enemyGroup = row.getUInt32(S::kEnemyGroup);
        for (std::size_t i = 0; i < 4; ++i) {
            info.enemies[i] = row.getUInt32(S::kEnemies + i * 4);
            info.friends[i] = row.getUInt32(S::kFriends + i * 4);
        }
        out.add(row.getUInt32(S::kId), info);
    }
    // Faction.dbc's reputation index (row +4) decides whether the player's reaction comes from standings
    // (0x00718B30/0x005D04B0) or from the template test.
    using F = db::schema::Faction;
    const auto factions = db.table<F>();
    if (factions) {
        for (const auto row : factions->get()) {
            const std::int32_t index = row.getInt32(F::kReputationIndex);
            if (index >= 0 && static_cast<std::uint32_t>(index) < net::kFactionCount) {
                out.m_reputationIndex.emplace(row.getUInt32(F::kId), static_cast<std::uint32_t>(index));
            }
        }
    }
    return out;
}

// orig: 0x005D2BC0 walks Faction.dbc from the last row to the first; a row with that index takes each of its four
// (race mask, class mask) pairs in turn, and a pair matches when at least one mask is set and each set mask has our
// bit (bit race - 1, class - 1). Later matches overwrite, so the first row's last match wins.
std::optional<std::int32_t> reputationBase(const db::Database& db, std::uint32_t index, std::uint8_t race,
                                           std::uint8_t cls) {
    using F = db::schema::Faction;
    const auto table = db.table<F>();
    if (!table) {
        return std::nullopt;
    }
    const auto* file = table->get().file();
    std::optional<std::int32_t> base;
    for (std::uint32_t i = file != nullptr ? file->recordCount() : 0; i-- > 0;) {
        const auto row = file->record(i);
        if (row.getInt32(F::kReputationIndex) != static_cast<std::int32_t>(index)) {
            continue;
        }
        base = base.value_or(0);
        constexpr std::uint32_t kPairs = 4;
        for (std::uint32_t pair = 0; pair < kPairs; ++pair) {
            const std::uint32_t raceMask = row.getUInt32(F::kReputationRaceMask + (pair * 4));
            const std::uint32_t classMask = row.getUInt32(F::kReputationClassMask + (pair * 4));
            const bool raceOk = raceMask == 0 || (raceMask & (1U << ((race - 1U) & 31U))) != 0;
            const bool classOk = classMask == 0 || (classMask & (1U << ((cls - 1U) & 31U))) != 0;
            if ((raceMask != 0 || classMask != 0) && raceOk && classOk) {
                base = row.getInt32(F::kReputationBase + (pair * 4));
            }
        }
    }
    return base;
}

int Factions::reaction(std::uint32_t viewer, std::uint32_t other) const {
    const auto a = m_templates.find(viewer);
    const auto b = m_templates.find(other);
    if (a == m_templates.end() || b == m_templates.end()) {
        return kReactionNeutral;
    }
    return factionReaction(a->second, b->second);
}

// orig: 0x007251C0's player branch (and 0x0071F770 with the other unit as the viewer): a forced
// reaction for the other's faction wins, then the template test.
int Factions::reactionFromPlayer(std::uint32_t playerTemplate, std::uint32_t other) const {
    const auto o = m_templates.find(other);
    if (o != m_templates.end()) {
        if (const auto forced = m_forced.find(o->second.faction); forced != m_forced.end()) {
            return static_cast<int>(forced->second);
        }
    }
    return reaction(playerTemplate, other);
}

int Factions::reactionFromPlayer(std::uint32_t playerTemplate, std::uint32_t other,
                                 const client::Session& session) const {
    const auto o = m_templates.find(other);
    if (o != m_templates.end()) {
        if (const auto forced = m_forced.find(o->second.faction); forced != m_forced.end()) {
            return static_cast<int>(forced->second);
        }
        const auto repIndex = m_reputationIndex.find(o->second.faction);
        if (repIndex != m_reputationIndex.end()) {
            // 0x007251C0 returns unfriendly for at war and friendly otherwise, without using the rank;
            // ReactionByTemplate (used when another unit looks at us) is the one that returns the rank.
            const auto& standing = session.loginState().factionStandings.at(repIndex->second);
            return (standing.flags & 0x2) != 0 ? kReactionUnfriendly : kReactionFriendly;
        }
    }
    return reaction(playerTemplate, other);
}

int Factions::reactionToPlayer(std::uint32_t viewerTemplate, std::uint32_t playerTemplate,
                               const client::Session& session) const {
    const auto viewer = m_templates.find(viewerTemplate);
    if (viewer == m_templates.end() || !m_templates.contains(playerTemplate)) {
        return kReactionNeutral;
    }
    if (const auto forced = m_forced.find(viewer->second.faction); forced != m_forced.end()) {
        return static_cast<int>(forced->second);
    }
    const auto repIndex = m_reputationIndex.find(viewer->second.faction);
    if (repIndex != m_reputationIndex.end()) {
        return session.reputationRank(repIndex->second);
    }
    return reaction(viewerTemplate, playerTemplate);
}

void Factions::setForcedReactions(std::span<const net::ForcedReaction> reactions) {
    m_forced.clear();
    for (const auto& r : reactions) {
        m_forced[r.faction] = r.reaction;
    }
}

// --- Tab ---------------------------------------------------------------------------------------

// orig: 0x004F5130. atan2 with the client's own handling of a (nearly) zero x or y: straight
// above or below counts as a quarter turn.
float angleTo(const glm::vec3& from, const glm::vec3& to) {
    constexpr float kEpsilon = 2.3841858e-7f; // 2^-22, 0x009EA27C
    constexpr float kPi = std::numbers::pi_v<float>;
    const float dx = to.x - from.x;
    const float dy = to.y - from.y;
    if (std::abs(dx) < kEpsilon) {
        return dy < 0.0f ? 1.5f * kPi : 0.5f * kPi;
    }
    if (std::abs(dy) >= kEpsilon) {
        return std::atan2(dy, dx);
    }
    return to.x < from.x ? kPi : 0.0f;
}

// orig: 0x00524440. The angle to the unit relative to our facing, wrapped to [0, 2pi): the cone
// is the two ends of that range.
std::optional<TabCandidate> tabCandidate(std::uint64_t guid, const glm::vec3& from, float facing, const glm::vec3& at) {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    const glm::vec3 d = at - from;
    const float distanceSq = glm::dot(d, d);
    const float bearing = angleTo(from, at);
    float relative = std::fmod(bearing - facing + kTwoPi, kTwoPi);
    if (relative < 0.0f) {
        relative += kTwoPi;
    }
    const bool inFront = relative < kTabConeHalfAngle || relative > kTwoPi - kTabConeHalfAngle;
    const float range = inFront ? kTabFrontRange : kTabNearRange;
    if (distanceSq > range * range) {
        return std::nullopt;
    }
    return TabCandidate{.guid = guid, .distanceSq = distanceSq, .inFront = inFront};
}

void sortTabCandidates(std::span<TabCandidate> candidates) {
    std::ranges::sort(candidates, [](const TabCandidate& a, const TabCandidate& b) {
        if (a.inFront != b.inFront) {
            return a.inFront;
        }
        return a.distanceSq < b.distanceSq;
    });
}

void TabTargeting::rebuild(std::uint32_t now, const Collect& collect) {
    m_list = collect();
    sortTabCandidates(m_list);
    m_index = 0;
    m_builtAt = m_list.empty() ? 0 : std::max(now, 1u); // 0 means "no list"
}

// orig: 0x00524FC0. The list is rebuilt when it is missing or stale; otherwise a press moves one
// step from the current target if that is still the listed one (a target picked some other way
// leaves the index where it was). Then the first unit from the index on that is still valid wins.
std::optional<std::uint64_t> TabTargeting::next(bool reverse, std::uint32_t now, std::uint64_t target,
                                                const Collect& collect, const Valid& valid) {
    const bool stale = m_builtAt == 0 || m_lastTab == 0 || now >= m_lastTab + kTabListLifetime || m_list.empty();
    if (stale) {
        rebuild(now, collect);
    } else if (m_index < m_list.size() && m_list[m_index].guid == target) {
        if (!reverse) {
            if (++m_index >= m_list.size()) {
                m_index = 0;
                if (now >= m_builtAt + kTabRebuildAfterWrap) {
                    rebuild(now, collect); // a full turn: look again
                }
            }
        } else {
            m_index = m_index == 0 ? m_list.size() - 1 : m_index - 1;
        }
    }
    if (m_list.empty()) {
        return std::nullopt;
    }
    m_lastTab = std::max(now, 1u);

    for (std::size_t step = 0; step < m_list.size(); ++step) {
        const std::size_t i = (m_index + step) % m_list.size();
        if (valid(m_list[i].guid)) {
            m_index = i;
            return m_list[i].guid;
        }
    }
    m_list.clear(); // nobody left: the next press starts over
    m_builtAt = 0;
    return std::nullopt;
}

// --- screen <-> world --------------------------------------------------------------------------

Ray screenRay(const world::Camera& camera, float x, float y, float width, float height) {
    const glm::mat4 inverse = glm::inverse(camera.viewProjection(width / std::max(height, 1.0f)));
    const float ndcX = x / std::max(width, 1.0f) * 2.0f - 1.0f;
    const float ndcY = y / std::max(height, 1.0f) * 2.0f - 1.0f;
    glm::vec4 nearPoint = inverse * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
    glm::vec4 farPoint = inverse * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
    nearPoint /= nearPoint.w;
    farPoint /= farPoint.w;
    Ray ray;
    ray.origin = camera.position + glm::dvec3(glm::vec3(nearPoint));
    ray.direction = glm::normalize(glm::dvec3(glm::vec3(farPoint) - glm::vec3(nearPoint)));
    return ray;
}

std::optional<glm::vec2> projectToScreen(const world::Camera& camera, const glm::dvec3& point, float width,
                                         float height) {
    const glm::vec4 clip =
        camera.viewProjection(width / std::max(height, 1.0f)) * glm::vec4(glm::vec3(point - camera.position), 1.0f);
    if (clip.w <= camera.nearPlane) {
        return std::nullopt;
    }
    return glm::vec2((clip.x / clip.w * 0.5f + 0.5f) * width, (clip.y / clip.w * 0.5f + 0.5f) * height);
}

// The slab test in the box's own space, carried there by the inverse of its axes (rotation and
// scale). A point at parameter t maps to the point at the same t on the world ray, so the local t
// is the world distance.
std::optional<double> rayBoxDistance(const Ray& ray, const world::UnitBounds& box) {
    const glm::dmat3 toLocal = glm::inverse(glm::dmat3(box.axes));
    const glm::dvec3 origin = toLocal * (ray.origin - box.position);
    const glm::dvec3 direction = toLocal * ray.direction;
    double enter = 0.0;
    double leave = std::numeric_limits<double>::max();
    for (int axis = 0; axis < 3; ++axis) {
        const double lo = box.min[axis];
        const double hi = box.max[axis];
        if (std::abs(direction[axis]) < 1e-12) {
            if (origin[axis] < lo || origin[axis] > hi) {
                return std::nullopt;
            }
            continue;
        }
        double t0 = (lo - origin[axis]) / direction[axis];
        double t1 = (hi - origin[axis]) / direction[axis];
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        enter = std::max(enter, t0);
        leave = std::min(leave, t1);
        if (enter > leave) {
            return std::nullopt;
        }
    }
    return enter;
}

glm::dvec3 boundsTop(const world::UnitBounds& box) {
    const glm::vec3 local((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f, box.max.z);
    return box.position + glm::dvec3(box.axes * local);
}

} // namespace ow::app
