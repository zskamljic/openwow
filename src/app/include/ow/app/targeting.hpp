#pragma once

// Targeting for the interim HUD (T-0122): how a unit relates to us (the faction-template part of
// the client's reaction), the client's Tab cycle, and the screen <-> world maths behind clicking a
// unit and drawing its name. The rules and constants are the client's (docs/re/targeting.md);
// what is approximated is said where it is.

#include "ow/net/login_state.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/world.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <flat_map>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace ow::client {
class Session;
}
namespace ow::db {
class Database;
}
namespace ow::object {
class Object;
}

namespace ow::app {

// --- reaction ----------------------------------------------------------------------------------

// The client's reaction levels (Lua's UnitReaction returns these plus one). The faction-template
// test only ever gives kHostile, kNeutral or kFriendly; the others come from reputation.
inline constexpr int kReactionHostile = 1, kReactionUnfriendly = 2, kReactionNeutral = 3, kReactionFriendly = 4;

// One FactionTemplate.dbc row, as the reaction test reads it.
struct FactionTemplateInfo {
    std::uint32_t faction = 0, flags = 0;
    std::uint32_t factionGroup = 0, friendGroup = 0, enemyGroup = 0;
    std::array<std::uint32_t, 4> enemies{}, friends{}; // Faction ids; a 0 ends the list
};

// How `a` reacts to `b`. orig: 0x00715440 (FactionTemplate_Reaction).
int factionReaction(const FactionTemplateInfo& a, const FactionTemplateInfo& b);

class Factions {
public:
    // Empty (everything neutral) when FactionTemplate.dbc is missing.
    static Factions load(const db::Database& db);
    void add(std::uint32_t id, const FactionTemplateInfo& info) { m_templates[id] = info; }
    // The row for template `id`; null when FactionTemplate.dbc has none (orig: the lookup 0x00AD3894..0x00AD38A4).
    [[nodiscard]] const FactionTemplateInfo* find(std::uint32_t id) const {
        const auto it = m_templates.find(id);
        return it != m_templates.end() ? &it->second : nullptr;
    }
    // How a unit with template `viewer` reacts to one with `other` (UNIT_FIELD_FACTIONTEMPLATE).
    // The client asks from the viewer's side: CanAttack (0x00729740) is the player's reaction to
    // the target, so a monster template that names no enemies is still hostile to a player whose
    // template counts monsters among its enemy groups. An unknown template is neutral, as in the
    // client (orig: 0x0071F770). Reputation (at war, the player's standings) and the PvP rules of
    // CGUnit_C's reaction (0x007251C0) are not applied; forced reactions are, through
    // reactionFromPlayer.
    [[nodiscard]] int reaction(std::uint32_t viewer, std::uint32_t other) const;
    // How we, a player with template `playerTemplate`, react to a unit with `other`. The client's own
    // path (0x007251C0, its player branch; also 0x0071F770 when the other unit asks about us) takes a
    // forced reaction for `other`'s **Faction id** first - the table SMSG_SET_FORCED_REACTIONS fills,
    // scanned by 0x005D06A0 - and only then falls back to the template test. That is the reaction the
    // nameplates and CanAttack want.
    [[nodiscard]] int reactionFromPlayer(std::uint32_t playerTemplate, std::uint32_t other) const;
    // The client's actual player branch (0x007251C0): a forced reaction wins, then a faction with a
    // reputation index is unfriendly while at war and friendly otherwise (0x005D04B0), and only a
    // faction without one falls through to the template test.
    [[nodiscard]] int reactionFromPlayer(std::uint32_t playerTemplate, std::uint32_t other,
                                         const client::Session& session) const;
    // CGUnit_C_ReactionByTemplate 0x0071F770: a forced reaction by the viewer's Faction.dbc id wins, then
    // a faction with a reputation index reacts at its rank, else by template. UnitReaction's group branch
    // (0x00725322) calls it with the two units' FactionTemplate ids, so this also answers that path.
    [[nodiscard]] int reactionToPlayer(std::uint32_t viewerTemplate, std::uint32_t playerTemplate,
                                       const client::Session& session) const;
    // The forced reactions, by Faction id (SMSG_SET_FORCED_REACTIONS): the server sends the whole
    // table, so this replaces it. An empty list clears it.
    void setForcedReactions(std::span<const net::ForcedReaction> reactions);
    [[nodiscard]] std::size_t forcedReactionCount() const { return m_forced.size(); }

private:
    std::unordered_map<std::uint32_t, FactionTemplateInfo> m_templates;
    std::flat_map<std::uint32_t, std::uint32_t> m_forced;               // Faction id -> reaction level
    std::unordered_map<std::uint32_t, std::uint32_t> m_reputationIndex; // Faction id -> reputation index
};

// The base reputation of Faction.dbc reputation index `index` for a character of `race` and `cls`
// (Session::setReputationBaseLookup); nullopt when no row has that index. orig: 0x005D2BC0.
[[nodiscard]] std::optional<std::int32_t> reputationBase(const db::Database& db, std::uint32_t index, std::uint8_t race,
                                                         std::uint8_t cls);

// How `unit` reacts to `other` (orig: CGUnit_C::UnitReaction 0x007251C0): from the viewer's side, so
// the local player's standings and forced reactions apply only when it is one of the two. Used by
// CanAttack, which asks IsFriendlyTo/IsHostileTo (0x00514050 / 0x00514080) on either side.
[[nodiscard]] int unitReaction(const Factions& factions, const object::Object& unit, const object::Object& other,
                               const client::Session& session);

// CanAttack for any pair of units (orig: CGUnit_C::CanAttack 0x00729740). The session supplies the
// local player's reaction state and the object manager for controllers; `factions` is the HUD's
// current template/forced-reaction table. Replaces the old "only the player can attack" shortcut.
[[nodiscard]] bool canAttack(const Factions& factions, const object::Object& unit, const object::Object& target,
                             const client::Session& session);

// --- Tab ---------------------------------------------------------------------------------------

struct TabCandidate {
    std::uint64_t guid = 0;
    float distanceSq = 0; // 3D, yards squared
    bool inFront = false; // within the cone ahead of us
};

// Tab's reach (orig: 0x00524440): units within kTabConeHalfAngle of where we face out to
// kTabFrontRange yards, anything else within kTabNearRange yards.
inline constexpr float kTabConeHalfAngle = 0.52359879f; // pi/6, 0x00A02D20
inline constexpr float kTabFrontRange = 41.0f;          // 1681 = 41^2 at 0x009FE7F8
inline constexpr float kTabNearRange = 10.0f;           // 100 at 0x009FE7FC
// The candidate list lives this long after the last Tab (ms), and is rebuilt after a full turn
// once it is this old (orig: 0x00524FC0).
inline constexpr std::uint32_t kTabListLifetime = 3000, kTabRebuildAfterWrap = 1000;

// The direction from `from` to `to` in the horizontal plane, radians (orig: 0x004F5130).
float angleTo(const glm::vec3& from, const glm::vec3& to);
// `at` as seen from `from` facing `facing` (radians, WoW orientation); nullopt when out of reach.
std::optional<TabCandidate> tabCandidate(std::uint64_t guid, const glm::vec3& from, float facing, const glm::vec3& at);
// In-front candidates first, then by distance (orig: the qsort comparator 0x005131D0).
void sortTabCandidates(std::span<TabCandidate> candidates);

// The Tab cycle (orig: 0x00524FC0). Repeated presses walk one sorted list - built on the first
// press and kept while presses come within kTabListLifetime - so Tab visits every unit in reach
// instead of bouncing between the nearest two.
class TabTargeting {
public:
    // The candidates in reach now (unsorted; the filter - attackable, alive - already applied).
    using Collect = std::function<std::vector<TabCandidate>()>;
    // Whether a listed unit can still be targeted (it may have died or left since the list was built).
    using Valid = std::function<bool(std::uint64_t)>;

