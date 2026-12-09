/// @file achievement.cpp
// The achievement packets (AchievementInfo.cpp, registered by 0x005B6DF0): parsed here and queued for the UI, which
// applies them with the DBC tables (ui::AchievementState). docs/re/achievements.md.
#include "ow/net/achievement.hpp"
#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/opcodes.hpp"

#include <ctime>
#include <utility>

namespace ow::client {

namespace opcode = net::opcode;

namespace {

using Kind = net::AchievementPacket::Kind;

void logTruncated(const net::WorldPacket& p, bool truncated) {
    if (truncated) {
        log::warn("session: achievement packet {:#x} read past its end ({} bytes)", p.opcode, p.payload.size());
    }
}

// The time() the client's handlers read (0x0088B821).
net::AchievementPacket packet(Kind kind) {
    net::AchievementPacket q;
    q.kind = kind;
    q.now = std::time(nullptr);
    return q;
}

} // namespace

void Session::addAchievementHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    handlers.emplace(SMSG_ACHIEVEMENT_EARNED, &Session::onAchievementEarned);
    handlers.emplace(SMSG_CRITERIA_UPDATE, &Session::onCriteriaUpdate);
    handlers.emplace(SMSG_RESPOND_INSPECT_ACHIEVEMENTS, &Session::onRespondInspectAchievements);
    handlers.emplace(SMSG_ALL_ACHIEVEMENT_DATA, &Session::onAllAchievementData);
    handlers.emplace(SMSG_CRITERIA_DELETED, &Session::onCriteriaDeleted);
    handlers.emplace(SMSG_ACHIEVEMENT_DELETED, &Session::onAchievementDeleted);
}

// orig: 0x005B1AB0's packet
void Session::queryInspectAchievements(std::uint64_t guid) {
    send(opcode::CMSG_QUERY_INSPECT_ACHIEVEMENTS, net::buildQueryInspectAchievements(guid));
}

// orig: 0x005B3020
void Session::onAchievementEarned(const net::WorldPacket& p, std::uint32_t) {
    auto q = packet(Kind::Earned);
    q.earned = net::parseAchievementEarned(p.payload);
    logTruncated(p, q.earned.truncated);
    m_achievementPackets.push_back(std::move(q));
}

// orig: 0x005B3160
void Session::onCriteriaUpdate(const net::WorldPacket& p, std::uint32_t) {
    auto q = packet(Kind::Criteria);
    const auto u = net::parseCriteriaUpdate(p.payload);
    logTruncated(p, u.truncated);
    q.data.criteria.push_back(u.progress);
    m_achievementPackets.push_back(std::move(q));
}

// orig: 0x005B32F0
void Session::onAllAchievementData(const net::WorldPacket& p, std::uint32_t) {
    auto q = packet(Kind::All);
    q.data = net::parseAllAchievementData(p.payload);
    logTruncated(p, q.data.truncated);
    m_achievementPackets.push_back(std::move(q));
}

// orig: 0x005B34A0
void Session::onRespondInspectAchievements(const net::WorldPacket& p, std::uint32_t) {
    auto q = packet(Kind::Inspect);
    q.data = net::parseRespondInspectAchievements(p.payload);
    logTruncated(p, q.data.truncated);
    m_achievementPackets.push_back(std::move(q));
}

// orig: 0x005B36F0
void Session::onCriteriaDeleted(const net::WorldPacket& p, std::uint32_t) {
    auto q = packet(Kind::CriteriaDeleted);
    q.id = net::parseAchievementU32(p.payload);
    m_achievementPackets.push_back(std::move(q));
}

// orig: 0x005B3610
void Session::onAchievementDeleted(const net::WorldPacket& p, std::uint32_t) {
    auto q = packet(Kind::AchievementDeleted);
    q.id = net::parseAchievementU32(p.payload);
    m_achievementPackets.push_back(std::move(q));
}

} // namespace ow::client
