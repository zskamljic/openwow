#pragma once

// What a spell looks like (T-0126): the SpellVisualKits of SpellVisual.dbc played on the units the
// session reports casts for. A cast plays its precast kit while it lasts (Fireball: flames in both
// hands, the ReadySpellDirected loop), its cast kit when it goes off (a burst in the hands, the
// SpellCastDirected one-shot), then the missile flies to every unit it hit at the spell's speed and
// the impact kit plays where it lands (a burst on the chest, the victim's CombatWound).
//
// The kit player is the client's FUN_00745230: each effect of a kit is a SpellVisualEffectName model
// hung on one M2 attachment point (docs/re/spell-visuals.md has the table). A kit's SoundId is played
// through the game's SoundSystem when the kit is placed (T-0150). Missiles are the client's CMissile
// (docs/re/spell-visuals.md "Missiles"): queued on the caster until its cast animation passes a hand
// event, flown to the target's destination attachment, bent by their SpellMissileMotion script.

#include "ow/app/missile_motion.hpp"
#include "ow/world/world.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ow::core {
class CVarRegistry;
} // namespace ow::core
namespace ow::client {
class Session;
struct SpellEvent;
} // namespace ow::client
namespace ow::db {
class Database;
class RecordView;
} // namespace ow::db
namespace ow::world {
class World;
}