    // The unit Tab (or Shift-Tab, `reverse`) selects; nullopt leaves the target as it is.
    // `now` is a millisecond clock, `target` the current target (0 = none). `mode` is GameUI_TabFilter's:
    // 1 hostile (Tab's default), 0 any, 2 hostile player, 3 friendly, 4 friendly player, 5 party, 6 group.
    // A mode change rebuilds the list, as the client's g_tabMode check does (0x00524FC0).
    std::optional<std::uint64_t> next(bool reverse, std::uint32_t now, std::uint64_t target, const Collect& collect,
                                      const Valid& valid, int mode = 1);

private:
    void rebuild(std::uint32_t now, int mode, const Collect& collect);

    std::vector<TabCandidate> m_list;
    std::size_t m_index = 0;
    std::uint32_t m_builtAt = 0, m_lastTab = 0; // 0 = never
    int m_mode = 1;
};

// --- screen <-> world --------------------------------------------------------------------------

struct Ray {
    glm::dvec3 origin{0.0};
    glm::dvec3 direction{1.0, 0.0, 0.0}; // unit length
};

// The ray from the camera through pixel (x, y) of a `width` x `height` frame.
Ray screenRay(const world::Camera& camera, float x, float y, float width, float height);
// Where `point` lands on the frame, in pixels; nullopt when it is behind the camera.
std::optional<glm::vec2> projectToScreen(const world::Camera& camera, const glm::dvec3& point, float width,
                                         float height);
// The distance along `ray` at which it enters the box; nullopt if it misses (or the box is behind).
std::optional<double> rayBoxDistance(const Ray& ray, const world::UnitBounds& box);
// The box's top centre in the world: where a name plate hangs.
glm::dvec3 boundsTop(const world::UnitBounds& box);

} // namespace ow::app
