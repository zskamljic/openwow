// Session: when the client asks the quest givers for their status again (docs/protocol/quests.md "Who asks").
//
// The original asks from the update-field callbacks of its objects, not from the quest packets: a quest log slot,
// a daily quest, the money or a profession's skill changing sends CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY
// (0x006D50C0); coming back to life or the ghost bit sends it after clearing the givers we can no longer talk to
// (0x006DC5A0); a unit whose reaction to us may have changed asks for its own status again (0x0071F8F0 -> vtable
// +0x50), or, for our own player, refreshes them all.

#include "ow/client/interact.hpp"
#include "ow/client/session.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/quest.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/quest_giver.hpp"
#include "ow/object/skills.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace ow::client {

namespace uf = net::uf;

namespace {

// PLAYER_FLAGS 0x10: a ghost (the server's PLAYER_FLAGS_GHOST); 0x006E0FD0 runs 0x006DF710 when it toggles.
constexpr std::uint32_t kPlayerFlagGhost = 0x10;
// UNIT_FIELD_FLAGS bits 0x80 and 0x100, whose change 0x0073C330 treats as a reaction change.
constexpr std::uint32_t kUnitFlagsReaction = net::unit_flag::ReactionChange;
// The first field of each of the 25 quest log slots (5 fields each): 0x006DF370 is registered on it.
constexpr std::uint16_t kQuestLogSlots = 25, kQuestLogStride = 5;
constexpr std::uint16_t kDailyQuests = 25;
// SkillLine.dbc categories whose value changes ask the givers again (0x006DA4A0): secondary skills, professions.
constexpr std::uint32_t kSkillCategorySecondary = 9, kSkillCategoryProfession = 11;
// UnitReaction 3: neutral. Below it a giver's status is cleared (0x00729F40), and talking needs more (0x00729530).
constexpr int kReactionNeutral = 3;

// UNIT_NPC_FLAGS 0x2000 on a unit (a player too): the flight master test 0x00729F40 and 0x006D51F0 make.
bool isFlightMaster(const object::Object& o) {
    return object::isUnit(o) && (o.u32(uf::UNIT_NPC_FLAGS) & kNpcFlagFlightMaster) != 0;
}

bool isQuestLogSlot(std::uint16_t index) {
    return index >= uf::PLAYER_QUEST_LOG_1_1 && index < uf::PLAYER_QUEST_LOG_1_1 + (kQuestLogSlots * kQuestLogStride) &&
           (index - uf::PLAYER_QUEST_LOG_1_1) % kQuestLogStride == 0;
}

// The value half of a skill slot (its low short; 0x006DA4A0 is registered on it): the slot, else nullopt.
std::optional<std::uint16_t> skillValueSlot(std::uint16_t index) {
    const int offset = index - uf::PLAYER_SKILL_INFO_1_1;
    if (offset < 0 || offset >= object::kSkillSlots * 3 || offset % 3 != 1) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>(offset / 3);
}

// The unit's own callbacks (0x00741D00's): its controller, faction, PvP byte and the flags 0x180 may change its
// reaction to us (0x00728D60, 0x00723680, 0x00724D90, 0x0073C330 -> 0x0071F8F0); a player's duel team too
// (0x006D1B20).
bool reactionField(std::uint16_t index, std::uint32_t old, std::uint32_t value, bool player) {
    return (index >= uf::UNIT_FIELD_CHARMEDBY && index < uf::UNIT_FIELD_SUMMONEDBY + 2) ||
           index == uf::UNIT_FIELD_FACTIONTEMPLATE ||
           (index == uf::UNIT_FIELD_BYTES_2 && ((value ^ old) & 0xFF00) != 0) ||
           (index == uf::UNIT_FIELD_FLAGS && ((value ^ old) & kUnitFlagsReaction) != 0) ||
           (player && index == uf::PLAYER_DUEL_TEAM);
}

// Our player's fields whose callbacks send 0x417 straight away: a quest log slot's quest (0x006DF370), a daily
// quest (0x006D9F20), the money (0x006DA070).
bool queryField(std::uint16_t index) {
    return isQuestLogSlot(index) ||
           (index >= uf::PLAYER_FIELD_DAILY_QUESTS_1 && index < uf::PLAYER_FIELD_DAILY_QUESTS_1 + kDailyQuests) ||
           index == uf::PLAYER_FIELD_COINAGE;
}

} // namespace

void Session::questGiverStatusMultipleQuery() { send(net::opcode::CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY, {}); }

