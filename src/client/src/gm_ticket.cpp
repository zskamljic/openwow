/// @file gm_ticket.cpp
// GM tickets and GM responses (GMTicketInfo.cpp): the requests HelpFrame's functions send and the handler
// 0x005AD240 for the server's answers, plus SMSG_GMTICKET_SYSTEMSTATUS from 0x006E2E90. docs/re/help.md.
#include "ow/net/gm_ticket.hpp"
#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/net/opcodes.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ow::client {

namespace opcode = net::opcode;

namespace {

void logTruncated(const net::WorldPacket& p, bool truncated) {
    if (truncated) {
        log::warn("session: gm packet {:#x} read past its end ({} bytes); taken as the client takes it", p.opcode,
                  p.payload.size());
    }
}

Session::GmEvent gmError(std::string key) {
    Session::GmEvent e;
    e.kind = Session::GmEvent::Kind::Error;
    e.error = std::move(key);
    return e;
}

Session::GmEvent gmEvent(Session::GmEvent::Kind kind) {
    Session::GmEvent e;
    e.kind = kind;
    return e;
}

} // namespace

void Session::addGmTicketHandlers(std::flat_map<std::uint32_t, Handler>& handlers) {
    using namespace opcode;
    handlers.emplace(SMSG_GMTICKET_CREATE, &Session::onGmTicketResult);
    handlers.emplace(SMSG_GMTICKET_UPDATETEXT, &Session::onGmTicketResult);
    handlers.emplace(SMSG_GMTICKET_GETTICKET, &Session::onGmTicketGetTicket);
    handlers.emplace(SMSG_GMTICKET_DELETETICKET, &Session::onGmTicketDeleteTicket);
    handlers.emplace(SMSG_GMTICKET_SYSTEMSTATUS, &Session::onGmTicketSystemStatus);
    handlers.emplace(SMSG_GM_TICKET_STATUS_UPDATE, &Session::onGmTicketStatusUpdate);
    handlers.emplace(SMSG_GMRESPONSE_DB_ERROR, &Session::onGmResponseDbError);
    handlers.emplace(SMSG_GMRESPONSE_RECEIVED, &Session::onGmResponseReceived);
    handlers.emplace(SMSG_GMRESPONSE_STATUS_UPDATE, &Session::onGmResponseStatusUpdate);
}

// orig: 0x005ACBF0
void Session::requestGmTicket() { send(opcode::CMSG_GMTICKET_GETTICKET); }

// orig: 0x005AC8F0's packet; the caller made its checks (the ids, the player, the text: 0x005AC170).
void Session::createGmTicket(const net::Vec3& at, std::string_view text, bool needResponse, bool needMoreHelp,
                             std::span<const net::TicketChatLine> lines) {
    send(opcode::CMSG_GMTICKET_CREATE,
         net::buildGmTicketCreate(mapId(), at.x, at.y, at.z, text, needResponse, needMoreHelp, lines));
}

// orig: 0x005ACB50's packet
void Session::updateGmTicketText(std::string_view text) {
    send(opcode::CMSG_GMTICKET_UPDATETEXT, net::buildGmTicketUpdateText(text));
}

// orig: 0x005ACC60's packet
void Session::deleteGmTicket() { send(opcode::CMSG_GMTICKET_DELETETICKET); }

// orig: 0x005ACCE0's packet
void Session::resolveGmResponse() { send(opcode::CMSG_GMRESPONSE_RESOLVE); }

// orig: GetGMStatus 0x005AD1C0
void Session::requestGmStatus() { send(opcode::CMSG_GMTICKET_SYSTEMSTATUS); }

// orig: 0x005ACF30's packet
void Session::reportGmLag(std::int32_t type, const net::Vec3& at) {
    send(opcode::CMSG_GM_REPORT_LAG, net::buildGmReportLag(type, mapId(), at.x, at.y, at.z));
}

// orig: 0x005AD240, 0x206 and 0x208 (the same switch)
void Session::onGmTicketResult(const net::WorldPacket& p, std::uint32_t) {
    switch (net::parseGmU32(p.payload)) {
    case 1: m_gmEvents.push_back(gmError("ERR_TICKET_ALREADY_EXISTS")); break;
    case 2:
    case 4: requestGmTicket(); break;
    case 3: m_gmEvents.push_back(gmError("ERR_TICKET_CREATE_ERROR")); break;
    case 5: m_gmEvents.push_back(gmError("ERR_TICKET_UPDATE_ERROR")); break;
    default: break;
    }
}