namespace ow::app {

// What a spell looks like, as far as the player reads from the DBCs (Spell.dbc, SpellVisual.dbc).
struct SpellVisualData {
    std::uint32_t precastKit = 0, castKit = 0, impactKit = 0;
    // The spell's Attributes (Spell.dbc +0x10): 2 (SPELL_ATTR0_USES_RANGED_SLOT) draws the ranged weapon at the
    // precast (Spell_C_PlayPrecastKit 0x007FA2E0, CGUnit_C_PlayKitAnimAndProcs 0x0073B140); 0x40000
    // (SPELL_ATTR0_DO_NOT_SHEATH) keeps the weapons as they are while its kit's animation plays.
    std::uint32_t spellAttributes = 0;
    // HasMissile (+0x1C) with MissileModel (+0x20) -1 or -2, one of the caster's weapons: 0x007FA2E0 draws the melee
    // weapons at the precast.
    bool weaponMissile = false;
    // An effect applies SPELL_AURA_MOUNTED (78): the kit instance gets flag 0x800000 (0x00745230), so its state kit's
    // animation does not take over the unit's animations (FUN_0071E400).
    bool mountAura = false;
    // +0x38 / +0x3C: the impact kit on the caster / on any other unit, each falling back to impactKit (0x00800D00).
    std::uint32_t casterImpactKit = 0, targetImpactKit = 0;
    // +0x5C / +0x60: a spell aimed at a point plays these there (0x008022D0, 0x00700E20).
    std::uint32_t instantAreaKit = 0, impactAreaKit = 0;
    std::uint32_t stateKit = 0;     // played on a unit while it has the spell's aura (AuraFades)
    std::uint32_t stateDoneKit = 0; // +0x14: once when the aura goes (CGUnit_C_OnAuraRemoved 0x0071E930, kit type 8)
    std::uint32_t channelKit = 0;   // +0x18: held while the unit channels the spell (0x0072BC70)
    std::uint32_t castTimeMs = 0;   // SpellCastTimes' base (CharProc 6 runs over it: 0x007FA450)
    std::string missileModel;       // empty: no missile, the impact plays at once
    float missileScale = 1.0f;      // its SpellVisualEffectName scale (+0x10; 0x00733E20 keeps it in the missile)
    float speed = 0.0f;             // Spell.dbc's, yards per second (0: the impact plays at once too)
    std::uint32_t flags = 0;        // SpellVisual +0x34: 4 the missile leaves at once, 0x200 raw attachment ids
    std::uint32_t missileSound = 0; // +0x2C, a SoundEntries id played while the missile flies
    std::uint32_t missileTargetingKit = 0; // +0x58, played on the target when the missile leaves
    // +0x40 / +0x28: indices into the missile attachment table (missileAttachmentId; raw ids with flags 0x200),
    // -1 for none; and the offsets beside them (+0x68 / +0x74, y negated when used).
    std::int32_t missileAttachment = -1, missileDestinationAttachment = -1;
    glm::vec3 missileCastOffset{0.0f}, missileImpactOffset{0.0f};
    // Follow ground (+0x44..+0x50): height and drop speed in yards (the DBC's thousandths), approach 0..1, flags.
    float followGroundHeight = 0.0f, followGroundDropSpeed = 0.0f, followGroundApproach = 0.0f;
    std::uint32_t followGroundFlags = 0;
    // The spell's SpellMissile row (Spell.dbc +908) for a trajectory missile (orig: 0x00700880): its gravity (without
    // a row 19.29, float 0x00A32F74) and the default speeds it falls back to (SpeedMin, SpeedMax).
    bool hasMissileRow = false;
    float missileGravity = 19.291105f;
    float missileSpeedMin = 0.0f, missileSpeedMax = 0.0f;
    // SpellMissileMotion (+0x54): its id, script and MissileCount (at least 1).
    std::uint32_t motionId = 0, missileCount = 1;
    std::string motionScript;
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
// A CameraShakes.dbc row (orig: 0x00606410 -> 0x00606330; amplitude already x 1/36).
struct CameraShake {
    std::uint32_t type = 0;      // 1: the sine decays by exp(-t * coefficient)
    std::uint32_t direction = 0; // 0 along the camera target's facing, 1 across it, 2 up
    float amplitude = 0.0f, frequency = 0.0f, duration = 0.0f, phase = 0.0f, coefficient = 0.0f;
};

// SpellVisualKit.dbc: an animation and the models to hang on attachment points.
struct SpellKitData {
    std::optional<std::uint16_t> animation;
    std::vector<std::pair<std::uint32_t, std::string>> effects; // attachment id, model
    std::string worldEffect;
    std::string baseEffect;
    // Left/RightWeaponEffect (+0x24 / +0x28) on attachments 2 / 1 (orig: CGUnit_C vtable +0x100, 0x0073A6C0).
    std::vector<std::pair<std::uint32_t, std::string>>
        weaponEffects; // BaseEffect (+0x14) alone: with worldEffect, what a kit at a point places (0x008022D0)
    // SpellVisualKit +0x3C: a SoundEntries id played by CGUnit_C_PlayKitAnimAndProcs 0x0073B140 after the
    // kit's effects (CALL 0x006F7E40 at 0x0073B4C2), unless flag 0x400 suppresses it. 0: none.
    std::uint32_t soundId = 0;
    // +0x40: a SpellEffectCameraShakes id (orig: 0x0073B140 -> SpellKit_PlayShake 0x007FA620), 0 for none.
    std::uint32_t shakeId = 0;
    // +0x94 Flags: 0x100 plays the animation with CGUnit_C_PlayAnimation's flag 0x20, which keeps the weapons as they
    // are (0x0073B140, FUN_00738180).
    std::uint32_t flags = 0;
    // The model's colour and alpha the kit sets (CharProc 1: CharParamZero as a packed 0xRRGGBB; CharProc 14: its
    // alpha, held to 0..1; orig: 0x004E2CE0's loop over the four CharProcs). Not applied by SpellVisuals yet.
    std::optional<glm::vec3> modelColor;
    std::optional<float> modelAlpha;
    std::optional<KitUnitAlpha> unitAlpha; // the last CharProc 14 of the four (each replaces the one before)
    // The four CharProcs as they are (type and CharParamZero..Three; orig: 0x007265C0 reads them in order).
    struct Proc {
        std::uint32_t type = 0;
        std::array<float, 4> param{};
    };
    std::vector<Proc> procs;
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
    // A SpellEffectCameraShakes row's CameraShakes (up to three; orig: 0x007FA620). Empty: none.
    virtual std::span<const CameraShake> shakesOf(std::uint32_t /*effectShakesId*/) { return {}; }
    // The Spell row's {Attributes, AttributesEx2}, also for a spell without a SpellVisual row; nullopt without a row.
    virtual std::optional<std::pair<std::uint32_t, std::uint32_t>> attributesOf(std::uint32_t /*spellId*/) {
        return std::nullopt;
    }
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
    virtual void setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation,
                                  float scale) = 0;
    // ms of the unit's current sequence (0 if unknown).
    [[nodiscard]] virtual std::uint32_t unitAnimationDuration(std::uint32_t id) const = 0;
    [[nodiscard]] virtual std::optional<glm::dvec3> chestOf(std::uint32_t unit) const = 0;
    // The model events the units' animations passed last frame (World::firedUnitEvents).
    [[nodiscard]] virtual std::span<const world::FiredUnitEvent> firedEvents() const = 0;
    // A point on a unit's model: an event, or an attachment with an offset in its frame (World::unitPoint).
    [[nodiscard]] virtual std::optional<glm::dvec3> unitPoint(std::uint32_t unit, const world::UnitPoint& p) const = 0;
    // The unit's placement and model box (World::unitBounds).
    [[nodiscard]] virtual std::optional<world::UnitBounds> unitBounds(std::uint32_t unit) const = 0;
    // The BehaviorID of the animation the unit plays (World::unitAnimationBehavior).
    [[nodiscard]] virtual std::uint32_t unitAnimationBehavior(std::uint32_t unit) const = 0;
    virtual void setUnitAnimation(std::uint32_t id, std::uint16_t animation, bool loop) = 0;
    // World::playUnitUpperAnimation: a one-shot on the unit's upper body, its length in ms; nullopt when it cannot.
    virtual std::optional<std::uint32_t> playUnitUpperAnimation(std::uint32_t id, std::uint16_t animation) = 0;
    // CharProc 11: hold the unit's animation (at `atMs` when given) or let it run again (World::freezeUnitAnimation).
    virtual void freezeUnitAnimation(std::uint32_t id, bool on, std::optional<double> atMs) = 0;
    // The first thing the segment from -> to hits (terrain, map objects, doodads: World_Intersect with flags 0x111):
    // its fraction of the way and the point; nullopt for none.
    struct SegmentHit {
        float fraction = 1.0f;
        glm::dvec3 point{0.0};
    };
    [[nodiscard]] virtual std::optional<SegmentHit> segmentHit(const glm::dvec3& from, const glm::dvec3& to) = 0;
};

// The real catalog: SpellVisual.dbc and friends, cached by id (the cache also holds misses, so a
// row looked up and absent stays absent).
class DbVisualCatalog : public VisualCatalog {
public:
    explicit DbVisualCatalog(const db::Database& db) : m_db(db) {}
    // The violenceLevel CVar (orig: its callback 0x007F39B0 into *0x00D3920C, read by Spell_GetVisualLevel
    // 0x007F3A60): below 2 a spell's SpellVisual[1], when it has one, replaces [0] (Spell_GetVisual 0x007FA290). The
    // client reads *0x00D3920C on every call, so dropping the cached rows is our equivalent of switching at once.
    void setVisualLevel(int level) {
        m_visualLevel = level;
        m_visuals.clear();
        m_kits.clear();
        m_shakes.clear();
    }

