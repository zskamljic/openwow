#include "ow/app/spell_visuals.hpp"

#include "ow/client/spells.hpp"
#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/world/world.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numbers>

namespace ow::app {

namespace {

namespace schema = db::schema;

// Which kit field goes on which M2 attachment point: the calls to FUN_00744790 in the kit player
// FUN_00745230, whose first argument is the attachment id. The two weapon effects go through a
// virtual call (vtable +0x100) whose points are not read yet, so they are left out.
constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 9> kKitAttachments{
    {
        {schema::SpellVisualKit::kHeadEffect, 20},
        {schema::SpellVisualKit::kChestEffect, 34},
        {schema::SpellVisualKit::kBaseEffect, 19},
        {schema::SpellVisualKit::kLeftHandEffect, 21},
        {schema::SpellVisualKit::kRightHandEffect, 22},
        {schema::SpellVisualKit::kBreathEffect, 17},
        {schema::SpellVisualKit::kSpecialEffect0, 23},
        {schema::SpellVisualKit::kSpecialEffect0 + 4, 24},
        {schema::SpellVisualKit::kSpecialEffect0 + 8, 25},
    },
};

constexpr std::uint32_t kNone = 0xFFFFFFFF;      // an unset animation in SpellVisualKit
constexpr std::uint32_t kVisualAuraStateKit = 8; // SpellVisual +0x34: the state kit waits for sheathed rest
// How long a kit's model stays when its own animation does not say (and the bounds for when it
// does: some impact models loop for ever).
constexpr std::uint32_t kMinEffectMs = 500, kMaxEffectMs = 3000, kOneShotAnimationMs = 1000;
// How long a kit or missile waits for its models' files (read on the world's loader thread, a few
// ms each) before it is dropped as too late to show.
constexpr std::uint32_t kMaxWaitMs = 1000;

glm::dvec3 centreOf(const world::UnitBounds& b) { return b.position + glm::dvec3(b.axes * ((b.min + b.max) * 0.5f)); }

} // namespace

// The catalog for real play: the DBC rows of Spell*, SpellVisual* as cached pointers.
std::string DbVisualCatalog::effectModel(std::uint32_t effectNameId) const {
    if (effectNameId == 0) {
        return {};
    }
    const auto names = m_db.table<schema::SpellVisualEffectName>();
    if (!names) {
        return {};
    }
    const auto row = names->get().find(effectNameId);
    return row ? std::string(row->getString(schema::SpellVisualEffectName::kFileName)) : std::string{};
}

// The missile's fields of a SpellVisual row (orig: 0x00733E20 and 0x008022D0 read them into the CMissile).
void DbVisualCatalog::readMissile(SpellVisualData& v, const db::RecordView& row) const {
    using V = schema::SpellVisual;
    // orig: 0x00733E20 and 0x008022D0 read the missile's fields into the CMissile. A MissileModel below 0 is one of
    // the caster's weapons (0x00732400 / 0x00732100: thrown weapons and the like), not drawn by us yet.
    if (row.getUInt32(V::kHasMissile) != 0) {
        const auto effect = row.getUInt32(V::kMissileModel);
        v.weaponMissile = row.getInt32(V::kMissileModel) == -1 || row.getInt32(V::kMissileModel) == -2;
        v.missileModel = effectModel(effect);
        if (const auto names = m_db.table<schema::SpellVisualEffectName>()) {
            if (const auto e = names->get().find(effect)) {
                v.missileScale = e->getFloat(schema::SpellVisualEffectName::kScale);
            }
        }
    }
    v.flags = row.getUInt32(V::kFlags);
    v.missileSound = row.getUInt32(V::kMissileSound);
    v.missileTargetingKit = row.getUInt32(V::kMissileTargetingKit);
    v.missileAttachment = row.getInt32(V::kMissileAttachment);
    v.missileDestinationAttachment = row.getInt32(V::kMissileDestinationAttachment);
    const auto vec = [&](std::uint32_t at) {
        return glm::vec3(row.getFloat(at), row.getFloat(at + 4), row.getFloat(at + 8));
    };
    v.missileCastOffset = vec(V::kMissileCastOffset);
    v.missileImpactOffset = vec(V::kMissileImpactOffset);
    // orig: 0x00733E20: the follow-ground fields are thousandths; the height at least 0.25, the drop speed at least
    // 0.01, the approach held to 0..1.
    constexpr float kThousandth = 0.001f;
    v.followGroundHeight =
        std::max(0.25f, static_cast<float>(row.getInt32(V::kMissileFollowGroundHeight)) * kThousandth);
    v.followGroundDropSpeed =
        std::max(0.01f, static_cast<float>(row.getInt32(V::kMissileFollowGroundDropSpeed)) * kThousandth);
    v.followGroundApproach =
        std::clamp(static_cast<float>(row.getInt32(V::kMissileFollowGroundApproach)) * kThousandth, 0.0f, 1.0f);
    v.followGroundFlags = row.getUInt32(V::kMissileFollowGroundFlags);
    if (const auto motion = row.getUInt32(V::kMissileMotion); motion != 0) {
        if (const auto motions = m_db.table<schema::SpellMissileMotion>()) {
            if (const auto m = motions->get().find(motion)) {
                using M = schema::SpellMissileMotion;
                v.motionId = motion;
                v.motionScript = std::string(m->getString(M::kScriptBody));
                v.missileCount =
                    std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::max(0, m->getInt32(M::kMissileCount))));
            }
        }
    }
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> DbVisualCatalog::attributesOf(std::uint32_t spellId) {
    const auto spells = m_db.table<schema::Spell>();
    if (!spells) {
        return std::nullopt;
    }
    const auto row = spells->get().find(spellId);
    if (!row) {
        return std::nullopt;
    }
    return std::pair{row->getUInt32(schema::Spell::kAttributes), row->getUInt32(schema::Spell::kAttributesEx2)};
}

