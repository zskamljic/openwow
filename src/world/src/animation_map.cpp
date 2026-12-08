#include "ow/world/animation_map.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/world/unit_motion.hpp"

#include <array>
#include <bitset>
#include <utility>

namespace ow::world {

namespace {

// orig: 0x00A349B4, the parent of each behaviour tier: 2 (hover) -> 3 (flying), the others -> 0.
constexpr std::array<std::uint8_t, 4> kParentTier{0, 0, 3, 0};
// 0x007176F0's visited array holds 0x1FA ids (its loop stops at an id above 0x1F9).
constexpr std::uint32_t kMaxId = 0x1F9;

} // namespace

AnimationMap AnimationMap::load(const db::Database& db) {
    using A = db::schema::AnimationData;
    const auto table = db.table<A>();
    if (!table) {
        log::warn("animation map: {} (every animation plays as asked)", table.error());
        return {};
    }
    const auto* file = table->get().file();
    std::vector<Row> rows;
    rows.reserve(file->recordCount());
    for (std::uint32_t i = 0; i < file->recordCount(); ++i) {
        const auto r = file->record(i);
        rows.push_back(Row{
            .id = r.getUInt32(A::kId),
            .fallback = r.getUInt32(A::kFallback),
            .behaviorId = r.getUInt32(A::kBehaviorId),
            .behaviorTier = r.getUInt32(A::kBehaviorTier),
            .weaponFlags = r.getUInt32(A::kWeaponFlags),
        });
    }
    return AnimationMap(std::move(rows));
}

// orig: AnimationData_BehaviorId 0x007176B0
std::uint32_t AnimationMap::behaviorId(std::uint32_t animation) const {
    if (m_rows.empty()) {
        return animation;
    }
    const Row* row = find(animation);
    return row != nullptr ? row->behaviorId : kNoBehavior;
}

std::optional<std::uint32_t> AnimationMap::weaponFlags(std::uint32_t animation) const {
    const Row* row = find(animation);
    return row != nullptr ? std::optional(row->weaponFlags) : std::nullopt;
}

const AnimationMap::Row* AnimationMap::find(std::uint32_t id) const {
    if (id < m_rows.size() && m_rows[id].id == id) {
        return &m_rows[id];
    }
    for (const Row& r : m_rows) {
        if (r.id == id) {
            return &r;
        }
    }
    return nullptr;
}

// orig: 0x00717540: on the ground the row at that index when it is its own tier-0 behaviour; an animation that is
// already a tier's (BehaviorTier set) itself; else the row whose BehaviorID is the animation and whose tier is `tier`.
std::optional<std::uint32_t> AnimationMap::tierVariant(std::uint32_t animation, std::uint32_t tier) const {
    if (animation >= m_rows.size()) {
        return std::nullopt;
    }
    if (const Row& at = m_rows[animation]; tier == 0 && at.behaviorId == animation && at.behaviorTier == 0) {
        return at.id;
    }
    if (const Row* row = find(animation); row != nullptr && row->behaviorTier != 0) {
        return animation;
    }
    for (const Row& r : m_rows) {
        if (r.behaviorId == animation && r.behaviorTier == tier) {
            return r.id;
        }
    }
    return std::nullopt;
}

// orig: 0x00717600: the tier's Stand (the row of BehaviorID 0 at that tier; on the ground the first row).
std::optional<std::uint32_t> AnimationMap::tierStand(std::uint32_t tier) const {
    if (m_rows.empty()) {
        return std::nullopt;
    }
    if (tier == 0 && m_rows.front().behaviorId == 0 && m_rows.front().behaviorTier == 0) {
        return m_rows.front().id;
    }
    for (const Row& r : m_rows) {
        if (r.behaviorId == 0 && r.behaviorTier == tier) {
            return r.id;
        }
    }
    return std::nullopt;
}

std::optional<std::uint16_t> AnimationMap::map(std::uint16_t animation, std::uint8_t tier,
                                               core::FunctionRef<bool(std::uint16_t)> has) const {
    if (m_rows.empty()) {
        return has(animation) ? std::optional(animation) : std::nullopt;
    }
    std::uint32_t at = tier < kParentTier.size() ? tier : 0;
    for (int pass = 0; pass < 4; ++pass) {
        std::bitset<kMaxId + 1> visited;
        std::uint32_t current = animation;
        while (true) {
            if (const auto variant = tierVariant(current, at); variant && has(static_cast<std::uint16_t>(*variant))) {
                return static_cast<std::uint16_t>(*variant);
            }
            const Row* row = find(current);
            if (current > kMaxId || visited.test(current) || row == nullptr || row->fallback == current) {
                break;
            }
            visited.set(current);
            current = row->fallback;
        }
        if (const auto stand = tierStand(at); stand && has(static_cast<std::uint16_t>(*stand))) {
            return static_cast<std::uint16_t>(*stand);
        }
        if (at == 0) {
            break; // the client would go round tier 0 for ever
        }
        at = kParentTier.at(at);
    }
    return std::nullopt;
}

} // namespace ow::world
