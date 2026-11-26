#include "ow/app/spell_visuals.hpp"

#include "ow/client/spells.hpp"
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

constexpr std::uint32_t kNone = 0xFFFFFFFF; // an unset animation in SpellVisualKit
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
    const auto row = visuals->find(spell->getUInt32(schema::Spell::kSpellVisual0));
    if (!row) {
        return nullptr;
    }
    using V = schema::SpellVisual;
    SpellVisualData v;
    v.precastKit = row->getUInt32(V::kPrecastKit);
    v.castKit = row->getUInt32(V::kCastKit);
    v.impactKit = row->getUInt32(V::kImpactKit);
    v.stateKit = row->getUInt32(V::kStateKit);
    // orig: 0x007FE3E0
    using S = schema::Spell;
    if (const auto vision = spell->getUInt32(S::kRequiredAuraVision); vision > 0) {
        v.auraVisionMask = static_cast<std::uint8_t>(1u << ((vision - 1u) & 31u));
    }
    constexpr std::uint32_t kAuraStealthDetect = 17;
    constexpr std::uint32_t kAuraInvisibilityDetect = 19;
    constexpr std::uint32_t kEffects = 3;
    for (std::uint32_t i = 0; i < kEffects; ++i) {
        const auto aura = spell->getUInt32(S::kEffectApplyAuraName0 + (i * 4));
        const auto misc = spell->getInt32(S::kEffectMiscValue0 + (i * 4));
        if (aura == kAuraStealthDetect) {
            v.auraVisionMask |= 0x20u;
        } else if (aura == kAuraInvisibilityDetect && (misc == 0 || misc == 10)) {
            v.auraVisionMask |= 0x40u;
        }
    }
    if (row->getUInt32(V::kHasMissile) != 0) {
        v.missileModel = effectModel(row->getUInt32(V::kMissileModel));
    }
    v.speed = spell->getFloat(schema::Spell::kSpeed);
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
    k.soundId = row->getUInt32(schema::SpellVisualKit::kSoundId);
    constexpr std::uint32_t kProcColor = 1;
    constexpr std::uint32_t kProcAlpha = 14;
    constexpr std::uint32_t kProcs = 4;
    for (std::uint32_t i = 0; i < kProcs; ++i) {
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

bool WorldModelHost::modelReady(const std::string& model) { return m_world.modelReady(model); }

std::uint32_t WorldModelHost::addModel(const std::string& model) { return m_world.addModel(model); }

std::uint32_t WorldModelHost::attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model) {
    return m_world.attachModel(parent, attachmentId, model);
}

void WorldModelHost::removeUnit(std::uint32_t id) { m_world.removeUnit(id); }

void WorldModelHost::setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation) {
    m_world.setUnitTransform(id, position, rotation);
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
    return all;
}

void SpellVisuals::warm(const SpellVisualData& v, ModelHost& world) {
    for (const auto kitId : {v.precastKit, v.castKit, v.impactKit}) {
        if (const auto* k = kit(kitId)) {
            ready(*k, world);
        }
    }
    if (!v.missileModel.empty()) {
        world.modelReady(v.missileModel);
    }
}

void SpellVisuals::startKit(const SpellKitData& k, std::uint64_t guid, ModelHost& world, const UnitOf& unitOf,
                            std::uint32_t now, bool held) {
    if (unitOf(guid) == 0) {
        return;
    }
    if (k.animation) {
        m_animations[guid] = {.id = *k.animation, .loop = held, .until = held ? 0 : now + kOneShotAnimationMs};
    }
    if (!ready(k, world)) {
        m_waiting.push_back({.kit = &k, .guid = guid, .since = now, .held = held});
        return;
    }
    auto placed = playKit(k, guid, world, unitOf, now, held);
    if (held) {
        std::ranges::copy(placed, std::back_inserter(m_precast[guid]));
    }
}