void bindViolenceLevel(core::CVarRegistry& cvars, DbVisualCatalog& catalog) {
    auto* level = cvars.find("violenceLevel");
    if (level == nullptr) {
        return;
    }
    // orig: the callback 0x007F39B0. String_ToInt (0x0076F0D0) of the value; below 0 or above the locale's entry of
    // the table at 0x00AF4E14, that entry. 0x007F3A10 formats the CVar's default from the same entry, so the default
    // is the limit. Not done: the callback also picks the blood spurt textures (0x004B5730 into 0x00B49C7C/80).
    const auto apply = [&catalog, limit = std::max(core::parseCVarInt(level->defaultValue()), 0)](std::string_view v) {
        const auto value = core::parseCVarInt(v);
        catalog.setVisualLevel(value < 0 || value > limit ? limit : value);
    };
    // ConsoleVar_Register (0x00767FC0) calls the callback with the current value when it registers it again.
    apply(level->value());
    // The callback runs before the CVar stores the value, so it reads the value it is given.
    level->setCallback([apply](core::CVar& /*var*/, std::string_view value) {
        apply(value);
        return true;
    });
}

const SpellVisualData* DbVisualCatalog::visualOf(std::uint32_t spellId) {
    if (const auto it = m_visuals.find(spellId); it != m_visuals.end()) {
        return it->second ? &*it->second : nullptr;
    }
    auto& slot = m_visuals[spellId];
    const auto [spells, visuals] = [&] {
        auto t = m_db.tables<schema::Spell, schema::SpellVisual>();
        return t ? std::pair{&std::get<0>(*t), &std::get<1>(*t)} : std::pair{nullptr, nullptr};
    }();
    if (spells == nullptr) {
        return nullptr;
    }
    const auto spell = spells->find(spellId);
    if (!spell) {
        return nullptr;
    }
    auto visualId = spell->getUInt32(schema::Spell::kSpellVisual0);
    if (const auto second = spell->getUInt32(schema::Spell::kSpellVisual0 + 4); m_visualLevel < 2 && second != 0) {
        visualId = second; // orig: Spell_GetVisual 0x007FA290
    }
    const auto row = visuals->find(visualId);
    if (!row) {
        return nullptr;
    }
    using V = schema::SpellVisual;
    SpellVisualData v;
    v.precastKit = row->getUInt32(V::kPrecastKit);
    v.castKit = row->getUInt32(V::kCastKit);
    v.impactKit = row->getUInt32(V::kImpactKit);
    v.casterImpactKit = row->getUInt32(V::kCasterImpactKit);
    v.targetImpactKit = row->getUInt32(V::kTargetImpactKit);
    v.instantAreaKit = row->getUInt32(V::kInstantAreaKit);
    v.impactAreaKit = row->getUInt32(V::kImpactAreaKit);
    v.stateKit = row->getUInt32(V::kStateKit);
    v.stateDoneKit = row->getUInt32(V::kStateDoneKit);
    v.channelKit = row->getUInt32(V::kChannelKit);
    if (const auto times = m_db.table<schema::SpellCastTimes>()) {
        if (const auto t = times->get().find(spell->getUInt32(schema::Spell::kCastingTimeIndex))) {
            v.castTimeMs = static_cast<std::uint32_t>(std::max(0, t->getInt32(schema::SpellCastTimes::kBase)));
        }
    }
    // orig: 0x007FE3E0
    using S = schema::Spell;
    v.spellAttributes = spell->getUInt32(S::kAttributes);
    if (const auto vision = spell->getUInt32(S::kRequiredAuraVision); vision > 0) {
        v.auraVisionMask = static_cast<std::uint8_t>(1u << ((vision - 1u) & 31u));
    }
    constexpr std::uint32_t kAuraStealthDetect = 17;
    constexpr std::uint32_t kAuraInvisibilityDetect = 19;
    constexpr std::uint32_t kEffects = 3;
    for (std::uint32_t i = 0; i < kEffects; ++i) {
        const auto aura = spell->getUInt32(S::kEffectApplyAuraName0 + (i * 4));
        const auto misc = spell->getInt32(S::kEffectMiscValue0 + (i * 4));
        constexpr std::uint32_t kAuraMounted = 78;
        v.mountAura = v.mountAura || aura == kAuraMounted;
        if (aura == kAuraStealthDetect) {
            v.auraVisionMask |= 0x20u;
        } else if (aura == kAuraInvisibilityDetect && (misc == 0 || misc == 10)) {
            v.auraVisionMask |= 0x40u;
        }
    }
    readMissile(v, *row);
    v.speed = spell->getFloat(schema::Spell::kSpeed);
    if (const auto missiles = m_db.table<schema::SpellMissile>()) {
        if (const auto r = missiles->get().find(spell->getUInt32(schema::Spell::kSpellMissileId))) {
            using M = schema::SpellMissile;
            v.hasMissileRow = true;
            v.missileGravity = r->getFloat(M::kGravity);
            v.missileSpeedMin = r->getFloat(M::kSpeedMin);
            v.missileSpeedMax = r->getFloat(M::kSpeedMax);
        }
    }
    slot = std::move(v);
    return &*slot;
}

