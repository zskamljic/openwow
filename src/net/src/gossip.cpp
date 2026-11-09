#include "ow/net/gossip.hpp"

#include "ow/core/bytes.hpp"

#include <algorithm>
#include <format>
#include <string_view>

namespace ow::net {

namespace {

// The client's reads past a packet's end (or past a string longer than its buffer, 0x0047B480) give zeros and
// empty strings; the packet is still taken. `past` says it happened, for the log.
class LenientReader {
public:
    explicit LenientReader(std::span<const std::uint8_t> payload) : m_r(payload) {}

    template <class T> T read() {
        if (m_past) {
            return T{};
        }
        const auto v = m_r.get<T>();
        m_past = !v.has_value();
        return v.value_or(T{});
    }
    std::string string(std::size_t cap) {
        if (m_past) {
            return {};
        }
        auto s = m_r.cstring();
        if (!s || s->size() >= cap) {
            m_past = true; // no room for the terminator: the reader is past the end from here on
            return {};
        }
        return std::move(*s);
    }
    [[nodiscard]] bool past() const { return m_past; }

private:
    core::ByteReader m_r;
    bool m_past = false;
};

} // namespace

std::expected<GossipMessage, std::string> parseGossipMessage(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    GossipMessage out;
    out.guid = r.read<std::uint64_t>();
    out.menuId = r.read<std::uint32_t>();
    out.textId = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated gossip message");
    }
    const std::size_t options = std::min<std::size_t>(r.read<std::uint32_t>(), kMaxGossipOptions);
    out.options.reserve(options);
    for (std::size_t i = 0; i < options; ++i) {
        GossipOption o;
        o.id = r.read<std::uint32_t>();
        o.icon = r.read<std::uint8_t>();
        o.coded = r.read<std::uint8_t>() != 0;
        o.boxMoney = r.read<std::uint32_t>();
        o.text = r.string(kGossipTextCap);
        o.boxText = r.string(kGossipTextCap);
        out.options.push_back(std::move(o));
    }
    // The client reads every counted quest into its 32 rows without a bound; past them it would overwrite what
    // follows the table, so we stop at 32.
    const auto quests = r.read<std::uint32_t>();
    const std::size_t kept = std::min<std::size_t>(quests, kMaxGossipQuests);
    out.quests.reserve(kept);
    for (std::size_t i = 0; i < kept && !r.past(); ++i) {
        GossipQuest q;
        q.id = r.read<std::uint32_t>();
        q.icon = r.read<std::uint32_t>();
        q.level = r.read<std::int32_t>();
        q.flags = r.read<std::uint32_t>();
        q.repeatable = r.read<std::uint8_t>() != 0;
        q.title = r.string(kGossipQuestTitleCap);
        out.quests.push_back(std::move(q));
    }
    return out;
}

std::expected<GossipPoi, std::string> parseGossipPoi(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    GossipPoi out;
    out.flags = r.read<std::uint32_t>();
    out.x = r.read<float>();
    out.y = r.read<float>();
    out.icon = r.read<std::uint32_t>();
    out.data = r.read<std::uint32_t>();
    out.name = r.string(0x40);
    if (r.past()) {
        return std::unexpected("truncated gossip poi");
    }
    return out;
}

std::expected<NpcTextUpdate, std::string> parseNpcTextUpdate(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    const auto raw = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated npc text update");
    }
    constexpr std::uint32_t kMissing = 0x80000000;
    NpcTextUpdate out{.id = raw & ~kMissing, .text = std::nullopt};
    if ((raw & kMissing) != 0) {
        return out;
    }
    NpcText text;
    for (auto& e : text.entries) {
        e.probability = r.read<float>();
        e.text[0] = r.string(kNpcTextCap);
        e.text[1] = r.string(kNpcTextCap);
        e.language = r.read<std::uint32_t>();
        for (std::size_t k = 0; k < e.delay.size(); ++k) {
            e.delay[k] = r.read<std::uint32_t>();
            e.emote[k] = r.read<std::uint32_t>();
        }
    }
    out.text = std::move(text);
    return out;
}

std::vector<std::uint8_t> buildGossipSelectOption(std::uint64_t guid, std::uint32_t menuId, std::uint32_t optionId,
                                                  const std::optional<std::string>& code) {
    core::ByteWriter w;
    w.put(guid).put(menuId).put(optionId);
    if (code) {
        w.cstring(*code);
    }
    return std::move(w).data();
}

std::vector<std::uint8_t> buildNpcTextQuery(std::uint32_t id, std::uint64_t guid) {
    core::ByteWriter w;
    w.put(id).put(guid);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildQuestGiverQueryQuest(std::uint64_t guid, std::uint32_t quest) {
    core::ByteWriter w;
    w.put(guid).put(quest).put(std::uint8_t{1});
    return std::move(w).data();
}

std::vector<std::uint8_t> buildQuestGiverCompleteQuest(std::uint64_t guid, std::uint32_t quest) {
    core::ByteWriter w;
    w.put(guid).put(quest);
    return std::move(w).data();
}

} // namespace ow::net