int Session::unitReaction(const object::Object& unit, const object::Object& other) const {
    return m_unitReaction ? m_unitReaction(unit, other) : kReactionNeutral + 1;
}

// The field callbacks a values block runs, in field order. A callback runs for a field whose value changes (the
// server sends a field only when it changed; one sent again unchanged runs nothing here).
Session::QuestGiverTriggers Session::questGiverTriggers(const net::UpdateBlock& block) const {
    QuestGiverTriggers out{.guid = block.guid, .list = {}};
    const auto* o = block.type == net::UpdateType::Values ? m_objects.find(block.guid) : nullptr;
    if (o == nullptr) {
        return out;
    }
    // An item of ours whose count changes (0x00707720, registered on ITEM_FIELD_STACK_COUNT).
    if (o->type() == net::ObjectTypeId::Item || o->type() == net::ObjectTypeId::Container) {
        for (const auto& [index, value] : block.values) {
            if (index == uf::ITEM_FIELD_STACK_COUNT && value != o->u32(index) && ownItem(*o)) {
                out.list.emplace_back(QuestGiverTrigger::ItemCount, o->u32(uf::OBJECT_FIELD_ENTRY));
            }
        }
        return out;
    }
    const bool player = o->type() == net::ObjectTypeId::Player;
    const bool unit = player || o->type() == net::ObjectTypeId::Unit;
    const bool self = block.guid == playerGuid();
    const auto add = [&out](QuestGiverTrigger t, std::uint32_t arg = 0) { out.list.emplace_back(t, arg); };
    for (const auto& [index, value] : block.values) {
        const std::uint32_t old = o->u32(index);
        if (value == old || !unit) {
            continue;
        }
        if (reactionField(index, old, value, player)) {
            add(QuestGiverTrigger::ReactionChanged);
        } else if (index == uf::UNIT_FIELD_HEALTH && self && static_cast<std::int32_t>(old) <= 0 &&
                   static_cast<std::int32_t>(value) > 0) {
            add(QuestGiverTrigger::Refresh);
        } else if (!self) {
            continue;
        } else if (index == uf::PLAYER_FLAGS && ((value ^ old) & kPlayerFlagGhost) != 0) {
            add(QuestGiverTrigger::GhostToggled);
        } else if (queryField(index)) {
            add(QuestGiverTrigger::Query);
        } else if (const auto slot = skillValueSlot(index); slot && ((value ^ old) & 0xFFFF) != 0) {
            add(QuestGiverTrigger::SkillChanged, (static_cast<std::uint32_t>(*slot) << 16) | (old & 0xFFFF));
        }
    }
    return out;
}

void Session::runQuestGiverTriggers(const QuestGiverTriggers& triggers) {
    for (const auto& [trigger, arg] : triggers.list) {
        switch (trigger) {
        case QuestGiverTrigger::Query: questGiverStatusMultipleQuery(); break;
        case QuestGiverTrigger::Refresh: refreshQuestGivers(); break;
        case QuestGiverTrigger::GhostToggled:
            // 0x006DF710: 0x006DC5A0 first, then 0x0071F8F0 on our player, which runs it again (the capture at
            // 797.7 s and 1102 s of 2026-10-11-185601.owpk has the two queries).
            refreshQuestGivers();
            unitReactionChanged(triggers.guid);
            break;
        case QuestGiverTrigger::ReactionChanged: unitReactionChanged(triggers.guid); break;
        case QuestGiverTrigger::ItemCount: questItemChanged(arg); break;
        case QuestGiverTrigger::SkillChanged: {
            // 0x006DA4A0: the slot's value with its bonus (0x0051A250) against the old value; then its skill line's
            // category. The skill-up message and the trainer refresh it also runs are not here.
            const auto* self = m_objects.find(playerGuid());
            const auto slot = static_cast<std::uint16_t>(arg >> 16);
            if (self == nullptr || !m_skillCategory ||
                object::skillValue(*self, slot) == static_cast<int>(arg & 0xFFFF)) {
                break;
            }
            const auto category = m_skillCategory(self->u32(object::skillField(slot)) & 0xFFFF);
            if (category == kSkillCategorySecondary || category == kSkillCategoryProfession) {
                questGiverStatusMultipleQuery();
            }
            break;
        }
        }
    }
}