const SpellKitData* DbVisualCatalog::kitOf(std::uint32_t kitId) {
    if (kitId == 0) {
        return nullptr;
    }
    if (const auto it = m_kits.find(kitId); it != m_kits.end()) {
        return it->second ? &*it->second : nullptr;
    }
    auto& slot = m_kits[kitId];
    const auto kits = m_db.table<schema::SpellVisualKit>();
    if (!kits) {
        return nullptr;
    }
    const auto row = kits->get().find(kitId);
    if (!row) {
        return nullptr;
    }
    SpellKitData k;
    if (const auto a = row->getUInt32(schema::SpellVisualKit::kAnimId); a != kNone && a != 0) {
        k.animation = static_cast<std::uint16_t>(a);
    }
    for (const auto& [field, attachment] : kKitAttachments) {
        if (auto model = effectModel(row->getUInt32(field)); !model.empty()) {
            k.effects.emplace_back(attachment, std::move(model));
        }
    }
    k.worldEffect = effectModel(row->getUInt32(schema::SpellVisualKit::kWorldEffect));
    k.baseEffect = effectModel(row->getUInt32(schema::SpellVisualKit::kBaseEffect));
    constexpr std::uint32_t kLeftHand = 2; // 0x0073A6C0's attachment ids
    constexpr std::uint32_t kRightHand = 1;
    for (const auto& [field, attachment] : {
             std::pair{schema::SpellVisualKit::kLeftWeaponEffect, kLeftHand},
             std::pair{schema::SpellVisualKit::kRightWeaponEffect, kRightHand},
         }) {
        if (auto model = effectModel(row->getUInt32(field)); !model.empty()) {
            k.weaponEffects.emplace_back(attachment, std::move(model));
        }
    }
    k.soundId = row->getUInt32(schema::SpellVisualKit::kSoundId);
    k.shakeId = row->getUInt32(schema::SpellVisualKit::kShakeId);
    k.flags = row->getUInt32(schema::SpellVisualKit::kFlags);
    constexpr std::uint32_t kProcColor = 1;
    constexpr std::uint32_t kProcAlpha = 14;
    constexpr std::uint32_t kProcs = 4;
    for (std::uint32_t i = 0; i < kProcs; ++i) {
        using K = schema::SpellVisualKit;
        SpellKitData::Proc kitProc;
        kitProc.type = row->getUInt32(K::kCharProc0 + (i * 4));
        for (std::uint32_t j = 0; j < 4; ++j) {
            kitProc.param.at(j) = row->getFloat(K::kCharParamZero0 + (j * 16) + (i * 4));
        }
        k.procs.push_back(kitProc);
        const auto proc = row->getUInt32(schema::SpellVisualKit::kCharProc0 + (i * 4));
        const float param = row->getFloat(schema::SpellVisualKit::kCharParamZero0 + (i * 4));
        if (proc == kProcColor) {
            const auto rgb = static_cast<std::uint32_t>(std::lround(param));
            k.modelColor = glm::vec3(static_cast<float>((rgb >> 16) & 0xFFu), static_cast<float>((rgb >> 8) & 0xFFu),
                                     static_cast<float>(rgb & 0xFFu)) /
                           255.0f;
        } else if (proc == kProcAlpha) {
            k.modelAlpha = std::clamp(param, 0.0f, 1.0f);
            const float fadeSeconds = row->getFloat(schema::SpellVisualKit::kCharParamTwo0 + (i * 4));
            k.unitAlpha =
                KitUnitAlpha{.alpha = param, .fadeMs = static_cast<std::int32_t>(std::lrint(fadeSeconds * 1000.0f))};
        }
    }
    slot = std::move(k);
    return &*slot;
}

std::span<const CameraShake> DbVisualCatalog::shakesOf(std::uint32_t effectShakesId) {
    if (effectShakesId == 0) {
        return {};
    }
    if (const auto it = m_shakes.find(effectShakesId); it != m_shakes.end()) {
        return it->second;
    }
    auto& out = m_shakes[effectShakesId];
    const auto tables = m_db.tables<schema::SpellEffectCameraShakes, schema::CameraShakes>();
    if (!tables) {
        return out;
    }
    const auto& [effects, shakes] = *tables;
    const auto row = effects.find(effectShakesId);
    if (!row) {
        return out;
    }
    constexpr float kAmplitudeScale = 1.0f / 36.0f; // 0x00A3F854
    for (std::uint32_t i = 0; i < 3; ++i) {
        using C = schema::CameraShakes;
        const auto id = row->getUInt32(schema::SpellEffectCameraShakes::kCameraShake0 + (i * 4));
        if (const auto c = id != 0 ? shakes.find(id) : std::nullopt) {
            out.push_back({
                .type = c->getUInt32(C::kShakeType),
                .direction = c->getUInt32(C::kDirection),
                .amplitude = c->getFloat(C::kAmplitude) * kAmplitudeScale,
                .frequency = c->getFloat(C::kFrequency),
                .duration = c->getFloat(C::kDuration),
                .phase = c->getFloat(C::kPhase),
                .coefficient = c->getFloat(C::kCoefficient),
            });
        }
    }
    return out;
}

bool WorldModelHost::modelReady(const std::string& model) { return m_world.modelReady(model); }

std::uint32_t WorldModelHost::addModel(const std::string& model) { return m_world.addModel(model); }

std::uint32_t WorldModelHost::attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model) {
    return m_world.attachModel(parent, attachmentId, model);
}

void WorldModelHost::removeUnit(std::uint32_t id) { m_world.removeUnit(id); }

void WorldModelHost::setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation,
                                      float scale) {
    m_world.setUnitTransform(id, position, rotation, scale);
}

std::span<const world::FiredUnitEvent> WorldModelHost::firedEvents() const { return m_world.firedUnitEvents(); }

std::optional<glm::dvec3> WorldModelHost::unitPoint(std::uint32_t unit, const world::UnitPoint& p) const {
    return m_world.unitPoint(unit, p);
}

std::optional<world::UnitBounds> WorldModelHost::unitBounds(std::uint32_t unit) const {
    return m_world.unitBounds(unit);
}

std::uint32_t WorldModelHost::unitAnimationBehavior(std::uint32_t unit) const {
    return m_world.unitAnimationBehavior(unit);
}

std::optional<ModelHost::SegmentHit> WorldModelHost::segmentHit(const glm::dvec3& from, const glm::dvec3& to) {
    const glm::vec3 way(to - from);
    const float length = glm::length(way);
    if (length <= 0.0f) {
        return std::nullopt;
    }
    m_triangles.clear();
    m_world.collisionTriangles(from, glm::min(way, glm::vec3(0.0f)) - 1.0f, glm::max(way, glm::vec3(0.0f)) + 1.0f,
                               m_triangles);
    const auto hit = world::sweep(world::ConvexShape::ray(), glm::vec3(0.0f), way / length, length, m_triangles);
    if (!hit) {
        return std::nullopt;
    }
    const float fraction = hit->distance / length;
    return SegmentHit{.fraction = fraction, .point = from + glm::dvec3(way * fraction)};
}

std::optional<std::uint32_t> WorldModelHost::playUnitUpperAnimation(std::uint32_t id, std::uint16_t animation) {
    return m_world.playUnitUpperAnimation(id, animation);
}

void WorldModelHost::freezeUnitAnimation(std::uint32_t id, bool on, std::optional<double> atMs) {
    m_world.freezeUnitAnimation(id, on, atMs);
}

