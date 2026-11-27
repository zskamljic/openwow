#include "ow/client/interact.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/object/quest_giver.hpp"
#include "ow/object/unit.hpp"

#include <algorithm>

namespace ow::client {

namespace uf = net::uf;

namespace {
constexpr float kMinMeleeRange = 5.0f;          // 0x009EBF34
constexpr float kMeleeRangeBonus = 4.0f / 3.0f; // 0x009F987C
constexpr float kNpcRangeBonus = 4.0f;          // 0x009E8D2C, shared with the sky's shape constant
} // namespace

float lootRange(const object::Object& self, const object::Object& target) {
    // orig: 0x004F5F40 - FLD reach + reach + 4/3, keep 5 when that is larger.
    return std::max(kMinMeleeRange,
                    self.f32(uf::UNIT_FIELD_COMBATREACH) + target.f32(uf::UNIT_FIELD_COMBATREACH) + kMeleeRangeBonus);
}

float npcInteractRange(const object::Object& target) { return target.f32(uf::UNIT_FIELD_COMBATREACH) + kNpcRangeBonus; }

float gameObjectUseRange(const object::Object& gameObject) {
    // The per-type handler is chosen in CGGameObject_C_Ctor 0x00714250 from GAMEOBJECT_BYTES_1's type byte and
    // keeps its reach at +0xC (read by 0x00711470 -> 0x0070FA70). Only the reach values we read from the
    // handlers are named here; an unlisted type has no reach test of its own.
    constexpr float kFive = 5.0f;  // 0x00A33570
    constexpr float kTen = 10.0f;  // 0x00A33578
    constexpr float kThree = 3.0f; // 0x00A3357C
    switch (gameObject.byte(uf::GAMEOBJECT_BYTES_1, 1)) {
    case 2:  // button, 0x007125C0
    case 5:  // trap, 0x007125F0
    case 9:  // 0x007126D0
    case 13: // 0x0070C9A0
    case 14: // 0x0070C510
        return kFive;
    case 4: // chest (herbs, mines), 0x0070C4E0
        return kTen;
    case 7: // 0x0070C6A0
        return kThree;
    default: return 0.0f;
    }
}

bool canInteractAsNpc(const object::Object& target, bool talkable) {
    // orig: 0x00729530 - an NPC (any npc flag) without the no-interact flag, friendly enough or one that allows
    // enemies.
    return target.u32(uf::UNIT_NPC_FLAGS) != 0 && (target.u32(uf::UNIT_FIELD_FLAGS) & kUnitFlagNoNpcInteract) == 0 &&
           (talkable || (target.u32(uf::UNIT_FIELD_FLAGS_2) & kUnitFlag2AllowEnemyInteract) != 0);
}

Interaction unitInteraction(const object::Object& self, const object::Object& target, bool talkable,
                            std::uint8_t questStatus, bool targetInGroup) {
    if (!object::isUnit(target)) {
        return Interaction::None;
    }
    if (static_cast<std::int32_t>(self.u32(uf::UNIT_FIELD_HEALTH)) < 1) {
        return Interaction::None; // dead; the possessed-unit exception (0x006DD060) is not here (interact.hpp)
    }
    const auto health = static_cast<std::int32_t>(target.u32(uf::UNIT_FIELD_HEALTH));
    const std::uint32_t dynamicFlags = target.u32(uf::UNIT_DYNAMIC_FLAGS);
    const std::uint32_t unitFlags = target.u32(uf::UNIT_FIELD_FLAGS);
    if (health < 1 && (dynamicFlags & object::kDynamicFlagDead) == 0) {
        if ((dynamicFlags & kDynamicFlagLootable) != 0) {
            return Interaction::Loot;
        }
        if ((unitFlags & kUnitFlagSkinnable) != 0) {
            return Interaction::Skin;
        }
        return Interaction::None;
    }

    const std::uint32_t npcFlags = target.u32(uf::UNIT_NPC_FLAGS);
    if (!canInteractAsNpc(target, talkable)) {
        return Interaction::Attack;
    }
    // 0x006DDBB0, in its order.
    if ((npcFlags & net::npc_flag::Gossip) != 0) {
        return Interaction::Gossip;
    }
    if (object::isQuestGiver(target) && questStatus != kQuestStatusNone && questStatus != kQuestStatusUnavailable) {
        return Interaction::QuestGiver;
    }
    if ((npcFlags & kNpcFlagFlightMaster) != 0) {
        return Interaction::OtherNpc;
    }
    if ((npcFlags & kNpcFlagVendor) != 0) {
        return Interaction::Vendor;
    }
    if ((npcFlags & kNpcFlagTrainer) != 0) {
        return Interaction::Trainer;
    }
    if ((npcFlags & kNpcFlagsBeforeSpellClick) != 0) {
        return Interaction::OtherNpc;
    }
    // orig 0x0071C570.
    const std::uint32_t flags2 = target.u32(uf::UNIT_FIELD_FLAGS_2);
    if ((npcFlags & kNpcFlagSpellClick) != 0 && (flags2 & kUnitFlag2NoSpellClick) == 0 &&
        ((flags2 & kUnitFlag2SpellClickInGroup) == 0 || targetInGroup)) {
        return Interaction::SpellClick;
    }
    return Interaction::OtherNpc;
}

// orig: CGUnit_C_GetSkinKind @ 0x00715E50 (docs/re/click-to-move.md "Skinning")
std::uint32_t skinKind(std::uint32_t creatureTypeFlags) {
    if ((creatureTypeFlags & 0x100) != 0) {
        return 1;
    }
    if ((creatureTypeFlags & 0x200) != 0) {
        return 2;
    }
    return (creatureTypeFlags & 0x8000) != 0 ? 3 : 0;
}

// orig: CGUnit_C_OnRightClick @ 0x00731260, the skinning branch (docs/re/click-to-move.md "Skinning")
int skinningSkillNeeded(int level) {
    if (level < 11) {
        return 1;
    }
    return level < 20 ? ((level * 5) - 50) * 2 : level * 5;
}

} // namespace ow::client
