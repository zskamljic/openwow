// Session: the party table and the reaction refresh the original does when it changes
// (docs/protocol/group.md). 0x006D8870 clears the four slots, adds the members from SMSG_GROUP_LIST and
// calls 0x0052D410; 0x0052D6E0 and 0x0052D410 call CGUnit_C_OnReactionChanged (our unitReactionChanged)
// at the points that make the quest givers ask again.

#include "ow/client/session.hpp"

#include "ow/core/log.hpp"
#include "ow/net/group.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::client {

namespace opcode = net::opcode;

namespace {

constexpr std::uint32_t kDedupeWindowMs = 60'000;

bool hasGuid(const std::array<net::PartyMember, Session::kPartySlots>& party, std::uint64_t guid) {
    return std::ranges::any_of(party, [guid](const net::PartyMember& member) { return member.guid == guid; });
}

} // namespace

std::size_t Session::partyCount() const {
    return static_cast<std::size_t>(
        std::ranges::count_if(m_party, [](const net::PartyMember& m) { return !m.empty(); }));
}

const net::PartyMember* Session::partyMember(std::uint64_t guid) const {
    if (guid == 0) {
        return nullptr;
    }
    const auto* const it = std::ranges::find_if(m_party, [guid](const net::PartyMember& m) { return m.guid == guid; });
    return it != m_party.end() ? &*it : nullptr;
}

// orig: Party_IsSelfOrMember 0x0052D310, extended by the raid walk 0x005726F0. The four slots are all openwow
// keeps of either group; their charmed/summoned units are followed in isGroupMember(Object).
bool Session::isGroupMember(std::uint64_t guid) const {
    // Party_IsMember (0x0052C680) / Party_IsSelfOrMember (0x0052D310): our own guid always counts, with or
    // without a group; the name-colour caller adds g_partyOldMemberCount itself.
    return guid != 0 && (guid == playerGuid() || partyMember(guid) != nullptr);
}

bool Session::isGroupMember(const object::Object& unit) const {
    namespace uf = net::uf;
    std::uint64_t guid = unit.guid();
    for (int hop = 0; hop < 2; ++hop) {
        if (isGroupMember(guid)) {
            return true;
        }
        const auto* const o = m_objects.find(guid);
        if (o == nullptr) {
            return false;
        }
        guid = o->u64(uf::UNIT_FIELD_CHARMEDBY);
        if (guid == 0) {
            guid = o->u64(uf::UNIT_FIELD_CREATEDBY);
        }
        if (guid == 0) {
            return false;
        }
    }
    return isGroupMember(guid);
}

// orig: 0x0052D6E0. `notify` is its param_1: the leave result passes 1, a group list passes 0 and signals
// PARTY_MEMBERS_CHANGED itself after applying the new members.
void Session::clearParty(bool notify) {
    for (net::PartyMember& member : m_party) {
        if (member.guid == 0) {
            continue;
        }
        if (m_objects.find(member.guid) != nullptr) {
            unitReactionChanged(member.guid); // CGUnit_C_OnReactionChanged(1) at 0x0052D5F2
        }
        member = {};
    }
    // 0x0052D614 refreshes our player even when there were no slots to clear: that is the 0x417 a first
    // group list sends before it adds anyone.
    if (m_objects.find(playerGuid()) != nullptr) {
        unitReactionChanged(playerGuid());
    }
    m_partyLeader = 0;
    m_partyLootMaster = 0;
    m_partyLootMethod = 3;
    m_partyLootThreshold = 2;
    m_partyRole = 0;
    m_groupListGuid = 0;
    m_groupListCounter = 0;
    m_groupListAt = 0;
    m_groupListWasRaid = false;
    if (notify) {
        m_groupEvents.push_back(net::GroupEvent::MembersChanged);
        m_groupEvents.push_back(net::GroupEvent::RolesAssigned);
    }
}

void Session::queuePartyError(std::string_view key, std::string_view arg, std::uint8_t kind, std::uint32_t now) {
    if (key.empty()) {
        return;
    }
    ChatLine line;
    line.type = net::ChatType::Notification;
    line.text = key;
    line.at = now;
    line.notification = true;
    line.origin = ChatLine::Origin::ChatError;
    line.notice = key;
    line.noticeArg = arg;
    // GameError_Show's table entry +4: 0 is a CHAT_MSG_SYSTEM line, 1 UI_INFO_MESSAGE, 2 UI_ERROR_MESSAGE.
    line.errorInChat = kind == 0;
    line.infoMessage = kind == 1;
    m_chatLines.push_back(std::move(line));
}