void WorldModelHost::setUnitAnimation(std::uint32_t id, std::uint16_t animation, bool loop) {
    (void)m_world.setUnitAnimation(id, animation, loop);
}

std::uint32_t WorldModelHost::unitAnimationDuration(std::uint32_t id) const {
    return m_world.unitAnimationDuration(id);
}

std::optional<glm::dvec3> WorldModelHost::chestOf(std::uint32_t unit) const {
    const auto bounds = m_world.unitBounds(unit);
    return bounds ? std::optional{centreOf(*bounds)} : std::nullopt;
}

// Each spell or kit goes to the catalog once; a miss is cached too (map nodes never move, so the
// pointers kept in m_waiting stay valid).
const SpellVisualData* SpellVisuals::visual(std::uint32_t spellId) {
    if (const auto it = m_visuals.find(spellId); it != m_visuals.end()) {
        return it->second;
    }
    const auto* v = m_catalog.visualOf(spellId);
    m_visuals.emplace(spellId, v);
    return v;
}

const SpellKitData* SpellVisuals::kit(std::uint32_t kitId) {
    if (const auto it = m_kits.find(kitId); it != m_kits.end()) {
        return it->second;
    }
    const auto* k = m_catalog.kitOf(kitId);
    m_kits.emplace(kitId, k);
    return k;
}

bool SpellVisuals::ready(const SpellKitData& k, ModelHost& world) {
    bool all = k.worldEffect.empty() || world.modelReady(k.worldEffect);
    for (const auto& [attachment, model] : k.effects) {
        all = world.modelReady(model) && all; // asks for every one
    }
    for (const auto& [attachment, model] : k.weaponEffects) {
        all = world.modelReady(model) && all;
    }
    return all;
}

void SpellVisuals::warm(const SpellVisualData& v, ModelHost& world) {
    for (const auto kitId : {
             v.precastKit,
             v.castKit,
             v.impactKit,
             v.casterImpactKit,
             v.targetImpactKit,
             v.instantAreaKit,
             v.impactAreaKit,
             v.missileTargetingKit,
         }) {
        if (const auto* k = kit(kitId)) {
            ready(*k, world);
        }
    }
    if (!v.missileModel.empty()) {
        world.modelReady(v.missileModel);
    }
}

void SpellVisuals::startKit(const SpellKitData& k, std::uint64_t guid, ModelHost& world, const UnitOf& unitOf,
                            std::uint32_t now, bool held, std::uint32_t spellId, std::uint32_t key) {
    if (unitOf(guid) == 0) {
        return;
    }
    if (k.animation && held && spellId != 0 && key == spellId) {
        const auto* v = visual(spellId);
        if (v == nullptr || !v->mountAura) {
            m_stateAnimations[guid] = {spellId, *k.animation};
        }
    }
    if (k.animation) {
        // orig: 0x0073B140 plays it with flag 0x20 for a kit flagged 0x100 or a spell with SPELL_ATTR0_DO_NOT_SHEATH.
        const auto* v = spellId != 0 ? visual(spellId) : nullptr;
        const bool keep = (k.flags & 0x100) != 0 || (v != nullptr && (v->spellAttributes & 0x40000) != 0);
        // orig: CGUnit_C_PlayAnimation 0x007385C0 sends EmoteEat (0x3D) of an unmounted unit to its key bone's
        // animation set (0x00738B84), so it eats from the waist up while the legs keep what they play, for the
        // sequence's length. Not modelled: the other animations its split sends there (AnimationData_IsEmote but
        // 0x45, 0x3E with movement flags 0x2200000, the combat and spell-cast cases, FUN_0071E400).
        constexpr std::uint16_t kEmoteEat = 0x3D;
        std::optional<std::uint32_t> upperMs;
        if (*k.animation == kEmoteEat && !held && !(m_mounted && m_mounted(guid))) {
            upperMs = world.playUnitUpperAnimation(unitOf(guid), kEmoteEat);
        }
        if (upperMs) {
            m_animations[guid] = {
                .id = kEmoteEat,
                .loop = false,
                .until = now + std::max(*upperMs, 1u),
                .keepWeapons = keep,
                .upper = true,
            };
        } else {
            m_animations[guid] = {
                .id = *k.animation,
                .loop = held,
                .until = held ? 0 : now + kOneShotAnimationMs,
                .keepWeapons = keep,
            };
        }
    }
    if (!ready(k, world)) {
        m_waiting.push_back({.kit = &k, .guid = guid, .since = now, .held = held, .spellId = spellId, .key = key});
        return;
    }
    auto placed = playKit(k, guid, world, unitOf, now, held, spellId, key);
    if (held) {
        auto& into = key != 0 ? m_held[{guid, key}].models : m_precast[guid];
        std::ranges::copy(placed, std::back_inserter(into));
    }
}

std::vector<std::uint32_t> SpellVisuals::playKit(const SpellKitData& k, std::uint64_t guid, ModelHost& world,
                                                 const UnitOf& unitOf, std::uint32_t now, bool held,
                                                 std::uint32_t spellId, std::uint32_t key) {
    std::vector<std::uint32_t> placed;
    const auto unit = unitOf(guid);
    if (unit == 0) {
        return placed;
    }
    const auto keep = [&](std::uint32_t id) {
        if (id == 0) {
            return;
        }
        if (held) {
            placed.push_back(id);
            return;
        }
        const auto ms = std::clamp(world.unitAnimationDuration(id), kMinEffectMs, kMaxEffectMs);
        m_effects.push_back({.unit = id, .until = now + ms});
    };
    for (const auto& [attachment, model] : k.effects) {
        const auto id = world.attachModel(unit, attachment, model);
        if (id == 0) {
            log::debug("spell visuals: {} not placed on {:#x} (point {})", model, guid, attachment);
        }
        keep(id);
    }
    // orig: 0x0073A6C0, the kit player's vtable +0x100 call: the weapon effects when the unit's model takes them.
    // (A kit instance with flag 0x40000 keeps the weapons drawn; none of the kits played here has it.)
    if (!k.weaponEffects.empty() && (!m_weaponHands || m_weaponHands(guid, world.unitAnimationBehavior(unit)))) {
        for (const auto& [attachment, model] : k.weaponEffects) {
            keep(world.attachModel(unit, attachment, model));
        }
    }
    if (!k.worldEffect.empty()) {
        if (const auto centre = chestOf(guid, world, unitOf)) {
            const auto id = world.addModel(k.worldEffect);
            if (id != 0) {
                world.setUnitTransform(id, *centre, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, 1.0f);
            }
            keep(id);
        }
    }
    // orig: CGUnit_C_PlayKitAnimAndProcs 0x0073B140, CALL 0x006F7E40 at 0x0073B4C2: after the kit's effects
    // and CharProcs, if flag 0x400 is clear and kit +0x3C is a SoundEntries id. Our kits are all placed at the
    // unit here (the alternate-position path that sets 0x400 is not implemented), so no flag test is needed.
    if (k.soundId != 0 && m_playKitSound) {
        m_playKitSound(k.soundId);
    }
    applyProcs(k, guid, unit, spellId, key, world, now);
    startShakes(k, unit, world, now);
    return placed;
}

