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

bool canInteractAsNpc(const object::Object& target, bool talkable) {
    // orig: 0x00729530 - an NPC (any npc flag) without the no-interact flag, friendly enough or one that allows
    // enemies.
    return target.u32(uf::UNIT_NPC_FLAGS) != 0 && (target.u32(uf::UNIT_FIELD_FLAGS) & kUnitFlagNoNpcInteract) == 0 &&
           (talkable || (target.u32(uf::UNIT_FIELD_FLAGS_2) & kUnitFlag2AllowEnemyInteract) != 0);
}

Interaction unitInteraction(const object::Object& self, const object::Object& target, bool talkable,
                            std::uint8_t questStatus) {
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
    if ((npcFlags & kNpcFlagGossip) != 0) {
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
        (flags2 & kUnitFlag2SpellClickInGroup) == 0) {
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
