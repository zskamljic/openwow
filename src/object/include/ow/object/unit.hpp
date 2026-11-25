#pragma once

// What every part of the client asks of a unit's fields, answered once: the HUD, the presenter, the
// spell checks and the session's own life state used to each have a copy, and they disagreed.

#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"

#include <cstdint>

namespace ow::object {

// UNIT_DYNAMIC_FLAGS 0x20: the server's "show this unit dead" (Feign Death sets it on a live unit).
inline constexpr std::uint32_t kDynamicFlagDead = 0x20;

// A creature or a player: the objects that have unit fields.
inline bool isUnit(const Object& o) { return o.type() == ObjectTypeId::Unit || o.type() == ObjectTypeId::Player; }

// Dead as the client shows it: no health, or the dead dynamic flag on anyone but `self` (we know we
// only feign). The client also sees through it for its pet and group members (0x0052D310); there are
// no groups here yet. orig: Script_UnitIsDead @ 0x0060F480 -> 0x00512A30.
inline bool isDead(const Object& o, std::uint64_t self = 0) {
    if (static_cast<std::int32_t>(o.u32(net::uf::UNIT_FIELD_HEALTH)) <= 0) {
        return true;
    }
    return (o.u32(net::uf::UNIT_DYNAMIC_FLAGS) & kDynamicFlagDead) != 0 && o.guid() != self;
}

// UNIT_FIELD_BYTES_1 byte 2, the visibility flags (orig: unit fields +0x112): 0x02 the stealth's creep
// (AzerothCore's UNIT_VIS_FLAGS_CREEP; StealthWalk/StealthStand, 0x00717050 and 0x0071E340), 0x04 untrackable.
inline constexpr std::uint8_t kVisFlagCreep = 0x02, kVisFlagUntrackable = 0x04;
inline bool isCreeping(const Object& o) { return (o.byte(net::uf::UNIT_FIELD_BYTES_1, 2) & kVisFlagCreep) != 0; }

} // namespace ow::object