// orig: 0x0073B140: ShakeId > 0 shakes the camera from the unit's position (SpellKit_PlayShake 0x007FA620).
void SpellVisuals::startShakes(const SpellKitData& k, std::uint32_t unit, const ModelHost& world, std::uint32_t now) {
    if (k.shakeId == 0) {
        return;
    }
    if (const auto b = world.unitBounds(unit)) {
        for (const auto& shake : m_catalog.shakesOf(k.shakeId)) {
            m_cameraShakes.push_back({.shake = shake, .at = b->position, .start = now});
        }
    }
}

void SpellVisuals::endPrecast(std::uint64_t caster, ModelHost& world) {
    std::erase_if(m_waiting, [&](const Waiting& w) { return w.held && w.key == 0 && w.guid == caster; });
    if (const auto it = m_precast.find(caster); it != m_precast.end()) {
        for (const auto id : it->second) {
            world.removeUnit(id);
        }
        m_precast.erase(it);
    }
    if (const auto it = m_animations.find(caster); it != m_animations.end() && it->second.until == 0) {
        m_animations.erase(it);
    }
}

void SpellVisuals::impact(std::uint32_t spellId, std::uint64_t target, std::uint64_t caster, ModelHost& world,
                          const UnitOf& unitOf, std::uint32_t now) {
    const auto* v = visual(spellId);
    if (v == nullptr) {
        return;
    }
    const auto* k = kit(target == caster ? v->casterImpactKit : v->targetImpactKit);
    if (k == nullptr) {
        k = kit(v->impactKit);
    }
    if (k != nullptr) {
        startKit(*k, target, world, unitOf, now, false, spellId);
    }
}

// orig: 0x006F7D60, once for the kit's BaseEffect and once for its WorldEffect, at the point; models that are not
// read yet wait like a unit's kit (kMaxWaitMs, placeWaiting).
void SpellVisuals::playAreaKit(std::uint32_t kitId, const glm::dvec3& at, ModelHost& world, std::uint32_t now) {
    const auto* k = kit(kitId);
    if (k == nullptr || (k->baseEffect.empty() && k->worldEffect.empty())) {
        return;
    }
    if (!ready(*k, world)) {
        m_waitingAreas.push_back({.kit = k, .at = at, .since = now});
        return;
    }
    placeAreaModels(*k, at, world, now);
}

void SpellVisuals::placeAreaModels(const SpellKitData& k, const glm::dvec3& at, ModelHost& world, std::uint32_t now) {
    for (const auto* model : {&k.baseEffect, &k.worldEffect}) {
        if (const auto id = model->empty() ? 0u : world.addModel(*model); id != 0) {
            world.setUnitTransform(id, at, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, 1.0f);
            const auto ms = std::clamp(world.unitAnimationDuration(id), kMinEffectMs, kMaxEffectMs);
            m_effects.push_back({.unit = id, .until = now + ms});
        }
    }
}

std::optional<glm::dvec3> SpellVisuals::chestOf(std::uint64_t guid, ModelHost& world, const UnitOf& unitOf) {
    const auto unit = unitOf(guid);
    return (unit != 0) ? world.chestOf(unit) : std::nullopt;
}

void SpellVisuals::castStarted(const client::SpellEvent& e, ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    // orig: FUN_00805330 -> Spell_C_PlayPrecastKit 0x007FA2E0 for every start (an instant's too): Attributes & 2 ->
    // SetSheathState(2, 1, 0); an auto-repeat spell (AttributesEx2 & 0x20) returns there while the unit's +0xA38 bit
    // 0x200 is set and sets it otherwise; a weapon missile -> SetSheathState(1, 1, 0); then the precast kit through
    // 0x0073B140 (kind 4), which sets 2 again for a ranged spell.
    const auto behavior = [&] {
        const auto unit = unitOf(e.caster);
        return unit != 0 ? world.unitAnimationBehavior(unit) : 0x1FAU;
    };
    if (const auto attributes = m_catalog.attributesOf(e.spellId)) {
        if ((attributes->first & 2) != 0 && m_sheathCall) {
            m_sheathCall(e.caster, 2, behavior());
        }
        if ((attributes->second & 0x20) != 0 && !m_autoRepeating.insert(e.caster).second) {
            return;
        }
    }
    const auto* v = visual(e.spellId);
    if (v != nullptr && v->weaponMissile && m_sheathCall) {
        m_sheathCall(e.caster, 1, behavior());
    }
    if (e.castTime == 0) {
        return; // an instant: its go follows in the same breath
    }
    endPrecast(e.caster, world);
    if (v == nullptr) {
        return;
    }
    warm(*v, world); // the cast and impact models are read while it casts
    if (const auto* k = kit(v->precastKit)) {
        startKit(*k, e.caster, world, unitOf, now, true, e.spellId);
    }
}

