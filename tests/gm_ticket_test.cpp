/// @file gm_ticket_test.cpp
/// GM tickets and responses (T-0623; GMTicketInfo.cpp: 0x005AC8F0 the create, 0x005AD240 the answers, 0x006E2E90
/// SMSG_GMTICKET_SYSTEMSTATUS). The layouts are docs/re/help.md's.

#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/compression.hpp"
#include "ow/net/gm_ticket.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;
using Kind = ow::client::Session::GmEvent::Kind;

namespace {

std::vector<std::uint8_t> u32(std::uint32_t v) {
    ow::core::ByteWriter w;
    w.put(v);
    return std::move(w).data();
}

std::vector<std::uint8_t> ticket(std::uint32_t id, const std::string& text, float age) {
    ow::core::ByteWriter w;
    w.put(std::uint32_t{6}).put(id).cstring(text);
    w.put(std::uint8_t{1}).put(age).put(2.5f).put(0.25f).put(std::uint8_t{0}).put(std::uint8_t{1});
    return std::move(w).data();
}

float f32At(const std::vector<std::uint8_t>& b, std::size_t at) {
    float v = 0.0f;
    std::memcpy(&v, &b.at(at), sizeof v);
    return v;
}

std::uint32_t u32At(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, &b.at(at), sizeof v);
    return v;
}

} // namespace

TEST_CASE("net: CMSG_GMTICKET_CREATE without chat lines") {
    const auto p = ow::net::buildGmTicketCreate(1, 2.0f, 3.0f, 4.0f, "hi", true, false, {});
    // map, x, y, z, "hi\0", 0x11 (needResponse), u8 0, count 0, size 0.
    REQUIRE(p.size() == 4 + 12 + 3 + 4 + 1 + 4 + 4);
    CHECK(u32At(p, 0) == 1);
    CHECK(f32At(p, 4) == 2.0f);
    CHECK(f32At(p, 12) == 4.0f);
    CHECK(std::string(p.begin() + 16, p.begin() + 19) == std::string("hi\0", 3));
    CHECK(u32At(p, 19) == 0x11);
    CHECK(p[23] == 0);
    CHECK(u32At(p, 24) == 0);
    CHECK(u32At(p, 28) == 0);

    const auto plain = ow::net::buildGmTicketCreate(0, 0, 0, 0, "", false, true, {});
    CHECK(u32At(plain, 17) == 1); // no response wanted: 1
    CHECK(plain[21] == 1);        // needMoreHelp
}

TEST_CASE("net: CMSG_GMTICKET_CREATE's chat log") {
    const std::array<ow::net::TicketChatLine, 2> lines{{{.text = "one", .age = 30}, {.text = "two", .age = 5}}};
    const auto p = ow::net::buildGmTicketCreate(0, 0, 0, 0, "t", false, false, lines);
    const std::size_t at = 4 + 12 + 2 + 4 + 1;
    CHECK(u32At(p, at) == 2);
    CHECK(u32At(p, at + 4) == 30); // oldest first
    CHECK(u32At(p, at + 8) == 5);
    // "one\ntwo\n" and its NUL: 9 bytes, the size the client sends, then the zlib stream of them.
    const std::uint32_t size = u32At(p, at + 12);
    CHECK(size == 9);
    const std::span<const std::uint8_t> stream(p.begin() + static_cast<std::ptrdiff_t>(at) + 16, p.end());
    CHECK(stream[0] == 0x78); // a zlib header
    const auto log = ow::net::inflateExact(stream, size, 0xFFFF);
    REQUIRE(log.has_value());
    CHECK(std::string(log->begin(), log->end()) == std::string("one\ntwo\n\0", 9));
}

