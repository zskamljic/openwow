#include "ow/net/gm_ticket.hpp"

#include "lenient_reader.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"
#include "ow/net/compression.hpp"

namespace ow::net {

namespace {

constexpr std::size_t kTicketTextCap = 2000;   // 0x005AD240's buffers: the ticket text
constexpr std::size_t kResponsePartCap = 4000; // and each of the four response parts
constexpr std::size_t kResponseParts = 4;
constexpr std::uint32_t kNeedResponse = 0x11;
constexpr std::uint32_t kNoResponse = 1;

} // namespace

// orig: 0x005AC8F0 (docs/re/help.md "CMSG_GMTICKET_CREATE")
std::vector<std::uint8_t> buildGmTicketCreate(std::uint32_t map, float x, float y, float z, std::string_view text,
                                              bool needResponse, bool needMoreHelp,
                                              std::span<const TicketChatLine> lines) {
    core::ByteWriter w;
    w.put(map).put(x).put(y).put(z);
    w.cstring(text);
    w.put(needResponse ? kNeedResponse : kNoResponse);
    w.put(static_cast<std::uint8_t>(needMoreHelp ? 1 : 0));
    std::string log;
    for (const auto& line : lines) {
        log += line.text;
        log += '\n';
    }
    w.put(static_cast<std::uint32_t>(lines.size()));
    for (const auto& line : lines) {
        w.put(line.age);
    }
    if (log.empty()) {
        w.put(std::uint32_t{0});
        return std::move(w).data();
    }
    log.push_back('\0'); // the size and the stream both count the terminator
    w.put(static_cast<std::uint32_t>(log.size()));
    if (auto stream = deflateZlib(core::asBytes(log), -1)) {
        w.bytes(*stream);
    } else {
        // The client sends its output buffer whatever deflate did; we send no stream and say so.
        log::warn("gm ticket: chat log not compressed: {}", stream.error());
    }
    return std::move(w).data();
}

std::vector<std::uint8_t> buildGmTicketUpdateText(std::string_view text) {
    core::ByteWriter w;
    w.cstring(text);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildGmReportLag(std::int32_t type, std::uint32_t map, float x, float y, float z) {
    core::ByteWriter w;
    w.put(static_cast<std::uint32_t>(type - 1)).put(map).put(x).put(y).put(z);
    return std::move(w).data();
}

// orig: 0x005AD240, opcode 0x212
GmTicketInfo parseGmTicketGetTicket(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    GmTicketInfo out;
    out.status = r.read<std::uint32_t>();
    constexpr std::uint32_t kHasText = 6;
    if (out.status == kHasText) {
        out.id = r.read<std::uint32_t>();
        out.text = r.string(kTicketTextCap);
        out.category = r.read<std::uint8_t>();
        out.age = r.read<float>();
        out.oldestTicket = r.read<float>();
        out.updateTime = r.read<float>();
        out.assigned = r.read<std::uint8_t>();
        out.opened = r.read<std::uint8_t>();
    }
    out.truncated = r.past();
    return out;
}

// orig: 0x005AD240, opcode 0x4EF: the parts joined with strcat (0x0076EF70) into a 16000-byte buffer, which four
// parts of at most 3999 characters always fit.
GmResponse parseGmResponseReceived(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    GmResponse out;
    out.responseId = r.read<std::uint32_t>();
    out.ticketId = r.read<std::uint32_t>();
    out.text = r.string(kTicketTextCap);
    for (std::size_t i = 0; i < kResponseParts; ++i) {
        out.response += r.string(kResponsePartCap);
    }
    out.truncated = r.past();
    return out;
}

std::uint32_t parseGmU32(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    return r.read<std::uint32_t>();
}

std::uint8_t parseGmU8(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    return r.read<std::uint8_t>();
}

} // namespace ow::net