void SpellVisuals::castWent(const client::SpellEvent& e, ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    endPrecast(e.caster, world);
    const auto* v = visual(e.spellId);
    if (v == nullptr) {
        return;
    }
    if (const auto* k = kit(v->castKit)) {
        startKit(*k, e.caster, world, unitOf, now, false, e.spellId);
    }
    // Who it went to: the units it hit, or its target when the server lists none.
    std::vector<std::uint64_t> targets = e.hits;
    if (targets.empty() && e.target != 0 && e.target != e.caster) {
        targets.push_back(e.target);
    }
    const bool flies = !v->missileModel.empty() && v->speed > 0.0f;
    // orig: 0x008022D0 for a spell aimed at a point: InstantAreaKit there; its missile flies there carrying the
    // units hit, which take their impacts when it lands (0x00700E20); without one ImpactAreaKit plays there now.
    if (e.destination) {
        const auto& d = *e.destination;
        const glm::dvec3 point(d[0], d[1], d[2]);
        playAreaKit(v->instantAreaKit, point, world, now);
        if (flies) {
            queueMissiles(*v, e, 0, point, now);
            return;
        }
        playAreaKit(v->impactAreaKit, point, world, now);
    }
    for (const auto target : targets) {
        if (!flies || target == e.caster || e.destination) {
            impact(e.spellId, target, e.caster, world, unitOf, now);
            continue;
        }
        queueMissiles(*v, e, target, std::nullopt, now);
    }
}

// Kits whose models were still being read: placed on the first frame they are ready. A precast
// waits as long as its cast lasts; the others are dropped once they would show after the moment
// they belong to. (Missiles wait in releaseMissiles.)
void SpellVisuals::placeWaiting(ModelHost& world, const CastingOf& casting, const UnitOf& unitOf, std::uint32_t now) {
    std::erase_if(m_waitingAreas, [&](const WaitingArea& w) {
        if (now - w.since > kMaxWaitMs) {
            return true;
        }
        if (!ready(*w.kit, world)) {
            return false;
        }
        placeAreaModels(*w.kit, w.at, world, now);
        return true;
    });
    std::erase_if(m_waiting, [&](const Waiting& w) {
        // A held kit waits as long as it is held: the precast while its cast lasts, the others while m_held has them.
        const auto gone = [&] { return w.key != 0 ? !m_held.contains({w.guid, w.key}) : !casting(w.guid); };
        if (w.held ? gone() : now - w.since > kMaxWaitMs) {
            return true;
        }
        if (!ready(*w.kit, world)) {
            return false;
        }
        log::debug("spell visuals: a kit's models were read in {} ms", now - w.since);
        auto placed = playKit(*w.kit, w.guid, world, unitOf, now, w.held, w.spellId, w.key);
        if (w.held) {
            auto& into = w.key != 0 ? m_held[{w.guid, w.key}].models : m_precast[w.guid];
            std::ranges::copy(placed, std::back_inserter(into));
        }
        return true;
    });
}

void SpellVisuals::update(std::span<const client::SpellEvent> events, ModelHost& world, const CastingOf& casting,
                          const UnitOf& unitOf, std::uint32_t now) {
    for (const auto& e : events) {
        switch (e.kind) {
        case client::SpellEvent::Kind::Start: castStarted(e, world, unitOf, now); break;
        case client::SpellEvent::Kind::Go: castWent(e, world, unitOf, now); break;
        case client::SpellEvent::Kind::Failed:
        case client::SpellEvent::Kind::Interrupted: endPrecast(e.caster, world); break;
        // A channel's visuals (the kits of SpellVisual's channel column) are not drawn yet.
        case client::SpellEvent::Kind::ChannelStart:
        case client::SpellEvent::Kind::ChannelUpdate:
        case client::SpellEvent::Kind::ChannelStop:
        case client::SpellEvent::Kind::Delayed: break;
        }
    }
    placeWaiting(world, casting, unitOf, now);
    // A cast that is gone without a word (its caster went out of range): its precast goes too.
    for (auto it = m_precast.begin(); it != m_precast.end();) {
        const auto caster = (it++)->first;
        if (!casting(caster)) {
            endPrecast(caster, world);
        }
    }

    releaseMissiles(world, unitOf, now);
    flyMissiles(world, unitOf, now);

    std::erase_if(m_effects, [&](const Timed& t) {
        if (now < t.until) {
            return false;
        }
        world.removeUnit(t.unit);
        return true;
    });
    std::erase_if(m_animations, [&](const auto& a) { return a.second.until != 0 && now >= a.second.until; });
}

// orig: 0x00606970 with 0x006004B0 and 0x005FE6C0. Per direction the strongest shake whose time (since its start,
// plus its phase) is within its duration and whose source is within 80 yards of the eye; past 9 yards its amplitude
// is scaled by 0.7^((d - 9) / 9). Its offset is sin(2 pi f t) * amplitude (type 1: times exp(-t * coefficient)) along
// the facing (0), across it (1) or up (2).
glm::vec3 SpellVisuals::cameraShake(const glm::dvec3& eye, float facing, std::uint32_t now) {
    constexpr double kNear = 9.0;
    constexpr double kFar = 80.0;
    constexpr double kFalloff = 0.7;
    std::erase_if(m_cameraShakes,
                  [&](const ActiveShake& a) { return (now - a.start) / 1000.0 + a.shake.phase >= a.shake.duration; });
    std::array<const ActiveShake*, 3> strongest{};
    std::array<double, 3> amplitude{};
    for (const auto& a : m_cameraShakes) {
        if (a.shake.direction > 2) {
            continue;
        }
        const double d = glm::length(eye - a.at);
        if (d > kFar) {
            continue;
        }
        double amp = a.shake.amplitude;
        if (d > kNear) {
            amp *= std::pow(kFalloff, (d - kNear) / kNear);
        }
        if (amp > amplitude.at(a.shake.direction)) {
            amplitude.at(a.shake.direction) = amp;
            strongest.at(a.shake.direction) = &a;
        }
    }
    glm::vec3 offset(0.0f);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const auto* a = strongest.at(axis);
        if (a == nullptr) {
            continue;
        }
        const double t = (now - a->start) / 1000.0 + a->shake.phase;
        double v = std::sin(a->shake.frequency * t * 2.0 * std::numbers::pi) * amplitude.at(axis);
        if (a->shake.type == 1) {
            v *= std::exp(-t * a->shake.coefficient);
        }
        const auto f = static_cast<float>(v);
        if (axis == 0) {
            offset += glm::vec3(std::cos(facing), std::sin(facing), 0.0f) * f;
        } else if (axis == 1) {
            offset += glm::vec3(-std::sin(facing), std::cos(facing), 0.0f) * f;
        } else {
            offset.z += f;
        }
    }
    return offset;
}