bool SpellVisuals::launchMissile(const SpellVisualData& v, std::uint32_t spellId, std::uint64_t caster,
                                 std::uint64_t target, ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    const auto from = chestOf(caster, world, unitOf);
    if (!from) {
        return false;
    }
    const auto id = world.addModel(v.missileModel);
    if (id == 0) {
        return false;
    }
    world.setUnitTransform(id, *from, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    m_missiles.push_back(
        {.unit = id, .spellId = spellId, .target = target, .position = *from, .speed = v.speed, .last = now});
    return true;
}

std::vector<std::uint32_t> SpellVisuals::playKit(const SpellKitData& k, std::uint64_t guid, ModelHost& world,
                                                 const UnitOf& unitOf, std::uint32_t now, bool held) {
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
    if (!k.worldEffect.empty()) {
        if (const auto centre = chestOf(guid, world, unitOf)) {
            const auto id = world.addModel(k.worldEffect);
            if (id != 0) {
                world.setUnitTransform(id, *centre, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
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
    return placed;
}

void SpellVisuals::endPrecast(std::uint64_t caster, ModelHost& world) {
    std::erase_if(m_waiting, [&](const Waiting& w) { return w.held && w.guid == caster; });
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

void SpellVisuals::impact(std::uint32_t spellId, std::uint64_t target, ModelHost& world, const UnitOf& unitOf,
                          std::uint32_t now) {
    const auto* v = visual(spellId);
    if (v == nullptr) {
        return;
    }
    if (const auto* k = kit(v->impactKit)) {
        startKit(*k, target, world, unitOf, now, false);
    }
}

// The spell's start of the flight from the caster's chest to the target's; a missed model is 0 and
// the impact plays at once. `chestOf` looks the caster's unit up for the start point.
std::optional<glm::dvec3> SpellVisuals::chestOf(std::uint64_t guid, ModelHost& world, const UnitOf& unitOf) {
    const auto unit = unitOf(guid);
    return (unit != 0) ? world.chestOf(unit) : std::nullopt;
}

void SpellVisuals::flyMissiles(ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    // The missiles fly straight at their target's chest; a target that is gone takes its missile.
    std::erase_if(m_missiles, [&](Missile& m) {
        const auto to = chestOf(m.target, world, unitOf);
        if (!to) {
            world.removeUnit(m.unit);
            return true;
        }
        const double step = m.speed * (now - m.last) / 1000.0;
        m.last = now;
        const glm::dvec3 way = *to - m.position;
        const double left = glm::length(way);
        if (left <= step || left < 0.1) {
            world.removeUnit(m.unit);
            impact(m.spellId, m.target, world, unitOf, now);
            return true;
        }
        m.position += way / left * step;
        const auto facing = static_cast<float>(std::atan2(way.y, way.x));
        const auto pitch = static_cast<float>(std::asin(way.z / left));
        const glm::quat rotation =
            glm::angleAxis(facing, glm::vec3(0.0f, 0.0f, 1.0f)) * glm::angleAxis(-pitch, glm::vec3(0.0f, 1.0f, 0.0f));
        world.setUnitTransform(m.unit, m.position, rotation);
        return false;
    });
}

void SpellVisuals::castStarted(const client::SpellEvent& e, ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    if (e.castTime == 0) {
        return; // an instant: its go follows in the same breath
    }
    endPrecast(e.caster, world);
    const auto* v = visual(e.spellId);
    if (v == nullptr) {
        return;
    }
    warm(*v, world); // the cast and impact models are read while it casts
    if (const auto* k = kit(v->precastKit)) {
        startKit(*k, e.caster, world, unitOf, now, true);
    }
}

void SpellVisuals::castWent(const client::SpellEvent& e, ModelHost& world, const UnitOf& unitOf, std::uint32_t now) {
    endPrecast(e.caster, world);
    const auto* v = visual(e.spellId);
    if (v == nullptr) {
        return;
    }
    if (const auto* k = kit(v->castKit)) {
        startKit(*k, e.caster, world, unitOf, now, false);
    }
    // Who it went to: the units it hit, or its target when the server lists none.
    std::vector<std::uint64_t> targets = e.hits;
    if (targets.empty() && e.target != 0 && e.target != e.caster) {
        targets.push_back(e.target);
    }
    for (const auto target : targets) {
        if (v->missileModel.empty() || v->speed <= 0.0f || target == e.caster) {
            impact(e.spellId, target, world, unitOf, now);
            continue;
        }
        if (world.modelReady(v->missileModel)) {
            launchMissile(*v, e.spellId, e.caster, target, world, unitOf, now);
        } else {
            m_waitingMissiles.push_back({.spellId = e.spellId, .caster = e.caster, .target = target, .since = now});
        }
    }
}

// Kits whose models were still being read: placed on the first frame they are ready. A precast
// waits as long as its cast lasts; the others are dropped once they would show after the moment
// they belong to. A missile that waits too long is skipped and the spell lands at once.
void SpellVisuals::placeWaiting(ModelHost& world, const CastingOf& casting, const UnitOf& unitOf, std::uint32_t now) {
    std::erase_if(m_waiting, [&](const Waiting& w) {
        if (w.held ? !casting(w.guid) : now - w.since > kMaxWaitMs) {
            return true;
        }
        if (!ready(*w.kit, world)) {
            return false;
        }
        log::debug("spell visuals: a kit's models were read in {} ms", now - w.since);
        auto placed = playKit(*w.kit, w.guid, world, unitOf, now, w.held);
        if (w.held) {
            std::ranges::copy(placed, std::back_inserter(m_precast[w.guid]));
        }
        return true;
    });
    std::erase_if(m_waitingMissiles, [&](const WaitingMissile& w) {
        const auto* v = visual(w.spellId);
        if (!v) {
            return true;
        }
        if (now - w.since > kMaxWaitMs) {
            impact(w.spellId, w.target, world, unitOf, now);
            return true;
        }
        if (!world.modelReady(v->missileModel)) {
            return false;
        }
        launchMissile(*v, w.spellId, w.caster, w.target, world, unitOf, now);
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

std::optional<std::pair<std::uint16_t, bool>> SpellVisuals::animationOf(std::uint64_t guid, std::uint32_t now) const {
    const auto it = m_animations.find(guid);
    if (it == m_animations.end() || (it->second.until != 0 && now >= it->second.until)) {
        return std::nullopt;
    }
    return std::pair{it->second.id, it->second.loop};
}

void SpellVisuals::clear() {
    m_effects.clear();
    m_precast.clear();
    m_animations.clear();
    m_missiles.clear();
    m_waiting.clear();
    m_waitingMissiles.clear();
}

} // namespace ow::app