// orig: 0x005AD240, 0x212
void Session::onGmTicketGetTicket(const net::WorldPacket& p, std::uint32_t) {
    auto info = net::parseGmTicketGetTicket(p.payload);
    logTruncated(p, info.truncated);
    constexpr std::uint32_t kHasText = 6;
    if (info.status == kHasText) {
        m_gmResponseId = 0;
        m_gmTicketId = info.id;
        info.age = std::max(info.age, 0.0f);
        auto e = gmEvent(GmEvent::Kind::UpdateTicket);
        e.ticket = std::move(info);
        m_gmEvents.push_back(std::move(e));
        return;
    }
    if (info.status == 0) {
        m_gmEvents.push_back(gmError("ERR_TICKET_DB_ERROR"));
    }
    m_gmEvents.push_back(gmEvent(GmEvent::Kind::UpdateTicket));
}

// orig: 0x005AD240, 0x218
void Session::onGmTicketDeleteTicket(const net::WorldPacket& p, std::uint32_t) {
    constexpr std::uint32_t kDeleted = 9;
    if (net::parseGmU32(p.payload) == kDeleted) {
        m_gmTicketId = 0;
        m_gmResponseId = 0;
        m_gmEvents.push_back(gmEvent(GmEvent::Kind::UpdateTicket));
        return;
    }
    m_gmEvents.push_back(gmError("ERR_TICKET_DB_ERROR"));
}

// orig: 0x006E2E90, 0x21B: UPDATE_GM_STATUS (0x187) with the status
void Session::onGmTicketSystemStatus(const net::WorldPacket& p, std::uint32_t) {
    auto e = gmEvent(GmEvent::Kind::UpdateGmStatus);
    e.status = net::parseGmU32(p.payload);
    m_gmEvents.push_back(std::move(e));
}

// orig: 0x005AD240, 0x328 (its second jump table)
void Session::onGmTicketStatusUpdate(const net::WorldPacket& p, std::uint32_t) {
    switch (net::parseGmU32(p.payload)) {
    case 1:
    case 4: requestGmTicket(); break;
    case 2:
        m_gmTicketId = 0;
        m_gmResponseId = 0;
        m_gmEvents.push_back(gmEvent(GmEvent::Kind::UpdateTicket));
        break;
    case 3:
        m_gmTicketId = 0;
        m_gmResponseId = 0;
        m_gmEvents.push_back(gmEvent(GmEvent::Kind::SurveyDisplay));
        break;
    default: break;
    }
}

// orig: 0x005AD240, 0x4EE: GameError 0x2A1
void Session::onGmResponseDbError(const net::WorldPacket&, std::uint32_t) {
    m_gmEvents.push_back(gmError("ERR_GMRESPONSE_DB_ERROR"));
}

// orig: 0x005AD240, 0x4EF: GMRESPONSE_RECEIVED (0x28F) "%s%s"
void Session::onGmResponseReceived(const net::WorldPacket& p, std::uint32_t) {
    auto r = net::parseGmResponseReceived(p.payload);
    logTruncated(p, r.truncated);
    m_gmResponseId = r.responseId;
    m_gmTicketId = r.ticketId;
    auto e = gmEvent(GmEvent::Kind::ResponseReceived);
    e.text = std::move(r.text);
    e.response = std::move(r.response);
    m_gmEvents.push_back(std::move(e));
}

// orig: 0x005AD240, 0x4F1: the ids go first, then GMSURVEY_DISPLAY or UPDATE_TICKET without arguments
void Session::onGmResponseStatusUpdate(const net::WorldPacket& p, std::uint32_t) {
    m_gmTicketId = 0;
    m_gmResponseId = 0;
    const bool survey = net::parseGmU8(p.payload) != 0;
    m_gmEvents.push_back(gmEvent(survey ? GmEvent::Kind::SurveyDisplay : GmEvent::Kind::UpdateTicket));
}

} // namespace ow::client