// orig: 0x007265C0, per CharProc in order. Here: 1 (a colour node, the spell's older ones dropped first, 0x007178E0),
// 6 (the light override over the spell's cast time, 0x007FA450), 11 (the unit's animation held at param0 seconds for
// as long as a held kit lasts, 0x006F80B0; the client's mount too, not here), 13 (a colour flash: param2 s held, param1
// s fading), 15 (CGUnit_C_FadeToAlphaTimed: round(display alpha x param0) - 0 or 1 - over 500 ms, held param3 ms,
// back over param2 ms). Case 14 is AuraFades' (state kits) and not repeated here. Not drawn: 0 and 12 (an Effect_C
// beam to the unit's targets, 0x006F8040 -> 0x007FC950), 8 (a weapon swing trail, CSwingTrail "AUSWING" on the
// weapons at +0xB50, coloured param0 | param3 << 24 for param2), 16 (0x006F9670) and 17 (0x006F8650); the other
// types have no case. The client skips 1 and 13 when the unit's +0x964 has flag 0x40 and the spell's kind is 2,
// which is not modelled.
void SpellVisuals::applyProcs(const SpellKitData& k, std::uint64_t guid, std::uint32_t unit, std::uint32_t spellId,
                              std::uint32_t key, ModelHost& world, std::uint32_t now) {
    constexpr float kMs = 1000.0f; // 0x009EA080
    const auto rgb = [](float p) { return static_cast<std::uint32_t>(std::lround(p)) & 0xFFFFFFu; };
    for (const auto& proc : k.procs) {
        const auto& p = proc.param;
        switch (proc.type) {
        case 1: {
            auto& nodes = m_colors[guid].nodes;
            std::erase_if(nodes, [&](const auto& n) { return n.first == spellId; });
            nodes.insert(nodes.begin(), {spellId, rgb(p[0])});
            break;
        }
        case 6: {
            const auto* v = visual(spellId);
            const auto cast = v != nullptr ? v->castTimeMs : 0u;
            constexpr std::uint32_t kTail = 100;
            m_lightTint = LightTint{
                .color = rgb(p[0]),
                .start = now,
                .full = now + static_cast<std::uint32_t>(std::lround(static_cast<float>(cast) * p[1])),
                .holdEnd = now + cast,
                .end = now + cast + kTail,
            };
            break;
        }
        case 11:
            if (key != 0) {
                world.freezeUnitAnimation(unit, true,
                                          p[0] > 0.0f ? std::optional(static_cast<double>(p[0] * kMs)) : std::nullopt);
                m_held[{guid, key}].frozenUnit = unit;
            }
            break;
        case 13:
            m_colors[guid].flash = Flash{
                .start = now,
                .color = rgb(p[0]),
                .holdMs = static_cast<std::uint32_t>(std::lround(std::max(0.0f, p[2] * kMs))),
                .fadeMs = static_cast<std::uint32_t>(std::lround(std::max(0.0f, p[1] * kMs))),
            };
            break;
        case 15:
            if (m_timedFade) {
                m_timedFade(guid, p[0], 500, static_cast<std::int32_t>(std::lround(p[3])),
                            static_cast<std::int32_t>(std::lround(p[2])), now);
            }
            break;
        default: break;
        }
    }
}

std::optional<std::uint16_t> SpellVisuals::stateKitAnimation(std::uint64_t guid) const {
    const auto it = m_stateAnimations.find(guid);
    return it != m_stateAnimations.end() ? std::optional(it->second.second) : std::nullopt;
}

void SpellVisuals::stopHeld(std::uint64_t guid, std::uint32_t key, ModelHost& world) {
    if (const auto s = m_stateAnimations.find(guid); s != m_stateAnimations.end() && s->second.first == key) {
        m_stateAnimations.erase(s);
    }
    const auto it = m_held.find({guid, key});
    if (it == m_held.end()) {
        return;
    }
    for (const auto id : it->second.models) {
        world.removeUnit(id);
    }
    if (it->second.frozenUnit != 0) {
        world.freezeUnitAnimation(it->second.frozenUnit, false, std::nullopt);
    }
    m_held.erase(it);
}

void SpellVisuals::auraKit(std::uint64_t guid, std::uint32_t spellId, bool applied, ModelHost& world,
                           const UnitOf& unitOf, std::uint32_t now) {
    const auto* v = visual(spellId);
    if (v == nullptr) {
        return;
    }
    if (applied) {
        // orig: 0x00724820 plays StateKit as kit type 2: held on the unit while the aura lasts.
        if (const auto* k = kit(v->stateKit)) {
            log::debug("spell visuals: {:#x} holds spell {}'s state kit {} ({} models)", guid, spellId, v->stateKit,
                       k->effects.size() + k->weaponEffects.size() + (k->worldEffect.empty() ? 0 : 1));
            stopHeld(guid, spellId, world);
            m_held[{guid, spellId}].spellId = spellId;
            startKit(*k, guid, world, unitOf, now, true, spellId, spellId);
            if ((v->flags & kVisualAuraStateKit) != 0) {
                auto& gate = m_auraStates[guid];
                if (std::ranges::find(gate.auras, spellId) == gate.auras.end()) {
                    gate.auras.push_back(spellId);
                }
                auraStateKits(guid, true, true, m_sheathedIdle ? m_sheathedIdle(guid) : false, world, unitOf, now);
            }
        }
        return;
    }
    if (const auto g = m_auraStates.find(guid); g != m_auraStates.end()) {
        std::erase(g->second.auras, spellId);
    }
    // orig: 0x0071E930: the spell's colour nodes go, its effects stop (0x00743B40), StateDoneKit plays (kit type 8).
    if (const auto c = m_colors.find(guid); c != m_colors.end()) {
        std::erase_if(c->second.nodes, [&](const auto& n) { return n.first == spellId; });
    }
    stopHeld(guid, spellId, world);
    if (const auto* k = kit(v->stateDoneKit)) {
        startKit(*k, guid, world, unitOf, now, false, spellId);
    }
}