    const SpellVisualData* visualOf(std::uint32_t spellId) override;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> attributesOf(std::uint32_t spellId) override;
    const SpellKitData* kitOf(std::uint32_t kitId) override;
    std::span<const CameraShake> shakesOf(std::uint32_t effectShakesId) override;

private:
    std::string effectModel(std::uint32_t effectNameId) const;
    void readMissile(SpellVisualData& v, const db::RecordView& row) const;

    const db::Database& m_db;
    int m_visualLevel = 2;
    std::unordered_map<std::uint32_t, std::optional<SpellVisualData>> m_visuals; // by spell id
    std::unordered_map<std::uint32_t, std::optional<SpellKitData>> m_kits;
    std::unordered_map<std::uint32_t, std::vector<CameraShake>> m_shakes;
};

// Hooks the violenceLevel CVar to the catalog (orig: its callback 0x007F39B0): the current value now, then every
// change, as String_ToInt of the value (0 for one that is not a number); one below 0 or above the CVar's default
// (the locale's limit) is the default. Nothing without the CVar: call it after registerWorldCVars.
void bindViolenceLevel(core::CVarRegistry& cvars, DbVisualCatalog& catalog);

// The real host: forwards to the world::World the game already has.
class WorldModelHost final : public ModelHost {
public:
    explicit WorldModelHost(world::World& world) : m_world(world) {}