bool Session::groupListDuplicate(const net::GroupList& list, std::uint32_t now) const {
    return list.groupGuid != 0 && list.counter != 0 && !m_groupListWasRaid && list.groupGuid == m_groupListGuid &&
           now >= m_groupListAt && now - m_groupListAt < kDedupeWindowMs && list.counter <= m_groupListCounter;
}

std::size_t Session::addGroupListMembers(const net::GroupList& list, std::size_t oldCount) {
    std::size_t added = 0;
    for (const net::PartyMember& from : list.members) {
        if (added == kPartySlots || from.guid == 0 || hasGuid(m_party, from.guid)) {
            continue;
        }
        net::PartyMember& member =
            *std::ranges::find_if(m_party, [](const net::PartyMember& slot) { return slot.guid == 0; });
        member = from;
        ++added;

        // The name in the packet is the party frame's, before SMSG_NAME_QUERY_RESPONSE; do not replace a
        // fuller answer we already have.
        if (!m_playerNames.contains(from.guid)) {
            net::PlayerName name;
            name.guid = from.guid;
            name.found = true;
            name.name = from.name;
            m_playerNames.emplace(from.guid, std::move(name));
        }

        const bool hasObject = m_objects.find(from.guid) != nullptr;
        if (!hasObject) {
            // 0x0052D484: no object and no saved stats -> ask the server for them.
            send(opcode::CMSG_PARTY_MEMBER_STATS_QUERY, net::buildPartyMemberStatsQuery(from.guid));
        } else {
            unitReactionChanged(from.guid); // CGUnit_C_OnReactionChanged(1) at 0x0052D501
        }
        if (oldCount == 0) {
            // 0x0052D5E7: this check is after the object branch, so the first group list refreshes our player
            // even for a member we had to ask about. The original capture's first 0x7D sends 0x417, 0x27F, 0x417.
            unitReactionChanged(playerGuid());
        }
        if (!from.online()) {
            m_groupTargetClears.push_back(from.guid); // GameUI_ClearTarget at 0x0052D514
        }
    }
    return added;
}

void Session::applyGroupListSettings(const net::GroupList& list, std::size_t added, std::size_t oldCount,
                                     std::uint64_t oldLeader, std::uint8_t oldRole, std::uint8_t oldMethod,
                                     std::uint64_t oldMaster, std::uint8_t oldThreshold) {
    m_partyLeader = list.leaderGuid;
    m_partyRole = list.headerRole;
    if (added == 0) {
        m_partyLootMethod = 3;
        m_partyLootMaster = 0;
        m_partyLootThreshold = 2;
    } else {
        m_partyLootMethod = list.lootMethod;
        m_partyLootMaster = list.lootMaster;
        m_partyLootThreshold = list.lootThreshold;
    }
    // 0x0052BC80, 0x0052BD90 and 0x00615020's order: leader, loot, members, then roles.
    if (m_partyLeader != oldLeader) {
        m_groupEvents.push_back(net::GroupEvent::LeaderChanged);
    }
    if (m_partyLootMethod != oldMethod || m_partyLootMaster != oldMaster || m_partyLootThreshold != oldThreshold) {
        m_groupEvents.push_back(net::GroupEvent::LootMethodChanged);
    }
    m_groupEvents.push_back(net::GroupEvent::MembersChanged);
    if (m_partyRole != oldRole) {
        m_groupEvents.push_back(net::GroupEvent::RolesAssigned);
    }
    // 0x006D8D42: the first list of a party clears the raid icons. The capture sends this after the
    // two 0x417s and the 0x27F, with a single 0xFF (clear all).
    if (oldCount == 0 && added != 0) {
        const std::array<std::uint8_t, 1> clearIcons{0xFF};
        send(opcode::MSG_RAID_TARGET_UPDATE, clearIcons);
    }
}