void SpellVisuals::auraStateKits(std::uint64_t guid, bool show, bool force, bool sheathedIdle, ModelHost& world,
                                 const UnitOf& unitOf, std::uint32_t now) {
    auto& gate = m_auraStates[guid];
    show = show && gate.allowed && sheathedIdle;
    if (!force && (show == gate.shown || gate.auras.empty())) {
        return;
    }
    if (!show) {
        gate.shown = false;
        for (const auto spellId : gate.auras) {
            stopHeld(guid, spellId, world);
        }
        return;
    }
    for (const auto spellId : gate.auras) {
        const auto* v = visual(spellId);
        const auto* k = v != nullptr ? kit(v->stateKit) : nullptr;
        if (k == nullptr) {
            continue;
        }
        if (!gate.shown) {
            log::debug("spell visuals: {:#x} shows spell {}'s aura state kit {}", guid, spellId, v->stateKit);
            stopHeld(guid, spellId, world);
            m_held[{guid, spellId}].spellId = spellId;
            startKit(*k, guid, world, unitOf, now, true, spellId, spellId);
            gate.shown = true;
        }
    }
}

void SpellVisuals::allowAuraStateKits(std::uint64_t guid, bool allowed, bool sheathedIdle, ModelHost& world,
                                      const UnitOf& unitOf, std::uint32_t now) {
    auto& gate = m_auraStates[guid];
    if (gate.allowed == allowed) {
        return;
    }
    gate.allowed = allowed;
    auraStateKits(guid, allowed, false, sheathedIdle, world, unitOf, now);
}

void SpellVisuals::channelKit(std::uint64_t guid, std::uint32_t spellId, ModelHost& world, const UnitOf& unitOf,
                              std::uint32_t now) {
    if (const auto it = m_held.find({guid, kHeldChannel}); it != m_held.end() && it->second.spellId == spellId) {
        return;
    }
    stopHeld(guid, kHeldChannel, world);
    const auto* v = spellId != 0 ? visual(spellId) : nullptr;
    const auto* k = v != nullptr ? kit(v->channelKit) : nullptr;
    if (k == nullptr) {
        return;
    }
    m_held[{guid, kHeldChannel}].spellId = spellId;
    startKit(*k, guid, world, unitOf, now, true, spellId, kHeldChannel);
}

// orig: 0x00720DB0 with 0x0071A9A0: the flash holds its colour, then CImVector_Fade(255 (1 - t / fade)) from white
// towards it; past it, the newest colour node (CharProc 1), else white.
glm::vec3 SpellVisuals::unitColor(std::uint64_t guid, std::uint32_t now) {
    const auto it = m_colors.find(guid);
    if (it == m_colors.end()) {
        return glm::vec3(1.0f);
    }
    const auto toVec = [](std::uint32_t c) {
        return glm::vec3(static_cast<float>((c >> 16) & 0xFFu), static_cast<float>((c >> 8) & 0xFFu),
                         static_cast<float>(c & 0xFFu));
    };
    auto& colors = it->second;
    if (colors.flash) {
        const auto& f = *colors.flash;
        const auto since = now - f.start;
        if (since < f.holdMs) {
            return toVec(f.color) / 255.0f;
        }
        if (since - f.holdMs < f.fadeMs) {
            const auto weight = static_cast<int>(
                std::lround((1.0f - static_cast<float>(since - f.holdMs) / static_cast<float>(f.fadeMs)) * 255.0f));
            const glm::vec3 white(255.0f);
            return (white + glm::floor((toVec(f.color) - white) * static_cast<float>(weight) / 256.0f)) / 255.0f;
        }
        colors.flash.reset();
    }
    return colors.nodes.empty() ? glm::vec3(1.0f) : toVec(colors.nodes.front().second) / 255.0f;
}

// orig: 0x007F9E10: rising from the start to `full`, whole until `holdEnd`, falling until `end`, then gone.
std::optional<std::pair<glm::vec3, std::uint8_t>> SpellVisuals::lightOverride(std::uint32_t now) {
    if (!m_lightTint) {
        return std::nullopt;
    }
    const auto& t = *m_lightTint;
    float f = 0.0f;
    if (now < t.full) {
        f = t.full > t.start ? static_cast<float>(now - t.start) / static_cast<float>(t.full - t.start) : 0.0f;
    } else if (now < t.holdEnd) {
        f = 1.0f;
    } else if (now < t.end) {
        f = 1.0f - static_cast<float>(now - t.holdEnd) / static_cast<float>(t.end - t.holdEnd);
    } else {
        m_lightTint.reset();
        return std::nullopt;
    }
    const glm::vec3 color(static_cast<float>((t.color >> 16) & 0xFFu) / 255.0f,
                          static_cast<float>((t.color >> 8) & 0xFFu) / 255.0f,
                          static_cast<float>(t.color & 0xFFu) / 255.0f);
    return std::pair{color, static_cast<std::uint8_t>(std::lround(std::clamp(f, 0.0f, 1.0f) * 255.0f))};
}

std::optional<std::pair<std::uint16_t, bool>> SpellVisuals::animationOf(std::uint64_t guid, std::uint32_t now) const {
    const auto it = m_animations.find(guid);
    if (it == m_animations.end() || it->second.upper || (it->second.until != 0 && now >= it->second.until)) {
        return std::nullopt;
    }
    return std::pair{it->second.id, it->second.loop};
}

bool SpellVisuals::animationKeepsWeapons(std::uint64_t guid, std::uint16_t animation, std::uint32_t now) const {
    const auto it = m_animations.find(guid);
    return it != m_animations.end() && (it->second.until == 0 || now < it->second.until) &&
           it->second.id == animation && it->second.keepWeapons;
}

void SpellVisuals::clear() {
    m_effects.clear();
    m_precast.clear();
    m_animations.clear();
    m_missiles.clear();
    m_queued.clear();
    m_waiting.clear();
    m_waitingAreas.clear();
    m_cameraShakes.clear();
    m_held.clear();
    m_colors.clear();
    m_auraStates.clear();
    m_stateAnimations.clear();
    m_lightTint.reset();
}

} // namespace ow::app
