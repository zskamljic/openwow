#pragma once

// Which animation a unit plays for one it is asked to play (T-0529, docs/re/mounts.md "Animation fallback").

#include "ow/core/function_ref.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace ow::db {
class Database;
}

namespace ow::world {

// orig: CGUnit_C_MapAnimation 0x007176F0 over AnimationData.dbc. For the unit's behaviour tier (UNIT_FIELD_BYTES_1
// byte 3, read into +0xB80 at 0x0073FCC0: 0 on the ground, 3 flying): the requested animation's variant for the tier
// (0x00717540), else the next one down its Fallback chain (+0x14, each id once), and when the chain ends the tier's
// Stand (0x00717600); then the same from the parent tier (0x00A349B4: 2 -> 3, the others -> 0). Each candidate counts
// only when the model has it.
class AnimationMap {
public:
    AnimationMap() = default; // no table: every animation maps to itself
    // AnimationData.dbc's rows; an empty map (and a warning) without the table.
    [[nodiscard]] static AnimationMap load(const db::Database& db);

    // The animation to play for `animation` at `tier`; nullopt when the model has none of the candidates (the
    // client's loop would not end on a model without Stand; we stop after the ground tier).
    [[nodiscard]] std::optional<std::uint16_t> map(std::uint16_t animation, std::uint8_t tier,
                                                   core::FunctionRef<bool(std::uint16_t)> has) const;

    // The animation's AnimationData BehaviorID (+0x18), kNoBehavior (0x1FA) without a row (orig:
    // AnimationData_BehaviorId 0x007176B0); an empty map answers the animation itself.
    [[nodiscard]] std::uint32_t behaviorId(std::uint32_t animation) const;
    // The animation's AnimationData WeaponFlags (+8), which FUN_00738180 reads to sheathe or draw the weapons; nullopt
    // without a row (also with no table).
    [[nodiscard]] std::optional<std::uint32_t> weaponFlags(std::uint32_t animation) const;

    struct Row {
        std::uint32_t id = 0, fallback = 0, behaviorId = 0, behaviorTier = 0, weaponFlags = 0;
    };
    // For tests: the rows in table order.
    explicit AnimationMap(std::vector<Row> rows) : m_rows(std::move(rows)) {}

private:
    [[nodiscard]] const Row* find(std::uint32_t id) const;
    [[nodiscard]] std::optional<std::uint32_t> tierVariant(std::uint32_t animation, std::uint32_t tier) const;
    [[nodiscard]] std::optional<std::uint32_t> tierStand(std::uint32_t tier) const;
    std::vector<Row> m_rows;
};

} // namespace ow::world