    bool modelReady(const std::string& model) override;
    std::uint32_t addModel(const std::string& model) override;
    std::uint32_t attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model) override;
    void removeUnit(std::uint32_t id) override;
    void setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation,
                          float scale) override;
    [[nodiscard]] std::uint32_t unitAnimationDuration(std::uint32_t id) const override;
    [[nodiscard]] std::optional<glm::dvec3> chestOf(std::uint32_t unit) const override;
    [[nodiscard]] std::span<const world::FiredUnitEvent> firedEvents() const override;
    [[nodiscard]] std::optional<glm::dvec3> unitPoint(std::uint32_t unit, const world::UnitPoint& p) const override;
    [[nodiscard]] std::optional<world::UnitBounds> unitBounds(std::uint32_t unit) const override;
    [[nodiscard]] std::uint32_t unitAnimationBehavior(std::uint32_t unit) const override;
    void setUnitAnimation(std::uint32_t id, std::uint16_t animation, bool loop) override;
    std::optional<std::uint32_t> playUnitUpperAnimation(std::uint32_t id, std::uint16_t animation) override;
    void freezeUnitAnimation(std::uint32_t id, bool on, std::optional<double> atMs) override;
    [[nodiscard]] std::optional<SegmentHit> segmentHit(const glm::dvec3& from, const glm::dvec3& to) override;

private:
    world::World& m_world;
    std::vector<world::CollisionTriangle> m_triangles; // segmentHit's scratch, kept between calls
};

class SpellVisuals {
public:
    explicit SpellVisuals(VisualCatalog& catalog) : m_catalog(catalog) {}

    // The world unit drawing a guid (0 for none): the presenter's, or our own player's.
    using UnitOf = std::function<std::uint32_t(std::uint64_t guid)>;
    // Whether a unit's cast is still running (session.spells().castOf(guid) != null).
    using CastingOf = std::function<bool(std::uint64_t guid)>;
    // Plays a kit's SoundEntries id through the game's sound system (0x006F7E40) and returns its voice (0: none);
    // unset: stay silent. StopSound fades a voice out (a missile's sound at impact, 0x00703410).
    using KitSound = std::function<std::uint32_t(std::uint32_t soundId)>;
    using StopSound = std::function<void(std::uint32_t voice, float seconds)>;
    // CharProc 15 (orig: CGUnit_C_FadeToAlphaTimed 0x0071A940): the unit's alpha to round(its display's opacity x
    // `factor`) (an integer: 0 or 1) over `fadeMs`, held, then back to its display's over `backMs`
    // (CGUnit_C_UpdateNameState 0x0073DAB0). Unset: not shown.
    using TimedFade = std::function<void(std::uint64_t guid, float factor, std::int32_t fadeMs, std::int32_t holdMs,
                                         std::int32_t backMs, std::uint32_t now)>;
    void setTimedFade(TimedFade fade) { m_timedFade = std::move(fade); }
    // A kit's weapon effects ask the unit's owner first (0x0073A6C0): false when its model takes none; true when the
    // effects go on (and the unit puts its weapons away). `behavior` is the BehaviorID the unit's model plays then,
    // before the kit's own animation (0x00745230 calls vtable +0x100 at 0x00745931, +0xFC at 0x00745D47). Unset: they
    // go on.
    using WeaponHands = std::function<bool(std::uint64_t guid, std::uint32_t behavior)>;
    void setWeaponHands(WeaponHands hands) { m_weaponHands = std::move(hands); }
    // Whether the unit rides a mount (CGUnit_C +0x98C): CGUnit_C_PlayAnimation plays EmoteEat on the upper body only
    // without one. Unset: never mounted.
    using Mounted = std::function<bool(std::uint64_t guid)>;
    void setMounted(Mounted mounted) { m_mounted = std::move(mounted); }
    // A spell's start asks the caster to draw its weapons (orig: Spell_C_PlayPrecastKit 0x007FA2E0 ->
    // CGUnit_C_SetSheathState 0x00736D30): `state` 2 for a ranged spell, 1 for one whose missile is a weapon;
    // `behavior` as for WeaponHands.
    using SheathCall = std::function<void(std::uint64_t guid, std::uint8_t state, std::uint32_t behavior)>;
    void setSheathCall(SheathCall call) { m_sheathCall = std::move(call); }
    // orig: Spell_C_StopAutoRepeat 0x00807560 -> 0x00715AC0(0) on the active player: its next auto-repeat precast
    // plays again.
    void stopAutoRepeat(std::uint64_t guid) { m_autoRepeating.erase(guid); }
    void setKitSound(KitSound play, StopSound stop = {}) {
        m_playKitSound = std::move(play);
        m_stopSound = std::move(stop);
    }