// orig: CGUnit_C_RequestQuestGiverStatus 0x00729F40 (units, players) and 0x007111A0 (game objects).
void Session::requestQuestGiverStatus(const object::Object& o) {
    const auto* self = m_objects.find(playerGuid());
    if (self == nullptr) {
        return;
    }
    // A unit hostile to us (UnitReaction below 3), or a game object whose reaction is (0x0070EDD0: its creator's,
    // else its faction's, 3 without one), loses its quest and taxi status (+0x90, +0x94).
    if (unitReaction(o, *self) < kReactionNeutral) {
        m_questGiverStatus.erase(o.guid());
        m_taxiNodeStatus.erase(o.guid());
        return;
    }
    // A quest giver (+0x4C) asks for its status, anything else loses it.
    if (object::isQuestGiver(o)) {
        send(net::opcode::CMSG_QUESTGIVER_STATUS_QUERY, net::buildQuestGiverStatusQuery(o.guid()));
    } else {
        m_questGiverStatus.erase(o.guid());
    }
    // A flight master asks for its taxi node (0x006D5130), anything else loses it. 0x007111A0 has no taxi part, and
    // a game object never keeps one.
    if (isFlightMaster(o)) {
        send(net::opcode::CMSG_TAXINODE_STATUS_QUERY, net::buildTaxiNodeStatusQuery(o.guid()));
    } else {
        m_taxiNodeStatus.erase(o.guid());
    }
}

// orig: 0x006DC5A0, which walks the objects with 0x006D51F0 and then sends 0x417.
void Session::refreshQuestGivers() {
    if (const auto* self = m_objects.find(playerGuid()); self != nullptr) {
        m_objects.forEach([&](const object::Object& o) {
            if (o.type() == net::ObjectTypeId::Unit) {
                // A creature we cannot talk to (CGUnit_C_CanInteractAsNpc 0x00729530) loses its statuses; a flight
                // master we can talk to asks for its taxi node (0x006D5130).
                const bool talkable =
                    unitReaction(*self, o) >= kReactionNeutral && unitReaction(o, *self) >= kReactionNeutral;
                if (!canInteractAsNpc(o, talkable)) {
                    m_questGiverStatus.erase(o.guid());
                    m_taxiNodeStatus.erase(o.guid());
                } else if (isFlightMaster(o)) {
                    send(net::opcode::CMSG_TAXINODE_STATUS_QUERY, net::buildTaxiNodeStatusQuery(o.guid()));
                }
            } else if (o.type() == net::ObjectTypeId::GameObject && unitReaction(o, *self) < kReactionNeutral) {
                m_questGiverStatus.erase(o.guid()); // 0x0071F8B0
                m_taxiNodeStatus.erase(o.guid());
            }
        });
    }
    questGiverStatusMultipleQuery();
}

// orig: 0x0071F8F0. Its unit events, the duel walk (0x00718F00) and our player's 0x00718E50 walk are not here.
void Session::unitReactionChanged(std::uint64_t guid) {
    if (guid == playerGuid()) {
        refreshQuestGivers();
        return;
    }
    if (const auto* o = m_objects.find(guid); o != nullptr) {
        requestQuestGiverStatus(*o);
    }
}

bool Session::ownItem(const object::Object& o) const {
    return (o.type() == net::ObjectTypeId::Item || o.type() == net::ObjectTypeId::Container) &&
           o.u64(uf::ITEM_FIELD_OWNER) == playerGuid();
}

// orig: 0x005E1250, over the quest log's quests (the player's PLAYER_QUEST_LOG ids) and their questcache records'
// required items (+0x1C44). The QUEST_LOG_UPDATE it also queues (0x00615020 0x125) is the quest log's.
void Session::questItemChanged(std::uint32_t entry) {
    const auto* self = m_objects.find(playerGuid());
    if (self == nullptr || entry == 0) {
        return;
    }
    for (std::uint16_t slot = 0; slot < kQuestLogSlots; ++slot) {
        const std::uint32_t quest =
            self->u32(static_cast<std::uint16_t>(uf::PLAYER_QUEST_LOG_1_1 + (slot * kQuestLogStride)));
        const auto it = quest != 0 ? m_quests.find(quest) : m_quests.end();
        // Not asked about or no answer yet: 0x0067DE90 without a callback finds nothing either.
        const net::QuestRecord* record = nullptr;
        if (it != m_quests.end()) {
            const std::optional<std::optional<net::QuestRecord>>& cached = it->second;
            if (cached.has_value() && cached->has_value()) {
                record = &**cached;
            }
        }
        if (record != nullptr && std::ranges::contains(record->requiredItems, entry)) {
            questGiverStatusMultipleQuery();
            return;
        }
    }
}

} // namespace ow::client