TEST_CASE("net: the GM ticket answers") {
    const auto t = ow::net::parseGmTicketGetTicket(ticket(77, "help me", -1.0f));
    CHECK(t.status == 6);
    CHECK(t.id == 77);
    CHECK(t.text == "help me");
    CHECK(t.category == 1);
    CHECK(t.age == -1.0f); // the clamp is the handler's
    CHECK(t.oldestTicket == 2.5f);
    CHECK(t.updateTime == 0.25f);
    CHECK(t.assigned == 0);
    CHECK(t.opened == 1);
    CHECK_FALSE(t.truncated);

    // AzerothCore's "no ticket" (10) is the status alone.
    const auto none = ow::net::parseGmTicketGetTicket(u32(10));
    CHECK(none.status == 10);
    CHECK_FALSE(none.truncated);
    // Past the end the client reads zeros and still takes the packet.
    auto cut = ticket(5, "x", 1.0f);
    cut.resize(10);
    const auto shortTicket = ow::net::parseGmTicketGetTicket(cut);
    CHECK(shortTicket.truncated);
    CHECK(shortTicket.id == 5);
    CHECK(shortTicket.opened == 0);

    ow::core::ByteWriter w;
    w.put(std::uint32_t{1}).put(std::uint32_t{77}).cstring("help me");
    w.cstring("Hello ").cstring("there").cstring("").cstring("!");
    const auto r = ow::net::parseGmResponseReceived(std::move(w).data());
    CHECK(r.responseId == 1);
    CHECK(r.ticketId == 77);
    CHECK(r.text == "help me");
    CHECK(r.response == "Hello there!"); // the four parts joined (strcat 0x0076EF70)
    CHECK_FALSE(r.truncated);

    CHECK(ow::net::parseGmU32({}) == 0);
    CHECK(ow::net::parseGmU8(std::vector<std::uint8_t>{1}) == 1);

    const auto lag = ow::net::buildGmReportLag(3, 530, 1.0f, 2.0f, 3.0f);
    REQUIRE(lag.size() == 20);
    CHECK(u32At(lag, 0) == 2); // the type minus one (0x005ACF30)
    CHECK(u32At(lag, 4) == 530);
    CHECK(f32At(lag, 16) == 3.0f);
}

TEST_CASE("session: the ticket answers (0x005AD240)") {
    SessionFixture f;
    auto& s = f.session();
    f.transport().clearSent();

    // GETTICKET 6: the ticket's id, no response, UPDATE_TICKET with it; the age clamped to 0.
    f.deliver(opcode::SMSG_GMTICKET_GETTICKET, ticket(77, "help me", -2.0f));
    CHECK(s.gmTicketId() == 77);
    CHECK(s.gmResponseId() == 0);
    auto events = s.takeGmEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == Kind::UpdateTicket);
    REQUIRE(events[0].ticket.has_value());
    CHECK(events[0].ticket->text == "help me");
    CHECK(events[0].ticket->age == 0.0f);

    // 0: the database error, then UPDATE_TICKET without arguments; 10 (no ticket): only the event.
    f.deliver(opcode::SMSG_GMTICKET_GETTICKET, u32(0));
    events = s.takeGmEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[0].error == "ERR_TICKET_DB_ERROR");
    CHECK((events[1].kind == Kind::UpdateTicket && !events[1].ticket));
    f.deliver(opcode::SMSG_GMTICKET_GETTICKET, u32(10));
    events = s.takeGmEvents();
    REQUIRE(events.size() == 1);
    CHECK(!events[0].ticket);

    // CREATE / UPDATETEXT: 1, 3, 5 are errors; 2 and 4 ask for the ticket again.
    f.deliver(opcode::SMSG_GMTICKET_CREATE, u32(1));
    f.deliver(opcode::SMSG_GMTICKET_UPDATETEXT, u32(3));
    f.deliver(opcode::SMSG_GMTICKET_UPDATETEXT, u32(5));
    events = s.takeGmEvents();
    REQUIRE(events.size() == 3);
    CHECK(events[0].error == "ERR_TICKET_ALREADY_EXISTS");
    CHECK(events[1].error == "ERR_TICKET_CREATE_ERROR");
    CHECK(events[2].error == "ERR_TICKET_UPDATE_ERROR");
    CHECK(f.sent(opcode::CMSG_GMTICKET_GETTICKET).empty());
    f.deliver(opcode::SMSG_GMTICKET_CREATE, u32(2));
    f.deliver(opcode::SMSG_GMTICKET_UPDATETEXT, u32(4));
    CHECK(f.sent(opcode::CMSG_GMTICKET_GETTICKET).size() == 2);
    CHECK(s.takeGmEvents().empty());

    // DELETETICKET 9 clears both ids; anything else is the database error.
    f.deliver(opcode::SMSG_GMTICKET_DELETETICKET, u32(9));
    CHECK(s.gmTicketId() == 0);
    events = s.takeGmEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == Kind::UpdateTicket);
    f.deliver(opcode::SMSG_GMTICKET_DELETETICKET, u32(1));
    CHECK(s.takeGmEvents().at(0).error == "ERR_TICKET_DB_ERROR");

    // SYSTEMSTATUS: UPDATE_GM_STATUS with the status.
    f.deliver(opcode::SMSG_GMTICKET_SYSTEMSTATUS, u32(1));
    events = s.takeGmEvents();
    REQUIRE(events.size() == 1);
    CHECK((events[0].kind == Kind::UpdateGmStatus && events[0].status == 1));
}

