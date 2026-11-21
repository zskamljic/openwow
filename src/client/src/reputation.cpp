// Session: the reputation packets after login (docs/protocol/login-state.md "Faction standings").
//
// The client keeps a 16-byte record per reputation index (0x00C22B70: Faction.dbc id, flags, base, standing). A
// standing change can move the rank (0x005D0600) and the at-war flag; either changes our reaction to the units of
// that faction, so the client runs 0x0071F8F0 on our player, which asks the quest givers again (T-0457).

#include "ow/client/session.hpp"
#include "ow/core/bytes.hpp"
#include "ow/net/login_state.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"

#include <cstdint>
#include <format>
#include <optional>

namespace ow::client {

namespace {

namespace uf = net::uf;

// The client's faction flags (the record's +4 byte).
constexpr std::uint8_t kFactionVisible = 0x1;
constexpr std::uint8_t kFactionAtWar = 0x2;
constexpr std::uint8_t kFactionHidden = 0x4; // with 0x1: the two the standing handler tests before it shows one
constexpr std::uint8_t kFactionNoToggle = 0x10;

// Below this rank (2 unfriendly) the standing handler sets at war.
constexpr int kRankUnfriendly = 2;

// CGUnit_C's flags bit 19 (0x005D0A10): while set, the client refuses to end a war with error 0x1C2.
constexpr std::uint32_t kNoAtWarOff = 1U << 19;

// orig: 0x005D0600, base + standing against the thresholds.
int rankOf(std::int32_t total) {
    constexpr std::int32_t kExalted = 42000;
    constexpr std::int32_t kRevered = 21000;
    constexpr std::int32_t kHonored = 9000;
    constexpr std::int32_t kFriendly = 3000;
    constexpr std::int32_t kUnfriendly = -3000;
    constexpr std::int32_t kHostile = -6000;
    if (total >= kExalted) {
        return 7;
    }
    if (total >= kRevered) {
        return 6;
    }
    if (total >= kHonored) {
        return 5;
    }
    if (total >= kFriendly) {
        return 4;
    }
    if (total >= 0) {
        return 3;
    }
    if (total >= kUnfriendly) {
        return 2;
    }
    return total >= kHostile ? 1 : 0;
}

} // namespace

// orig: 0x005D2BC0's base reputations, read from Faction.dbc for our race and class (UNIT_FIELD_BYTES_0 bytes 0 and
// 1). It needs our player, as the client's does. The client keeps a base when no mask matches; the lookup gives 0.
// The visible-faction list it also rebuilds is kept by ui::ReputationState (T-0466).
void Session::computeReputationBases() {
    const auto* self = m_objects.find(playerGuid());
    if (self == nullptr || !m_reputationBase) {
        return;
    }
    const std::uint8_t race = self->byte(uf::UNIT_FIELD_BYTES_0, 0);
    const std::uint8_t cls = self->byte(uf::UNIT_FIELD_BYTES_0, 1);
    for (std::uint32_t index = 0; index < net::kFactionCount; ++index) {
        m_reputationBases.at(index) = m_reputationBase(index, race, cls);
    }
    ++m_reputationVersion; // 0x005D2BC0 rebuilds the visible list as well (0x005D1880)
}

int Session::reputationRank(std::uint32_t index) const {
    if (index >= net::kFactionCount) {
        return 3;
    }
    const std::optional<std::int32_t> base = m_reputationBases.at(index);
    if (!base) {
        return 3; // 0x005D0600 without a Faction.dbc row
    }
    return rankOf(*base + m_loginState.factionStandings.at(index).standing);
}

// NOLINTBEGIN(readability-function-cognitive-complexity) every branch below is one of the client's per-entry
// decisions in NetClient_HandleSetFactionStanding, kept in the original's order (T-0466).
// orig: NetClient_HandleSetFactionStanding 0x005D20A0. Per entry: the standing, the visible bit for a faction
// neither visible nor hidden (0x005D08D0), at war below unfriendly and peace once the rank rises; a changed at-war
// bit or rank changes our reaction (0x0071F8F0 on our player, once after the entries). The chat lines
// (0x0050B8C0, 0x0050BA10), quest-log rebuild, rank-up effect, tutorial bit, UPDATE_FACTION (0x16A),
// visible list and reactions are consumed by the UI (T-0466).
void Session::onSetFactionStanding(const net::WorldPacket& p, std::uint32_t) {
    auto packet = net::parseSetFactionStanding(p.payload);
    if (!packet) {
        parseError(p, "set faction standing", packet.error());
        return;
    }
    if (packet->truncated || packet->refused != 0) {
        parseError(p, "set faction standing",
                   std::format("{} entries refused (index past the table), cut short: {}", packet->refused,
                               packet->truncated));
    }
    FactionStandingNoticePacket notice;
    notice.referBonus = packet->referBonus;
    notice.showIncrease = packet->showIncrease;
    bool reactionChanged = false;
    for (const auto& change : packet->changes) {
        auto& record = m_loginState.factionStandings.at(change.index);
        const std::uint8_t oldFlags = record.flags;
        const std::int32_t oldStanding = record.standing;
        const int oldRank = reputationRank(change.index);
        // 0x005D20A0 picks the delta line before the standing is written: the first visible row uses the
        // numbered form, a hidden row (0x4) uses the generic form, and 0x40 forces one of the two.
        int messageMode = 0;
        if ((oldFlags & 0x40) != 0) {
            messageMode = (oldFlags & kFactionHidden) != 0 ? 2 : 1;
        } else if (notice.changes.empty() && (oldFlags & kFactionHidden) == 0) {
            messageMode = 1;
        }
        record.standing = change.standing;
        const int newRank = reputationRank(change.index);
        std::uint8_t flags = oldFlags;
        bool newlyAdded = false;
        if ((flags & (kFactionVisible | kFactionHidden)) == 0) {
            flags |= kFactionVisible;
            newlyAdded = true; // 0x005D08D0 added this index to the raw list
        }
        if (newRank < kRankUnfriendly) {
            flags |= kFactionAtWar;
        } else if (oldRank < newRank) {
            flags &= static_cast<std::uint8_t>(~kFactionAtWar);
        }
        if (((flags ^ oldFlags) & kFactionAtWar) != 0 || newRank != oldRank) {
            reactionChanged = true;
        }
        record.flags = flags;

        const bool rankChanged = newRank != oldRank;
        if (rankChanged) {
            notice.questLogUpdate = true;
        }
        const bool rankUp = newRank > oldRank;
        const bool rankMessage = rankChanged && (flags & kFactionHidden) == 0 &&
                                 ((flags & 0x8) == 0 || static_cast<std::int8_t>(flags) < 0) && !newlyAdded;
        notice.changes.push_back({
            .index = change.index,
            .delta = change.standing - oldStanding,
            .oldRank = oldRank,
            .newRank = newRank,
            .message = messageMode != 0,
            .generic = messageMode == 2,
            .rankMessage = rankMessage,
            .rankUp = rankUp,
            .newlyAdded = newlyAdded,
        });
        if (rankUp && packet->showIncrease) {
            notice.rankEffect = true;
        }
    }
    // 0x00530840(0xF): a new tutorial bit only when we exist and are above level 9, whether or not the
    // standing packet changed anything.
    if (const auto* self = m_objects.find(playerGuid()); self != nullptr && self->u32(uf::UNIT_FIELD_LEVEL) > 9) {
        auto& word = m_loginState.tutorialFlags.at(0xF / 32);
        const std::uint32_t bit = 1U << (0xF % 32);
        if ((word & bit) == 0) {
            word |= bit;
            notice.tutorialTrigger = true;
        }
    }
    m_factionStandingNotices.push_back(std::move(notice));
    // The client always signals UPDATE_FACTION (0x16A) at the end of the handler.
    ++m_reputationVersion;
    if (reactionChanged && m_objects.find(playerGuid()) != nullptr) {
        unitReactionChanged(playerGuid());
    }
}
// NOLINTEND(readability-function-cognitive-complexity)

// orig: NetClient_HandleSetFactionAtWar 0x005D0850: the packet's bit 0x2 sets or clears the at-war flag, then
// UPDATE_FACTION (0x16A) and our reaction changes whatever it was (0x0071F8F0 on our player).
void Session::onSetFactionAtWar(const net::WorldPacket& p, std::uint32_t) {
    auto packet = net::parseSetFactionAtWar(p.payload);
    if (!packet) {
        parseError(p, "set faction at war", packet.error());
        return;
    }
    auto& flags = m_loginState.factionStandings.at(packet->index).flags;
    if ((packet->flags & kFactionAtWar) != 0) {
        flags |= kFactionAtWar;
    } else {
        flags &= static_cast<std::uint8_t>(~kFactionAtWar);
    }
    ++m_reputationVersion;
    if (m_objects.find(playerGuid()) != nullptr) {
        unitReactionChanged(playerGuid());
    }
}

void Session::setFactionAtWar(std::uint32_t index, bool atWar) {
    if (index >= net::kFactionCount) {
        return;
    }
    auto& flags = m_loginState.factionStandings.at(index).flags;
    const auto* self = m_objects.find(playerGuid());
    // 0x005D0A10: peace needs standing >= unfriendly and no flags-bit-19; a no-toggle faction cannot start a
    // war. The client sets the local bit before sending, and refreshes reactions afterwards.
    if (!atWar && reputationRank(index) < kRankUnfriendly) {
        return;
    }
    if (!atWar && self != nullptr && (self->u32(uf::UNIT_FIELD_FLAGS) & kNoAtWarOff) != 0) {
        return;
    }
    if (atWar && (flags & kFactionNoToggle) != 0) {
        atWar = false;
    }
    if (atWar) {
        flags |= kFactionAtWar;
    } else {
        flags &= static_cast<std::uint8_t>(~kFactionAtWar);
    }
    core::ByteWriter w;
    w.put(index).put(static_cast<std::uint8_t>(atWar ? 1 : 0));
    send(net::opcode::CMSG_SET_FACTION_ATWAR, w.data());
    ++m_reputationVersion;
    if (self != nullptr) {
        unitReactionChanged(playerGuid());
    }
}

void Session::setWatchedFaction(std::int32_t index) {
    const auto* self = m_objects.find(playerGuid());
    if (self == nullptr || self->u32(uf::PLAYER_FIELD_WATCHED_FACTION_INDEX) == static_cast<std::uint32_t>(index)) {
        return; // 0x005D0BA0: no player, or already watching that faction
    }
    core::ByteWriter w;
    w.put(index);
    send(net::opcode::CMSG_SET_WATCHED_FACTION, w.data());
}

void Session::setFactionInactive(std::uint32_t index, bool inactive) {
    if (index >= net::kFactionCount) {
        return;
    }
    auto& flags = m_loginState.factionStandings.at(index).flags;
    if (inactive) {
        flags |= 0x20;
    } else {
        flags &= static_cast<std::uint8_t>(~0x20U);
    }
    core::ByteWriter w;
    w.put(index).put(static_cast<std::uint8_t>(inactive ? 1 : 0));
    send(net::opcode::CMSG_SET_FACTION_INACTIVE, w.data());
    ++m_reputationVersion;
}

} // namespace ow::client