// orig: 0x006CF9B0: the member's record is copied (FULL: zeroes), the fields the mask names overwritten, and stored
// back only when the guid is in the group (0x00513C30); status bit 0x20 follows the mask's top bit, 0x100 is kept.
// Not done: the auras, the pet's fields and the events (0x006CBA60 -> 0x006CF740) that read them.
void Session::onPartyMemberStats(const net::WorldPacket& p, std::uint32_t /*now*/) {
    namespace ms = net::member_stat;
    auto update = net::parsePartyMemberStats(p.opcode, p.payload);
    if (!update) {
        parseError(p, "party member stats", update.error());
        return;
    }
    if (partyMember(update->guid) == nullptr) {
        return;
    }
    auto& record = m_partyStats[update->guid];
    if (update->full) {
        record = {};
    }
    const std::uint16_t kept = record.status & 0x100;
    record.guid = update->guid;
    const auto has = [&](std::uint32_t bit) { return (update->mask & bit) != 0; };
    if (has(ms::Status)) {
        record.status = update->status;
    }
    record.status = static_cast<std::uint16_t>((update->mask & 0x80000000U) != 0 ? record.status | ms::StatusFromMask
                                                                                 : record.status & ~ms::StatusFromMask);
    record.status |= kept;
    if (has(ms::Health)) {
        record.health = update->health;
    }
    if (has(ms::MaxHealth)) {
        record.maxHealth = update->maxHealth;
    }
    if (has(ms::PowerType)) {
        record.powerType = update->powerType;
    }
    if (has(ms::Power)) {
        record.power = update->power;
    }
    if (has(ms::MaxPower)) {
        record.maxPower = update->maxPower;
    }
    if (has(ms::Level)) {
        record.level = update->level;
    }
    if (has(ms::Zone)) {
        record.zone = update->zone;
    }
    if (has(ms::Position)) {
        record.x = update->x;
        record.y = update->y;
    }
    if (has(ms::Auras)) {
        // A packet carrying the aura mask replaces every slot of the pair: the handler reads all 64 into a
        // fresh array and copies the pair whole over the member's record (0x006CF9B0).
        record.auraSpells = update->auraSpells;
        record.auraFlags = update->auraFlags;
    }
}

const net::PartyMemberStats* Session::partyMemberStats(std::uint64_t guid) const {
    const auto it = m_partyStats.find(guid);
    return it != m_partyStats.end() && partyMember(guid) != nullptr ? &it->second : nullptr;
}

void Session::onGroupList(const net::WorldPacket& p, std::uint32_t now) {
    const auto list = net::parseGroupList(p.payload);
    if (!list) {
        parseError(p, "group list", list.error());
        return;
    }
    if (list->raid) {
        // The raid table at 0x006D8FF8 is a separate 40-slot structure, not the party table this ticket
        // models. Keep no party state from it rather than misreading the member fields.
        log::debug("session: raid group list ({} members) ignored by the party table", list->members.size());
        return;
    }
    if (groupListDuplicate(*list, now)) {
        return;
    }

    std::array<net::PartyMember, kPartySlots> old{};
    std::ranges::copy(m_party, old.begin());
    const std::uint64_t oldLeader = m_partyLeader;
    const std::uint8_t oldRole = m_partyRole;
    const std::uint8_t oldMethod = m_partyLootMethod;
    const std::uint64_t oldMaster = m_partyLootMaster;
    const std::uint8_t oldThreshold = m_partyLootThreshold;
    const std::size_t oldCount = partyCount();

    clearParty(false);
    const std::size_t added = addGroupListMembers(*list, oldCount);

    // 0x006D8D50: a member of the old party who is not in the new list loses the target.
    for (const net::PartyMember& member : old) {
        if (member.guid != 0 && !hasGuid(m_party, member.guid)) {
            m_groupTargetClears.push_back(member.guid);
        }
    }

    applyGroupListSettings(*list, added, oldCount, oldLeader, oldRole, oldMethod, oldMaster, oldThreshold);

    if (list->groupGuid != 0 && list->counter != 0) {
        m_groupListGuid = list->groupGuid;
        m_groupListCounter = list->counter;
        m_groupListAt = now;
    }
}

void Session::onPartyCommandResult(const net::WorldPacket& p, std::uint32_t now) {
    const auto result = net::parsePartyCommandResult(p.payload);
    if (!result) {
        parseError(p, "party command result", result.error());
        return;
    }
    log::debug("session: party command {} result {} ({})", result->operation, result->result, result->name);
    if (result->result == 0 && result->operation == 2) {
        clearParty(true);
        queuePartyError("ERR_LEFT_GROUP_YOU", {}, 0, now);
        m_groupEvents.push_back(net::GroupEvent::InviteCancel);
        return;
    }
    const net::PartyErrorInfo info = net::partyErrorInfo(result->result, result->operation);
    if (info.key.empty()) {
        if (result->result == 0x1B) {
            m_groupEvents.push_back(net::GroupEvent::InviteCancel); // event 0x29A, no name from the global table
        }
        return;
    }
    std::string arg;
    if (info.name) {
        arg = result->name;
    } else if (info.duration) {
        const std::uint32_t seconds = std::max<std::uint32_t>(result->extra / 1000, 1);
        arg = std::to_string(seconds) + " sec";
    }
    queuePartyError(info.key, arg, info.kind, now);
}

} // namespace ow::client