    // Once per frame after the units were placed: starts the kits of this frame's spell events,
    // moves the missiles, and ends what has run its course. `casting` says which casts are still
    // running (the session's castOf()); a precast waits while it does.
    void update(std::span<const client::SpellEvent> events, ModelHost& world, const CastingOf& casting,
                const UnitOf& unitOf, std::uint32_t now);
    // An aura of `spellId` came onto the unit (its StateKit is held there) or went (that kit goes and StateDoneKit
    // plays once). orig: CGUnit_C_OnAuraApplied 0x00724820 / CGUnit_C_OnAuraRemoved 0x0071E930.
    void auraKit(std::uint64_t guid, std::uint32_t spellId, bool applied, ModelHost& world, const UnitOf& unitOf,
                 std::uint32_t now);
    // orig: CGUnit_C_UpdateAuraStateKits 0x00720400(show, force): the state kits of the unit's auras whose
    // SpellVisual has flag 8 show only while `show`, the unit allows them (+0xA30 0x10000, allowAuraStateKits) and
    // `sheathedIdle` (stored sheath state 0, no cast: +0xB5C == 0 and +0xA60 == 0). Without `force` nothing happens
    // when they already show as asked or the unit has none. Showing replays only the first one's kit (the client
    // sets +0xA30 0x4000 after it); hiding stops them all (0x00743B40).
    // Whether a unit is sheathed and not casting (+0xB5C == 0 and +0xA60 == 0), for the gate at an aura's start.
    void setSheathedIdle(std::function<bool(std::uint64_t)> sheathedIdle) { m_sheathedIdle = std::move(sheathedIdle); }
    void auraStateKits(std::uint64_t guid, bool show, bool force, bool sheathedIdle, ModelHost& world,
                       const UnitOf& unitOf, std::uint32_t now);
    // orig: 0x00726090(allowed) and CGUnit_C_SheathForAnimation 0x00738180's clears of +0xA30 0x10000: a change
    // runs auraStateKits(allowed, false).
    void allowAuraStateKits(std::uint64_t guid, bool allowed, bool sheathedIdle, ModelHost& world, const UnitOf& unitOf,
                            std::uint32_t now);
    // The unit's UNIT_CHANNEL_SPELL changed (orig: 0x0072BC70 from its field callback): the old spell's ChannelKit
    // goes, the new one's is held (0: none).
    void channelKit(std::uint64_t guid, std::uint32_t spellId, ModelHost& world, const UnitOf& unitOf,
                    std::uint32_t now);
    // The unit model's colour (orig: 0x00720DB0): a CharProc 13 flash while it lasts, else the newest CharProc 1
    // colour of its spells, else white.
    [[nodiscard]] glm::vec3 unitColor(std::uint64_t guid, std::uint32_t now);
    // CharProc 6's light override at `now` (orig: 0x007F9E10): the colour and its weight 0..255.
    [[nodiscard]] std::optional<std::pair<glm::vec3, std::uint8_t>> lightOverride(std::uint32_t now);
    // The camera's offset from the shakes the kits started (orig: 0x00606970, called by Camera_Update 0x00606F90 with
    // the eye and the camera target's facing; Camera_Collide then adds it to the camera's focus). Shakes that ran
    // their course are dropped.
    glm::vec3 cameraShake(const glm::dvec3& eye, float facing, std::uint32_t now);
    // The animation a spell has `guid` play now, and whether it loops; nullopt when none does.
    std::optional<std::pair<std::uint16_t, bool>> animationOf(std::uint64_t guid, std::uint32_t now) const;
    // Whether `animation` is the kit animation the unit plays (animationOf's, or the upper body's) and it keeps the
    // weapons as they are
    // (CGUnit_C_PlayAnimation's flag 0x20, read by FUN_00738180).
    [[nodiscard]] bool animationKeepsWeapons(std::uint64_t guid, std::uint16_t animation, std::uint32_t now) const;
    // The animation of an aura state kit on the unit (kit type 2: instance flag 0x1000), which every part of its model
    // plays instead of its own (FUN_0071E400 in CGUnit_C_PlayAnimation); nullopt without one.
    [[nodiscard]] std::optional<std::uint16_t> stateKitAnimation(std::uint64_t guid) const;
    // +0xA38 0x200: the unit's auto-repeat spell is on (castStarted set it, stopAutoRepeat cleared it).
    [[nodiscard]] bool autoRepeating(std::uint64_t guid) const { return m_autoRepeating.contains(guid); }
    // The world was recreated (a map change): every unit id is gone, nothing to remove.
    void clear();

