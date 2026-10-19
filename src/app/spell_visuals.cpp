#include "spell_visuals.hpp"

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/world/world.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace ow::app {

namespace {

namespace schema = db::schema;

// Which kit field goes on which M2 attachment point: the calls to FUN_00744790 in the kit player
// FUN_00745230, whose first argument is the attachment id. The two weapon effects go through a
// virtual call (vtable +0x100) whose points are not read yet, so they are left out.
constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 9> kKitAttachments{{
    {schema::SpellVisualKit::kHeadEffect, 20},
    {schema::SpellVisualKit::kChestEffect, 34},
    {schema::SpellVisualKit::kBaseEffect, 19},
    {schema::SpellVisualKit::kLeftHandEffect, 21},
    {schema::SpellVisualKit::kRightHandEffect, 22},
    {schema::SpellVisualKit::kBreathEffect, 17},
    {schema::SpellVisualKit::kSpecialEffect0, 23},
    {schema::SpellVisualKit::kSpecialEffect0 + 4, 24},
    {schema::SpellVisualKit::kSpecialEffect0 + 8, 25},
}};

constexpr std::uint32_t kNone = 0xFFFFFFFF; // an unset animation in SpellVisualKit
// How long a kit's model stays when its own animation does not say (and the bounds for when it
// does: some impact models loop for ever).
constexpr std::uint32_t kMinEffectMs = 500, kMaxEffectMs = 3000, kOneShotAnimationMs = 1000;

glm::dvec3 centreOf(const world::UnitBounds& b) {
    return b.position + glm::dvec3(b.axes * ((b.min + b.max) * 0.5f));
}

} // namespace

std::string SpellVisuals::effectModel(std::uint32_t effectNameId) const {
    if (effectNameId == 0) return {};
    const auto names = m_db.table<schema::SpellVisualEffectName>();
    if (!names) return {};
    const auto row = names->get().find(effectNameId);
    return row ? std::string(row->getString(schema::SpellVisualEffectName::kFileName)) : std::string{};
}

const SpellVisuals::Visual* SpellVisuals::visual(std::uint32_t spellId) {
    if (const auto it = m_visuals.find(spellId); it != m_visuals.end()) return it->second ? &*it->second : nullptr;
    auto& slot = m_visuals[spellId];
    const auto [spells, visuals] = [&] {
        auto t = m_db.tables<schema::Spell, schema::SpellVisual>();
        return t ? std::pair{&std::get<0>(*t), &std::get<1>(*t)} : std::pair{nullptr, nullptr};
    }();
    if (!spells) return nullptr;
    const auto spell = spells->find(spellId);
    if (!spell) return nullptr;
    const auto row = visuals->find(spell->getUInt32(schema::Spell::kSpellVisual0));
    if (!row) return nullptr;
    using V = schema::SpellVisual;
    Visual v;
    v.precastKit = row->getUInt32(V::kPrecastKit);
    v.castKit = row->getUInt32(V::kCastKit);
    v.impactKit = row->getUInt32(V::kImpactKit);
    if (row->getUInt32(V::kHasMissile) != 0) v.missileModel = effectModel(row->getUInt32(V::kMissileModel));
    v.speed = spell->getFloat(schema::Spell::kSpeed);
    slot = std::move(v);
    return &*slot;
}

const SpellVisuals::Kit* SpellVisuals::kit(std::uint32_t kitId) {
    if (kitId == 0) return nullptr;
    if (const auto it = m_kits.find(kitId); it != m_kits.end()) return it->second ? &*it->second : nullptr;
    auto& slot = m_kits[kitId];
    const auto kits = m_db.table<schema::SpellVisualKit>();
    if (!kits) return nullptr;
    const auto row = kits->get().find(kitId);
    if (!row) return nullptr;
    Kit k;
    if (const auto a = row->getUInt32(schema::SpellVisualKit::kAnimId); a != kNone && a != 0)
        k.animation = static_cast<std::uint16_t>(a);
    for (const auto& [field, attachment] : kKitAttachments)
        if (auto model = effectModel(row->getUInt32(field)); !model.empty())
            k.effects.emplace_back(attachment, std::move(model));
    k.worldEffect = effectModel(row->getUInt32(schema::SpellVisualKit::kWorldEffect));
    slot = std::move(k);
    return &*slot;
}

std::optional<glm::dvec3> SpellVisuals::chest(std::uint64_t guid, const world::World& world,
                                              const UnitOf& unitOf) const {
    const auto unit = unitOf(guid);
    const auto bounds = unit ? world.unitBounds(unit) : std::nullopt;
    if (!bounds) return std::nullopt;
    return centreOf(*bounds);
}

std::vector<std::uint32_t> SpellVisuals::playKit(const Kit& k, std::uint64_t guid, world::World& world,
                                                 const UnitOf& unitOf, std::uint32_t now, bool held) {
    std::vector<std::uint32_t> placed;
    const auto unit = unitOf(guid);
    if (unit == 0) return placed;
    const auto keep = [&](std::uint32_t id) {
        if (id == 0) return;
        if (held) {
            placed.push_back(id);
            return;
        }
        const auto ms = std::clamp(world.unitAnimationDuration(id), kMinEffectMs, kMaxEffectMs);
        m_effects.push_back({id, now + ms});
    };
    for (const auto& [attachment, model] : k.effects) {
        const auto id = world.attachModel(unit, attachment, model);
        if (id == 0) log::debug("spell visuals: {} not placed on {:#x} (point {})", model, guid, attachment);
        keep(id);
    }
    if (!k.worldEffect.empty()) {
        if (const auto bounds = world.unitBounds(unit)) {
            const auto id = world.addModel(k.worldEffect);
            if (id != 0) world.setUnitTransform(id, bounds->position, 0.0f);
            keep(id);
        }
    }
    if (k.animation) m_animations[guid] = {*k.animation, held, held ? 0 : now + kOneShotAnimationMs};
    return placed;
}

void SpellVisuals::endPrecast(std::uint64_t caster, world::World& world) {
    if (const auto it = m_precast.find(caster); it != m_precast.end()) {
        for (const auto id : it->second) world.removeUnit(id);
        m_precast.erase(it);
    }
    if (const auto it = m_animations.find(caster); it != m_animations.end() && it->second.until == 0)
        m_animations.erase(it);
}

void SpellVisuals::impact(std::uint32_t spellId, std::uint64_t target, world::World& world, const UnitOf& unitOf,
                          std::uint32_t now) {
    const auto* v = visual(spellId);
    if (!v) return;
    if (const auto* k = kit(v->impactKit)) playKit(*k, target, world, unitOf, now, false);
}

void SpellVisuals::update(const client::Session& session, world::World& world, const UnitOf& unitOf,
                          std::uint32_t now) {
    for (const auto& e : session.spellEvents()) {
        switch (e.kind) {
        case client::SpellEvent::Kind::Start: {
            if (e.castTime == 0) break; // an instant: its go follows in the same breath
            endPrecast(e.caster, world);
            const auto* v = visual(e.spellId);
            if (const auto* k = v ? kit(v->precastKit) : nullptr)
                m_precast[e.caster] = playKit(*k, e.caster, world, unitOf, now, true);
            break;
        }
        case client::SpellEvent::Kind::Go: {
            endPrecast(e.caster, world);
            const auto* v = visual(e.spellId);
            if (!v) break;
            if (const auto* k = kit(v->castKit)) playKit(*k, e.caster, world, unitOf, now, false);
            // Who it went to: the units it hit, or its target when the server lists none.
            std::vector<std::uint64_t> targets = e.hits;
            if (targets.empty() && e.target != 0 && e.target != e.caster) targets.push_back(e.target);
            for (const auto target : targets) {
                if (v->missileModel.empty() || v->speed <= 0.0f || target == e.caster) {
                    impact(e.spellId, target, world, unitOf, now);
                    continue;
                }
                const auto from = chest(e.caster, world, unitOf);
                if (!from) continue;
                const auto id = world.addModel(v->missileModel);
                if (id == 0) continue;
                world.setUnitTransform(id, *from, 0.0f);
                m_missiles.push_back({id, e.spellId, target, *from, v->speed, now});
            }
            break;
        }
        case client::SpellEvent::Kind::Failed:
        case client::SpellEvent::Kind::Interrupted: endPrecast(e.caster, world); break;
        }
    }
    // A cast that is gone without a word (its caster went out of range): its precast goes too.
    for (auto it = m_precast.begin(); it != m_precast.end();) {
        const auto caster = (it++)->first;
        if (!session.spells().castOf(caster)) endPrecast(caster, world);
    }

    // The missiles fly straight at their target's chest; a target that is gone takes its missile.
    std::erase_if(m_missiles, [&](Missile& m) {
        const auto to = chest(m.target, world, unitOf);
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
        const glm::quat rotation = glm::angleAxis(facing, glm::vec3(0.0f, 0.0f, 1.0f)) *
                                   glm::angleAxis(-pitch, glm::vec3(0.0f, 1.0f, 0.0f));
        world.setUnitTransform(m.unit, m.position, rotation);
        return false;
    });

    std::erase_if(m_effects, [&](const Timed& t) {
        if (now < t.until) return false;
        world.removeUnit(t.unit);
        return true;
    });
    std::erase_if(m_animations, [&](const auto& a) { return a.second.until != 0 && now >= a.second.until; });
}

std::optional<std::pair<std::uint16_t, bool>> SpellVisuals::animationOf(std::uint64_t guid, std::uint32_t now) const {
    const auto it = m_animations.find(guid);
    if (it == m_animations.end() || (it->second.until != 0 && now >= it->second.until)) return std::nullopt;
    return std::pair{it->second.id, it->second.loop};
}

void SpellVisuals::clear() {
    m_effects.clear();
    m_precast.clear();
    m_animations.clear();
    m_missiles.clear();
}

} // namespace ow::app
