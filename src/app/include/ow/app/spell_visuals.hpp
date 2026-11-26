#pragma once

// What a spell looks like (T-0126): the SpellVisualKits of SpellVisual.dbc played on the units the
// session reports casts for. A cast plays its precast kit while it lasts (Fireball: flames in both
// hands, the ReadySpellDirected loop), its cast kit when it goes off (a burst in the hands, the
// SpellCastDirected one-shot), then the missile flies to every unit it hit at the spell's speed and
// the impact kit plays where it lands (a burst on the chest, the victim's CombatWound).
//
// The kit player is the client's FUN_00745230: each effect of a kit is a SpellVisualEffectName model
// hung on one M2 attachment point (docs/re/spell-visuals.md has the table). A kit's SoundId is played
// through the game's SoundSystem when the kit is placed (T-0150). Left out for now: MissileSound,
// camera shakes, the character procs (glows), area kits, missile arcs (SpellMissileMotion) and the
// missile's start at the hand bones - the missile starts at the caster's chest height instead.

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/gtc/quaternion.hpp>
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

// What a spell looks like, as far as the player reads from the DBCs (Spell.dbc, SpellVisual.dbc).
struct SpellVisualData {
    std::uint32_t precastKit = 0, castKit = 0, impactKit = 0;
    std::uint32_t stateKit = 0; // played on a unit while it has the spell's aura (AuraFades)
    std::string missileModel;   // empty: no missile, the impact plays at once
    float speed = 0.0f;         // Spell.dbc's, yards per second (0: the impact plays at once too)
    // The aura visions a unit's aura of the spell needs the player to have before its state kit plays (orig:
    // 0x007FE3E0): RequiredAuraVision n as bit n-1, 0x20 per effect applying aura 17, 0x40 per effect applying aura
    // 19 with misc value 0 or 10. 0: no need.
    std::uint8_t auraVisionMask = 0;
};
// A kit's CharProc 14 as a unit plays it (orig: 0x007265C0 case 14): the model alpha and the fade to it, in ms
// (CharParamTwo * 1000; 0: the default second, below 0: at once). The raw alpha: the unit path ignores one outside
// (0, 1].
struct KitUnitAlpha {
    float alpha = 1.0f;
    std::int32_t fadeMs = 0;
};
// SpellVisualKit.dbc: an animation and the models to hang on attachment points.
struct SpellKitData {
    std::optional<std::uint16_t> animation;
    std::vector<std::pair<std::uint32_t, std::string>> effects; // attachment id, model
    std::string worldEffect;
    // SpellVisualKit +0x3C: a SoundEntries id played by CGUnit_C_PlayKitAnimAndProcs 0x0073B140 after the
    // kit's effects (CALL 0x006F7E40 at 0x0073B4C2), unless flag 0x400 suppresses it. 0: none.
    std::uint32_t soundId = 0;
    // The model's colour and alpha the kit sets (CharProc 1: CharParamZero as a packed 0xRRGGBB; CharProc 14: its
    // alpha, held to 0..1; orig: 0x004E2CE0's loop over the four CharProcs). Not applied by SpellVisuals yet.
    std::optional<glm::vec3> modelColor;
    std::optional<float> modelAlpha;
    std::optional<KitUnitAlpha> unitAlpha; // the last CharProc 14 of the four (each replaces the one before)
};

// The DBC lookups SpellVisuals runs them through: a narrow seam so tests can feed synthetic kits
// (SpellVisuals keeps nothing itself, so a kit pointer given here must stay valid, orderly: the
// concrete DbVisualCatalog keeps stable pointers by caching each row in its map).
class VisualCatalog {
public:
    VisualCatalog() = default;
    virtual ~VisualCatalog() = default;
    VisualCatalog(const VisualCatalog&) = delete;
    VisualCatalog& operator=(const VisualCatalog&) = delete;
    VisualCatalog(VisualCatalog&&) = delete;
    VisualCatalog& operator=(VisualCatalog&&) = delete;
    virtual const SpellVisualData* visualOf(std::uint32_t spellId) = 0; // null: that spell has none
    virtual const SpellKitData* kitOf(std::uint32_t kitId) = 0;         // null: none (or the id is 0)
};

// The pieces of world::World that the spell visuals touch, as an interface so the wait-for-models
// paths can be tested without a GPU. `chestOf` is the unit's centre (world::UnitBounds' middle);
// ready() must call modelReady even for models it asked before (it is the ask that starts the read).
class ModelHost {
public:
    ModelHost() = default;
    virtual ~ModelHost() = default;
    ModelHost(const ModelHost&) = delete;
    ModelHost& operator=(const ModelHost&) = delete;
    ModelHost(ModelHost&&) = delete;
    ModelHost& operator=(ModelHost&&) = delete;
    virtual bool modelReady(const std::string& model) = 0;
    // Standalone instances (missiles, a world effect) and things hung on a unit's attachment point.
    // Both return 0 when the model cannot be placed; removing it is removeUnit.
    virtual std::uint32_t addModel(const std::string& model) = 0;
    virtual std::uint32_t attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model) = 0;
    virtual void removeUnit(std::uint32_t id) = 0;
    // Full rotation (a missile: its facing and pitch).
    virtual void setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation) = 0;
    // ms of the unit's current sequence (0 if unknown).
    [[nodiscard]] virtual std::uint32_t unitAnimationDuration(std::uint32_t id) const = 0;
    [[nodiscard]] virtual std::optional<glm::dvec3> chestOf(std::uint32_t unit) const = 0;
};