TEST_CASE("session: GM responses and the status updates") {
    SessionFixture f;
    auto& s = f.session();
    f.transport().clearSent();

    ow::core::ByteWriter w;
    w.put(std::uint32_t{3}).put(std::uint32_t{77}).cstring("help me");
    w.cstring("Done.").cstring("").cstring("").cstring("");
    f.deliver(opcode::SMSG_GMRESPONSE_RECEIVED, std::move(w).data());
    CHECK(s.gmResponseId() == 3);
    CHECK(s.gmTicketId() == 77);
    auto events = s.takeGmEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == Kind::ResponseReceived);
    CHECK(events[0].text == "help me");
    CHECK(events[0].response == "Done.");

    // 0x4F1: both ids go; a survey, else UPDATE_TICKET.
    f.deliver(opcode::SMSG_GMRESPONSE_STATUS_UPDATE, std::vector<std::uint8_t>{1});
    CHECK(s.gmResponseId() == 0);
    CHECK(s.gmTicketId() == 0);
    CHECK(s.takeGmEvents().at(0).kind == Kind::SurveyDisplay);
    f.deliver(opcode::SMSG_GMRESPONSE_STATUS_UPDATE, std::vector<std::uint8_t>{0});
    CHECK(s.takeGmEvents().at(0).kind == Kind::UpdateTicket);

    f.deliver(opcode::SMSG_GMRESPONSE_DB_ERROR, {});
    CHECK(s.takeGmEvents().at(0).error == "ERR_GMRESPONSE_DB_ERROR");

    // 0x328: 1 and 4 ask again, 2 closes (UPDATE_TICKET), 3 closes with a survey; others nothing.
    f.deliver(opcode::SMSG_GMTICKET_GETTICKET, ticket(8, "x", 0.0f));
    (void)s.takeGmEvents();
    f.deliver(opcode::SMSG_GM_TICKET_STATUS_UPDATE, u32(1));
    f.deliver(opcode::SMSG_GM_TICKET_STATUS_UPDATE, u32(4));
    f.deliver(opcode::SMSG_GM_TICKET_STATUS_UPDATE, u32(7));
    CHECK(f.sent(opcode::CMSG_GMTICKET_GETTICKET).size() == 2);
    CHECK(s.takeGmEvents().empty());
    CHECK(s.gmTicketId() == 8);
    f.deliver(opcode::SMSG_GM_TICKET_STATUS_UPDATE, u32(2));
    CHECK(s.gmTicketId() == 0);
    CHECK(s.takeGmEvents().at(0).kind == Kind::UpdateTicket);
    f.deliver(opcode::SMSG_GM_TICKET_STATUS_UPDATE, u32(3));
    CHECK(s.takeGmEvents().at(0).kind == Kind::SurveyDisplay);
}

TEST_CASE("session: the ticket requests") {
    SessionFixture f;
    auto& s = f.session();
    f.transport().clearSent();
    s.requestGmTicket();
    s.requestGmStatus();
    s.deleteGmTicket();
    s.resolveGmResponse();
    s.updateGmTicketText("new text");
    s.createGmTicket({.x = 1.0f, .y = 2.0f, .z = 3.0f}, "hi", true, false, {});
    s.reportGmLag(2, {.x = 1.0f, .y = 2.0f, .z = 3.0f});
    CHECK(f.sent(opcode::CMSG_GMTICKET_GETTICKET).size() == 1);
    CHECK(f.sent(opcode::CMSG_GMTICKET_SYSTEMSTATUS).size() == 1);
    CHECK(f.sent(opcode::CMSG_GMTICKET_DELETETICKET).size() == 1);
    CHECK(f.sent(opcode::CMSG_GMRESPONSE_RESOLVE).size() == 1);
    REQUIRE(f.sent(opcode::CMSG_GMTICKET_UPDATETEXT).size() == 1);
    CHECK(f.sent(opcode::CMSG_GMTICKET_UPDATETEXT)[0] == ow::net::buildGmTicketUpdateText("new text"));
    REQUIRE(f.sent(opcode::CMSG_GMTICKET_CREATE).size() == 1);
    CHECK(f.sent(opcode::CMSG_GMTICKET_CREATE)[0] ==
          ow::net::buildGmTicketCreate(s.mapId(), 1.0f, 2.0f, 3.0f, "hi", true, false, {}));
    CHECK(f.sent(opcode::CMSG_GM_REPORT_LAG).size() == 1);
}
