#include "ow/net/query.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/update_object.hpp"

namespace ow::net {

std::vector<std::uint8_t> buildNameQuery(std::uint64_t guid) {
    core::ByteWriter w;
    w.put(guid);
    return std::move(w).data();
}

std::expected<PlayerName, std::string> parseNameQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    PlayerName out;
    out.guid = readPackedGuid(r);
    const auto status = r.get<std::uint8_t>();
    if (!status) return std::unexpected("name query response: truncated");
    if (*status != 0) return out; // 1: unknown guid; 2/3 are the client's own "deleted"/"unavailable" cases
    auto name = r.cstring();
    auto realm = r.cstring();
    const auto race = r.get<std::uint8_t>(), gender = r.get<std::uint8_t>(), cls = r.get<std::uint8_t>();
    if (!name || !realm || !race || !gender || !cls) return std::unexpected("name query response: truncated");
    out.found = true;
    out.name = std::move(*name);
    out.realm = std::move(*realm);
    out.race = *race;
    out.gender = *gender;
    out.cls = *cls;
    return out; // the declined names (Russian clients) are not used
}

std::vector<std::uint8_t> buildCreatureQuery(std::uint32_t entry, std::uint64_t guid) {
    core::ByteWriter w;
    w.put(entry).put(guid);
    return std::move(w).data();
}

std::expected<CreatureName, std::string> parseCreatureQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto entry = r.get<std::uint32_t>();
    if (!entry) return std::unexpected("creature query response: truncated");
    CreatureName out;
    out.entry = *entry & 0x7FFFFFFFu;
    if (*entry & 0x80000000u) return out;
    auto name = r.cstring();
    for (int i = 0; i < 3; ++i) r.cstring(); // name2..name4, empty in 3.3.5a
    const auto subName = r.cstring();
    const auto icon = r.cstring();
    // One declarator per statement, every one of them checked: a single `const auto a = r.get<...>(),
    // b = r.get<...>()` hid three unchecked optionals here, and `*optional` on a disengaged optional is
    // undefined behaviour (T-0132). tools/lint.py's optional-deref rule keeps it that way.
    const auto typeFlags = r.get<std::uint32_t>();
    const auto type = r.get<std::uint32_t>();
    const auto family = r.get<std::uint32_t>();
    const auto rank = r.get<std::uint32_t>();
    if (!name || !subName || !icon || !typeFlags || !type || !family || !rank)
        return std::unexpected("creature query response: truncated");
    out.found = true;
    out.name = std::move(*name);
    out.subName = std::move(*subName);
    out.icon = std::move(*icon);
    out.typeFlags = *typeFlags;
    out.type = *type;
    out.family = *family;
    out.rank = *rank;
    return out;
}

std::vector<std::uint8_t> buildSetSelection(std::uint64_t guid) {
    core::ByteWriter w;
    w.put(guid);
    return std::move(w).data();
}

} // namespace ow::net
