#pragma once

// GM tickets and GM responses: the requests HelpFrame's functions send and the server's answers
// (GMTicketInfo.cpp; handler 0x005AD240). See docs/re/help.md.

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::net {

// CMSG_GMTICKET_CREATE's chat log: the chat ring's lines, oldest first (docs/re/help.md "The chat ring").
struct TicketChatLine {
    std::string text;      ///< the formatted line (+0x3C)
    std::uint32_t age = 0; ///< time() now minus the line's time() (+0x17B8)
};

// CMSG_GMTICKET_CREATE (orig: 0x005AC8F0): map, position, text, `needResponse ? 0x11 : 1`, u8 needMoreHelp, the
// lines' count and ages, then the log (every line + "\n") with its NUL: u32 size and the zlib stream, or u32 0 for
// none. The stream is zlib's default level (-1).
[[nodiscard]] std::vector<std::uint8_t> buildGmTicketCreate(std::uint32_t map, float x, float y, float z,
                                                            std::string_view text, bool needResponse, bool needMoreHelp,
                                                            std::span<const TicketChatLine> lines);

// CMSG_GMTICKET_UPDATETEXT (orig: 0x005ACB50): the text.
[[nodiscard]] std::vector<std::uint8_t> buildGmTicketUpdateText(std::string_view text);

// CMSG_GM_REPORT_LAG (orig: 0x005ACF30): u32 type - 1 (GMReportLag's number), u32 map, f32 x, y, z.
[[nodiscard]] std::vector<std::uint8_t> buildGmReportLag(std::int32_t type, std::uint32_t map, float x, float y,
                                                         float z);

// The client reads these with CDataStore: past the end gives zeros and empty strings and the packet is still
// taken (`truncated` says it happened, for the log).

// SMSG_GMTICKET_GETTICKET (0x212). `status` 6 carries the ticket.
struct GmTicketInfo {
    std::uint32_t status = 0;
    std::uint32_t id = 0;
    std::string text;          ///< read into 2000 bytes
    std::uint8_t category = 0; ///< AzerothCore: needMoreHelp
    float age = 0.0f;          ///< days
    float oldestTicket = 0.0f; ///< days
    float updateTime = 0.0f;   ///< days
    std::uint8_t assigned = 0; ///< escalation
    std::uint8_t opened = 0;   ///< opened by a GM
    bool truncated = false;
};
[[nodiscard]] GmTicketInfo parseGmTicketGetTicket(std::span<const std::uint8_t> payload);

// SMSG_GMRESPONSE_RECEIVED (0x4EF): u32 response id, u32 ticket id, the ticket text (2000 bytes) and four response
// parts (4000 bytes each) the client joins into one text.
struct GmResponse {
    std::uint32_t responseId = 0;
    std::uint32_t ticketId = 0;
    std::string text;
    std::string response;
    bool truncated = false;
};
[[nodiscard]] GmResponse parseGmResponseReceived(std::span<const std::uint8_t> payload);

// The packets that are one u32 (the CREATE/UPDATETEXT/DELETETICKET results, SYSTEMSTATUS, GM_TICKET_STATUS_UPDATE):
// 0 past the end.
[[nodiscard]] std::uint32_t parseGmU32(std::span<const std::uint8_t> payload);
// SMSG_GMRESPONSE_STATUS_UPDATE (0x4F1): u8 showSurvey, 0 past the end.
[[nodiscard]] std::uint8_t parseGmU8(std::span<const std::uint8_t> payload);

} // namespace ow::net
