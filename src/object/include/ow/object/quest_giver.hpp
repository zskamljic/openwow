#pragma once

// Whether an object can carry a quest-giver status (the "!"/"?" over it). The original asks the object
// through its vtable (+0x4C) before it stores a status from SMSG_QUESTGIVER_STATUS(_MULTIPLE).

#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/object/unit.hpp"

#include <cstdint>

namespace ow::object {

// UNIT_NPC_FLAGS bit 0x2: the creature gives or takes quests.
inline constexpr std::uint32_t kNpcFlagQuestGiver = 0x2;
// GAMEOBJECT_BYTES_1 byte 1 is the game object's type; 2 is a quest giver (a chest, a wanted poster).
inline constexpr std::uint8_t kGameObjectTypeQuestGiver = 2;

// orig: CGUnit_C 0x007192C0 (unit and player vtables, slot +0x4C) tests UNIT_NPC_FLAGS & 0x2;
// CGGameObject_C 0x0070F7B0 tests GAMEOBJECT_BYTES_1 byte 1 == 2. Other objects never are.
inline bool isQuestGiver(const Object& o) {
    if (isUnit(o)) {
        return (o.u32(net::uf::UNIT_NPC_FLAGS) & kNpcFlagQuestGiver) != 0;
    }
    if (o.type() == ObjectTypeId::GameObject) {
        return o.byte(net::uf::GAMEOBJECT_BYTES_1, 1) == kGameObjectTypeQuestGiver;
    }
    return false;
}

} // namespace ow::object
