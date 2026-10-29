#include "ow/net/quest.hpp"

#include "ow/core/bytes.hpp"

#include <format>

namespace ow::net {

namespace {

// A guid and a status byte: what both packets repeat per NPC.
bool readEntry(core::ByteReader& r, QuestGiverStatus& out) {
    out.guid = r.getOr<std::uint64_t>(0);
    out.status = r.getOr<std::uint8_t>(0);
    return r.ok();
}

} // namespace

// orig: 0x006D5000 (reached through 0x006D5080)
std::vector<std::uint8_t> buildQuestGiverStatusQuery(std::uint64_t npc) {
    core::ByteWriter w;
    w.put(npc);
    return std::move(w).data();
}

// orig: FUN_006D11C0, called from the dispatcher FUN_006D7F10 for opcode 0x183
std::expected<QuestGiverStatus, std::string> parseQuestGiverStatus(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    QuestGiverStatus out;
    if (!readEntry(r, out)) {
        return std::unexpected("truncated quest giver status");
    }
    return out;
}

// orig: FUN_006D1230, called from the dispatcher FUN_006D7F10 for opcode 0x418
std::expected<std::vector<QuestGiverStatus>, std::string>
parseQuestGiverStatusMultiple(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated quest giver status list");
    }
    // Never trust the count: each entry is 9 bytes, so the payload bounds it.
    constexpr std::size_t kEntrySize = sizeof(std::uint64_t) + sizeof(std::uint8_t);
    if (count > (payload.size() - sizeof(std::uint32_t)) / kEntrySize) {
        return std::unexpected(
            std::format("quest giver status list claims {} entries in {} bytes", count, payload.size()));
    }
    std::vector<QuestGiverStatus> out;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        QuestGiverStatus entry;
        if (!readEntry(r, entry)) {
            return std::unexpected("truncated quest giver status list");
        }
        out.push_back(entry);
    }
    if (!r.ok()) {
        return std::unexpected("truncated quest giver status list");
    }
    return out;
}

} // namespace ow::net
