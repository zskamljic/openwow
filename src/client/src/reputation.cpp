// Session: the reputation packets after login (docs/protocol/login-state.md "Faction standings").
//
// The client keeps a 16-byte record per reputation index (0x00C22B70: Faction.dbc id, flags, base, standing). A
// standing change can move the rank (0x005D0600) and the at-war flag; either changes our reaction to the units of
// that faction, so the client runs 0x0071F8F0 on our player, which asks the quest givers again (T-0457).

#include "ow/client/session.hpp"
#include "ow/net/login_state.hpp"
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

// Below this rank (2 unfriendly) the standing handler sets at war.
constexpr int kRankUnfriendly = 2;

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
// The visible-faction list it also rebuilds is not kept (no reputation frame yet, T-0466).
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

// orig: NetClient_HandleSetFactionStanding 0x005D20A0. Per entry: the standing, the visible bit for a faction
// neither visible nor hidden (0x005D08D0), at war below unfriendly and peace once the rank rises; a changed at-war
// bit or rank changes our reaction (0x0071F8F0 on our player, once after the entries). Not here: the
// "Reputation with %s increased" and "You are now %s with %s" messages (0x0050B8C0, 0x0050BA10), the visible list
// (0x005D1880), QuestLog_Rebuild, the rank-up effect, UPDATE_FACTION (0x16A): no reputation frame yet (T-0466).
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
    bool reactionChanged = false;
    for (const auto& change : packet->changes) {
        auto& record = m_loginState.factionStandings.at(change.index);
        std::uint8_t flags = record.flags;
        const int oldRank = reputationRank(change.index);
        record.standing = change.standing;
        const int newRank = reputationRank(change.index);
        if ((flags & (kFactionVisible | kFactionHidden)) == 0) {
            flags |= kFactionVisible;
        }
        if (newRank < kRankUnfriendly) {
            flags |= kFactionAtWar;
        } else if (oldRank < newRank) {
            flags &= static_cast<std::uint8_t>(~kFactionAtWar);
        }
        if (((flags ^ record.flags) & kFactionAtWar) != 0 || newRank != oldRank) {
            reactionChanged = true;
        }
        record.flags = flags;
    }
    if (reactionChanged && m_objects.find(playerGuid()) != nullptr) {
        unitReactionChanged(playerGuid());
    }
}

// orig: NetClient_HandleSetFactionAtWar 0x005D0850: the packet's bit 0x2 sets or clears the at-war flag, then our
// reaction changes whatever it was (0x0071F8F0 on our player). Its UPDATE_FACTION (0x16A) is not sent (T-0466).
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
    if (m_objects.find(playerGuid()) != nullptr) {
        unitReactionChanged(playerGuid());
    }
}

} // namespace ow::client
