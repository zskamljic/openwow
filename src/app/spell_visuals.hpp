#pragma once

// What a spell looks like (T-0126): the SpellVisualKits of SpellVisual.dbc played on the units the
// session reports casts for. A cast plays its precast kit while it lasts (Fireball: flames in both
// hands, the ReadySpellDirected loop), its cast kit when it goes off (a burst in the hands, the
// SpellCastDirected one-shot), then the missile flies to every unit it hit at the spell's speed and
// the impact kit plays where it lands (a burst on the chest, the victim's CombatWound).
//
// The kit player is the client's FUN_00745230: each effect of a kit is a SpellVisualEffectName model
// hung on one M2 attachment point (docs/re/spell-visuals.md has the table). Left out for now: sounds,
// camera shakes, the character procs (glows), area kits, missile arcs (SpellMissileMotion) and the
// missile's start at the hand bones - the missile starts at the caster's chest height instead.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

namespace ow::client {
class Session;
struct SpellEvent;
} // namespace ow::client
namespace ow::db {
class Database;
}
namespace ow::world {
class World;
}

namespace ow::app {

class SpellVisuals {
public:
    explicit SpellVisuals(const db::Database& db) : m_db(db) {}

    // The world unit drawing a guid (0 for none): the presenter's, or our own player's.
    using UnitOf = std::function<std::uint32_t(std::uint64_t guid)>;

    // Once per frame after the units were placed: starts the kits of this frame's spell events,
    // moves the missiles, and ends what has run its course.
    void update(const client::Session& session, world::World& world, const UnitOf& unitOf, std::uint32_t now);
    // The animation a spell has `guid` play now, and whether it loops; nullopt when none does.
    std::optional<std::pair<std::uint16_t, bool>> animationOf(std::uint64_t guid, std::uint32_t now) const;
    // The world was recreated (a map change): every unit id is gone, nothing to remove.
    void clear();

    std::size_t activeEffects() const { return m_effects.size() + m_missiles.size(); }

private:
    // SpellVisual.dbc, as far as it is used here.
    struct Visual {
        std::uint32_t precastKit = 0, castKit = 0, impactKit = 0;
        std::string missileModel; // empty: no missile, the impact plays at once
        float speed = 0.0f;       // Spell.dbc's, yards per second (0: the impact plays at once too)
    };
    // SpellVisualKit.dbc: an animation and the models to hang on attachment points.
    struct Kit {
        std::optional<std::uint16_t> animation;
        std::vector<std::pair<std::uint32_t, std::string>> effects; // attachment id, model
        std::string worldEffect;
    };
    const Visual* visual(std::uint32_t spellId);
    const Kit* kit(std::uint32_t kitId);
    std::string effectModel(std::uint32_t effectNameId) const;

    // Whether every model of `kit` can be placed without waiting on the archives (World::modelReady);
    // asks for the ones that can't.
    bool ready(const Kit& kit, world::World& world);
    // Asks for the models of all of a spell's kits and its missile, so they are read while it casts.
    void warm(const Visual& visual, world::World& world);
    // Starts `kit`'s animation on `guid`, and its models now or, while their files are being read,
    // on the first update() that finds them ready (m_waiting). `held`: a precast's, kept in m_precast.
    void startKit(const Kit& kit, std::uint64_t guid, world::World& world, const UnitOf& unitOf, std::uint32_t now,
                  bool held);
    // Hangs `kit`'s models on `guid`; they stay for their animation's length, or (`held`) until the
    // precast that started them ends: endPrecast() takes the returned ids away.
    std::vector<std::uint32_t> playKit(const Kit& kit, std::uint64_t guid, world::World& world, const UnitOf& unitOf,
                                       std::uint32_t now, bool held);
    // Sends the spell's missile from the caster's chest at `target`; false when it can't be placed.
    bool launchMissile(const Visual& visual, std::uint32_t spellId, std::uint64_t caster, std::uint64_t target,
                       world::World& world, const UnitOf& unitOf, std::uint32_t now);
    void endPrecast(std::uint64_t caster, world::World& world);
    void impact(std::uint32_t spellId, std::uint64_t target, world::World& world, const UnitOf& unitOf,
                std::uint32_t now);
    std::optional<glm::dvec3> chest(std::uint64_t guid, const world::World& world, const UnitOf& unitOf) const;

    const db::Database& m_db;
    std::unordered_map<std::uint32_t, std::optional<Visual>> m_visuals; // by spell id
    std::unordered_map<std::uint32_t, std::optional<Kit>> m_kits;

    // Models with an end: the cast and impact kits' effects (the model's own animation length).
    struct Timed {
        std::uint32_t unit = 0, until = 0;
    };
    std::vector<Timed> m_effects;
    // The precast kit's models, per caster, until the cast ends.
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> m_precast;
    // A spell's animation on a unit: the precast loop (until = 0, while it casts) or a one-shot.
    struct Animation {
        std::uint16_t id = 0;
        bool loop = false;
        std::uint32_t until = 0;
    };
    std::unordered_map<std::uint64_t, Animation> m_animations;
    struct Missile {
        std::uint32_t unit = 0, spellId = 0;
        std::uint64_t target = 0;
        glm::dvec3 position{0.0};
        double speed = 0.0; // yards per second
        std::uint32_t last = 0;
    };
    std::vector<Missile> m_missiles;
    // Kits and missiles whose models' files are still being read. Kit pointers point into m_kits,
    // whose nodes never move.
    struct Waiting {
        const Kit* kit = nullptr;
        std::uint64_t guid = 0;
        std::uint32_t since = 0;
        bool held = false;
    };
    std::vector<Waiting> m_waiting;
    struct WaitingMissile {
        std::uint32_t spellId = 0;
        std::uint64_t caster = 0, target = 0;
        std::uint32_t since = 0;
    };
    std::vector<WaitingMissile> m_waitingMissiles;
};

} // namespace ow::app
