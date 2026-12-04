#pragma once

// What every part of the client asks of a unit's fields, answered once: the HUD, the presenter, the
// spell checks and the session's own life state used to each have a copy, and they disagreed.

#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"

#include <cstdint>

namespace ow::object {

// UNIT_DYNAMIC_FLAGS 0x20: the server's "show this unit dead" (Feign Death sets it on a live unit).
inline constexpr std::uint32_t kDynamicFlagDead = 0x20;

// A creature or a player: the objects that have unit fields.
inline bool isUnit(const Object& o) { return o.type() == ObjectTypeId::Unit || o.type() == ObjectTypeId::Player; }

inline bool isPlayer(const Object& o) { return o.type() == ObjectTypeId::Player; }

// The player behind a unit (orig: CGUnit_C_GetControllingPlayer 0x00718B70): the unit if it is a player,
// else the player behind CHARMEDBY (or CREATEDBY when that is 0), one step further at most. The app's
// target checks and the UI's unit tokens share this one copy over their object stores (T-0496).
inline const Object* controllingPlayer(const ObjectManager& objects, const Object& unit) {
    const auto owner = [&objects](const Object& u) {
        const std::uint64_t guid = u.u64(net::uf::UNIT_FIELD_CHARMEDBY);
        return objects.find(guid != 0 ? guid : u.u64(net::uf::UNIT_FIELD_CREATEDBY));
    };
    const Object* first = &unit;
    if (unit.u64(net::uf::UNIT_FIELD_CHARMEDBY) != 0 || unit.u64(net::uf::UNIT_FIELD_CREATEDBY) != 0) {
        first = owner(unit);
    }
    if (first == nullptr || !isUnit(*first)) {
        return nullptr;
    }
    if (isPlayer(*first)) {
        return first;
    }
    const Object* second = owner(*first);
    return second != nullptr && isPlayer(*second) ? second : nullptr;
}

// Dead as the client shows it: no health, or the dead dynamic flag on anyone but `self` (we know we
// only feign). The client also sees through it for its pet and group members (0x0052D310); there are
// no groups here yet. orig: Script_UnitIsDead @ 0x0060F480 -> 0x00512A30.
inline bool isDead(const Object& o, std::uint64_t self = 0) {
    if (static_cast<std::int32_t>(o.u32(net::uf::UNIT_FIELD_HEALTH)) <= 0) {
        return true;
    }
    return (o.u32(net::uf::UNIT_DYNAMIC_FLAGS) & kDynamicFlagDead) != 0 && o.guid() != self;
}

// A player's ghost: PLAYER_FLAGS 0x10 (the player block's +8, bit 4; UnitIsGhost's 0x0060F580 tests
// the object type and that bit).
inline bool isGhost(const Object& o) {
    return o.type() == net::ObjectTypeId::Player && (o.u32(net::uf::PLAYER_FLAGS) & net::player_flag::Ghost) != 0;
}

// The unit's own dead test, the vfunc behind plenty of client code (GameUI_TabFilter's !IsDead,
// UnitIsDeadOrGhost, the macro [dead] condition): health (the unit field block's +0x48) compared as a
// signed dword <= 0; a player is also dead while it is a ghost. Unlike isDead this ignores the dead
// dynamic flag (Feign Death). orig: CGUnit_C vtable 0x00A34D90 +0x128 = 0x00716490 (SETLE on +0x48),
// overridden by CGPlayer_C 0x00A326C8 +0x128 = 0x006DAC10 (health, else PLAYER_FLAGS bit 4).
inline bool isDeadOrGhost(const Object& o) {
    return static_cast<std::int32_t>(o.u32(net::uf::UNIT_FIELD_HEALTH)) <= 0 || isGhost(o);
}

// UNIT_FIELD_BYTES_1 byte 2, the visibility flags (orig: unit fields +0x112): 0x02 the stealth's creep
// (AzerothCore's UNIT_VIS_FLAGS_CREEP; StealthWalk/StealthStand, 0x00717050 and 0x0071E340), 0x04 untrackable.
inline constexpr std::uint8_t kVisFlagCreep = 0x02, kVisFlagUntrackable = 0x04;
inline bool isCreeping(const Object& o) { return (o.byte(net::uf::UNIT_FIELD_BYTES_1, 2) & kVisFlagCreep) != 0; }

} // namespace ow::object