// The real catalog: SpellVisual.dbc and friends, cached by id (the cache also holds misses, so a
// row looked up and absent stays absent).
class DbVisualCatalog : public VisualCatalog {
public:
    explicit DbVisualCatalog(const db::Database& db) : m_db(db) {}

    const SpellVisualData* visualOf(std::uint32_t spellId) override;
    const SpellKitData* kitOf(std::uint32_t kitId) override;

private:
    std::string effectModel(std::uint32_t effectNameId) const;

    const db::Database& m_db;
    std::unordered_map<std::uint32_t, std::optional<SpellVisualData>> m_visuals; // by spell id
    std::unordered_map<std::uint32_t, std::optional<SpellKitData>> m_kits;
};

// The real host: forwards to the world::World the game already has.
class WorldModelHost final : public ModelHost {
public:
    explicit WorldModelHost(world::World& world) : m_world(world) {}

    bool modelReady(const std::string& model) override;
    std::uint32_t addModel(const std::string& model) override;
    std::uint32_t attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model) override;
    void removeUnit(std::uint32_t id) override;
    void setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation) override;
    [[nodiscard]] std::uint32_t unitAnimationDuration(std::uint32_t id) const override;
    [[nodiscard]] std::optional<glm::dvec3> chestOf(std::uint32_t unit) const override;

private:
    world::World& m_world;
};

class SpellVisuals {
public:
    explicit SpellVisuals(VisualCatalog& catalog) : m_catalog(catalog) {}

    // The world unit drawing a guid (0 for none): the presenter's, or our own player's.
    using UnitOf = std::function<std::uint32_t(std::uint64_t guid)>;
    // Whether a unit's cast is still running (session.spells().castOf(guid) != null).
    using CastingOf = std::function<bool(std::uint64_t guid)>;
    // Plays a kit's SoundEntries id through the game's sound system (0x006F7E40); unset: stay silent.
    using KitSound = std::function<void(std::uint32_t soundId)>;
    void setKitSound(KitSound play) { m_playKitSound = std::move(play); }

    // Once per frame after the units were placed: starts the kits of this frame's spell events,
    // moves the missiles, and ends what has run its course. `casting` says which casts are still
    // running (the session's castOf()); a precast waits while it does.
    void update(std::span<const client::SpellEvent> events, ModelHost& world, const CastingOf& casting,
                const UnitOf& unitOf, std::uint32_t now);
    // The animation a spell has `guid` play now, and whether it loops; nullopt when none does.
    std::optional<std::pair<std::uint16_t, bool>> animationOf(std::uint64_t guid, std::uint32_t now) const;
    // The world was recreated (a map change): every unit id is gone, nothing to remove.
    void clear();

    std::size_t activeEffects() const { return m_effects.size() + m_missiles.size(); }

private:
    // Log the (possibly null) lookups so each spell or kit is fetched from the catalog once.
    const SpellVisualData* visual(std::uint32_t spellId);
    const SpellKitData* kit(std::uint32_t kitId);

    // Whether every model of `kit` can be placed without waiting (ModelHost::modelReady); asks
    // for the ones that can't.
    static bool ready(const SpellKitData& kit, ModelHost& world);
    // Asks for the models of all of a spell's kits and its missile, so they are read while it casts.
    void warm(const SpellVisualData& visual, ModelHost& world);
    // Starts `kit`'s animation on `guid`, and its models now or, while their files are being read,
    // on the first update() that finds them ready (m_waiting). `held`: a precast's, kept in m_precast.
    void startKit(const SpellKitData& kit, std::uint64_t guid, ModelHost& world, const UnitOf& unitOf,
                  std::uint32_t now, bool held);
    // Hangs `kit`'s models on `guid`; they stay for their animation's length, or (`held`) until the
    // precast that started them ends: endPrecast() takes the returned ids away.
    std::vector<std::uint32_t> playKit(const SpellKitData& kit, std::uint64_t guid, ModelHost& world,
                                       const UnitOf& unitOf, std::uint32_t now, bool held);
    // Sends the spell's missile from the caster's chest at `target`; false when it can't be placed.
    bool launchMissile(const SpellVisualData& visual, std::uint32_t spellId, std::uint64_t caster, std::uint64_t target,
                       ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    void endPrecast(std::uint64_t caster, ModelHost& world);
    // update()'s parts: a cast starting (its precast kit), a cast going off (its cast kit, then a missile or an
    // impact per target), and the kits and missiles that waited for their models.
    void castStarted(const client::SpellEvent& e, ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    void castWent(const client::SpellEvent& e, ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    void placeWaiting(ModelHost& world, const CastingOf& casting, const UnitOf& unitOf, std::uint32_t now);
    void impact(std::uint32_t spellId, std::uint64_t target, ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    // update()'s missiles: each a step nearer its target's chest; one that arrives lands (impact).
    void flyMissiles(ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    // The guid's unit's chest (the missile's start and end point); nullopt when the unit is gone.
    static std::optional<glm::dvec3> chestOf(std::uint64_t guid, ModelHost& world, const UnitOf& unitOf);

    VisualCatalog& m_catalog;
    KitSound m_playKitSound;
    std::unordered_map<std::uint32_t, const SpellVisualData*> m_visuals; // by spell id
    std::unordered_map<std::uint32_t, const SpellKitData*> m_kits;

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
    // Kits and missiles whose models' files are still being read. Kit pointers come from the
    // catalog, whose concrete instances cache every row, so they never move.
    struct Waiting {
        const SpellKitData* kit = nullptr;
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