    std::size_t activeEffects() const { return m_effects.size() + m_missiles.size() + m_queued.size(); }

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
    // `key`: a held kit other than the precast (kHeldChannel or an aura's spell id); `spellId` keys its CharProcs.
    void startKit(const SpellKitData& kit, std::uint64_t guid, ModelHost& world, const UnitOf& unitOf,
                  std::uint32_t now, bool held, std::uint32_t spellId = 0, std::uint32_t key = 0);
    // Hangs `kit`'s models on `guid`; they stay for their animation's length, or (`held`) until the
    // precast that started them ends: endPrecast() takes the returned ids away.
    std::vector<std::uint32_t> playKit(const SpellKitData& kit, std::uint64_t guid, ModelHost& world,
                                       const UnitOf& unitOf, std::uint32_t now, bool held, std::uint32_t spellId = 0,
                                       std::uint32_t key = 0);
    // 0x007265C0's cases 1, 6, 11, 13 and 15 (14 is AuraFades'; the rest: see playKit).
    void applyProcs(const SpellKitData& kit, std::uint64_t guid, std::uint32_t unit, std::uint32_t spellId,
                    std::uint32_t key, ModelHost& world, std::uint32_t now);
    void stopHeld(std::uint64_t guid, std::uint32_t key, ModelHost& world);
    void startShakes(const SpellKitData& kit, std::uint32_t unit, const ModelHost& world, std::uint32_t now);
    void endPrecast(std::uint64_t caster, ModelHost& world);
    // update()'s parts: a cast starting (its precast kit), a cast going off (its cast kit, then a missile or an
    // impact per target), and the kits and missiles that waited for their models.
    void castStarted(const client::SpellEvent& e, ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    void castWent(const client::SpellEvent& e, ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    void placeWaiting(ModelHost& world, const CastingOf& casting, const UnitOf& unitOf, std::uint32_t now);
    // The impact kit on `target` (orig: 0x00800D00 picks the caster's or a target's kit).
    void impact(std::uint32_t spellId, std::uint64_t target, std::uint64_t caster, ModelHost& world,
                const UnitOf& unitOf, std::uint32_t now);
    // A kit at a point (orig: 0x006F7D60 for its BaseEffect and WorldEffect, 0x008022D0 / 0x00700E20).
    void playAreaKit(std::uint32_t kitId, const glm::dvec3& at, ModelHost& world, std::uint32_t now);
    void placeAreaModels(const SpellKitData& k, const glm::dvec3& at, ModelHost& world, std::uint32_t now);
    // The guid's unit's chest (a world effect's place); nullopt when the unit is gone.
    static std::optional<glm::dvec3> chestOf(std::uint64_t guid, ModelHost& world, const UnitOf& unitOf);

    // Missiles (spell_missiles.cpp; orig: CMissile, docs/re/spell-visuals.md "Missiles").
    struct Missile;
    // 0x00733E20: the spell's missiles (one per copy of its motion) queued on the caster for `target`; or, with no
    // target, flying from the caster to `destination` at once (0x008022D0).
    void queueMissiles(const SpellVisualData& v, const client::SpellEvent& e, std::uint64_t target,
                       std::optional<glm::dvec3> destination, std::uint32_t now);
    // 0x00734390: each caster's queue leaves at its cast animation's hand event, 2 s after it was queued, or at
    // once while the caster plays no spell cast animation.
    void releaseMissiles(ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    std::unordered_map<std::uint64_t, std::optional<glm::dvec3>>
    releasePoints(const ModelHost& world, const UnitOf& unitOf, std::uint32_t now) const;
    // 0x0072DF00: a released missile into the world (launch); false when it cannot be.
    bool sendOff(Missile& m, ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    // 0x007022D0: puts the missile in the world at `from`; false when it cannot.
    bool launch(Missile& m, const glm::dvec3& from, ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    // 0x006FF6D0: where the missile flies to now; nullopt when its target is gone.
    static std::optional<glm::dvec3> destinationOf(const Missile& m, const ModelHost& world, const UnitOf& unitOf);
    // 0x006FF6D0 whole: the point, the follow-ground height and the lead on a moving target, into m.dest.
    static void aimAt(Missile& m, const ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    // 0x007015D0 per missile per frame; 0x00703410 / 0x00700700 when it arrives.
    void flyMissiles(ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    void land(Missile& m, ModelHost& world, const UnitOf& unitOf, std::uint32_t now);
    // 0x006FFFC0: a follow-ground missile's step along `dir` (at most 50 yards).
    static void followGround(Missile& m, const glm::dvec3& dir, double step, ModelHost& world);
    // 0x00700880 at launch, and the arc's step in 0x007015D0 (false: it has arrived).
    static void aimTrajectory(Missile& m, std::uint32_t now);
    static bool flyArc(Missile& m, std::uint32_t now);
    // 0x00701230 with 0x00700350 / 0x00700550 / 0x006FEB20: the model's placement for this frame.
    void placeMissile(Missile& m, const glm::dvec3& destination, ModelHost& world, std::uint32_t now);
    std::optional<MotionOutputs> runMotion(const Missile& m, const glm::dvec3& destination, std::uint32_t now);

    VisualCatalog& m_catalog;
    KitSound m_playKitSound;
    StopSound m_stopSound;
    WeaponHands m_weaponHands;
    Mounted m_mounted;
    SheathCall m_sheathCall;
    // Units whose auto-repeat precast played (CGUnit_C +0xA38 bit 0x200, 0x00715AC0): never cleared for others.
    std::unordered_set<std::uint64_t> m_autoRepeating;
    TimedFade m_timedFade;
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
        bool keepWeapons = false; // played with PlayAnimation's flag 0x20 (SpellKitData::flags, spellAttributes)
        bool upper = false;       // on the upper body (playUnitUpperAnimation): not the whole body's (animationOf)
    };
    std::unordered_map<std::uint64_t, Animation> m_animations;
    // An aura state kit's animation per unit: {spell, animation} (the kit instance with flag 0x1000, FUN_0071E400).
    std::unordered_map<std::uint64_t, std::pair<std::uint32_t, std::uint16_t>> m_stateAnimations;
    // The client's CMissile, as far as it is drawn: the fields keep the client's offsets in their comments.
    struct Missile {
        const SpellVisualData* visual = nullptr;
        std::uint32_t spellId = 0;                            // +0x1C
        std::uint64_t caster = 0;                             // +0x00
        std::uint64_t target = 0;                             // +0x08; 0: flies to `dest`
        std::uint32_t unit = 0;                               // the model in the world, 0 until launched
        std::uint32_t voice = 0;                              // its MissileSound
        glm::dvec3 start{0.0};                                // +0x38, where it left
        glm::dvec3 position{0.0};                             // +0x2C, on its line
        glm::dvec3 dest{0.0};                                 // +0x44
        glm::dvec3 lastDrawn{0.0};                            // +0x5C
        std::optional<std::uint32_t> destAttachment;          // +0x6C
        glm::vec3 impactOffset{0.0f};                         // +0x70
        float speed = 0.0f, baseSpeed = 0.0f;                 // +0x24, +0x28
        float scale = 1.0f;                                   // +0xF4
        double progress = 0.0, flatProgress = 0.0;            // +0xF8, +0xFC
        double startDistance = 0.0;                           // +0x184
        std::array<double, 3> rand{};                         // +0x188..+0x190
        std::uint32_t index = 0, count = 1;                   // +0x110, +0x114
        std::uint32_t queuedAt = 0, launchedAt = 0, last = 0; // +0xE4, +0x180, +0xEC
        std::optional<std::uint32_t> releasedAt;              // released, waiting for its model's file
        std::optional<glm::dvec3> releasePoint;
        bool followGround = false;       // flags 0x4000
        std::vector<std::uint64_t> hits; // aimed at a point: the units the go hit, their impacts when it lands
        glm::dvec3 targetSeen{0.0};      // the target's position when last aimed at (its velocity)
        std::optional<std::uint32_t> targetSeenAt;
        // A trajectory missile (cast_flag::AdjustMissile: flags 0x10800, 0x00700880): it flies an arc at `pitch` and
        // lands at `arrivalAt` (its queue time plus the packet's delay), its flight time scaled by `rate`.
        bool trajectory = false;
        float pitch = 0.0f;
        std::uint32_t arrivalAt = 0;
        glm::dvec3 velocity{0.0};
        double rate = 1.0, gravity = 0.0;
        bool motion = false; // flags 0x1000 (a motion id and script)
    };
    std::vector<Missile> m_queued;         // on their casters, not yet in the world
    std::vector<Missile> m_missiles;       // flying
    std::optional<MissileMotion> m_motion; // made on the first missile with a motion
    bool m_motionFailed = false;
    std::uint32_t m_randomSeed = 0x2545F491; // rand1..3 (orig: CRandom 0x00B2FA30)
    // Kits and missiles whose models' files are still being read. Kit pointers come from the
    // catalog, whose concrete instances cache every row, so they never move.
    struct Waiting {
        const SpellKitData* kit = nullptr;
        std::uint64_t guid = 0;
        std::uint32_t since = 0;
        bool held = false;
        std::uint32_t spellId = 0, key = 0;
    };
    // Kits held on a unit until stopped other than the precast: a channel's (key kHeldChannel) and each aura's
    // state kit (key: its spell). The models, the spell, and the unit a CharProc 11 froze.
    static constexpr std::uint32_t kHeldChannel = 0x80000000;
    struct Held {
        std::vector<std::uint32_t> models;
        std::uint32_t spellId = 0;
        std::uint32_t frozenUnit = 0;
    };
    std::map<std::pair<std::uint64_t, std::uint32_t>, Held> m_held;
    // A unit's colours (orig: CGUnit_C +0xAFC list, +0xB10 flash).
    struct Flash {
        std::uint32_t start = 0, color = 0, holdMs = 0, fadeMs = 0;
    };
    struct UnitColors {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> nodes; // spell, 0xRRGGBB; newest first
        std::optional<Flash> flash;
    };
    std::unordered_map<std::uint64_t, UnitColors> m_colors;
    // The aura state kit gate per unit: +0xA30 0x10000 (allowed), 0x4000 (shown) and the flag-8 auras (0x2000: any).
    struct AuraStateGate {
        bool allowed = false;
        bool shown = false;
        std::vector<std::uint32_t> auras; // spell ids, in the order they came
    };
    std::unordered_map<std::uint64_t, AuraStateGate> m_auraStates;
    std::function<bool(std::uint64_t)> m_sheathedIdle;
    // CharProc 6 (0x00D39798..0x00D397A8): colour, start, full, hold end, end.
    struct LightTint {
        std::uint32_t color = 0, start = 0, full = 0, holdEnd = 0, end = 0;
    };
    std::optional<LightTint> m_lightTint;
    std::vector<Waiting> m_waiting;
    struct ActiveShake {
        CameraShake shake;
        glm::dvec3 at{0.0};
        std::uint32_t start = 0;
    };
    std::vector<ActiveShake> m_cameraShakes; // the camera's list (+0x304)
    struct WaitingArea {
        const SpellKitData* kit = nullptr;
        glm::dvec3 at{0.0};
        std::uint32_t since = 0;
    };
    std::vector<WaitingArea> m_waitingAreas;
};

} // namespace ow::app
