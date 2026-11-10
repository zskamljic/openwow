#include "ow/net/merchant.hpp"

#include "lenient_reader.hpp"

#include "ow/core/bytes.hpp"

#include <algorithm>
#include <format>

namespace ow::net {

namespace {

// The bytes of one service in SMSG_TRAINER_LIST: nine u32 and two u8.
constexpr std::size_t kServiceBytes = (9 * 4) + 2;

} // namespace

std::expected<ListInventory, std::string> parseListInventory(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    ListInventory out;
    out.vendor = r.read<std::uint64_t>();
    const auto count = r.read<std::uint8_t>();
    if (r.past()) {
        return std::unexpected("truncated vendor list");
    }
    // orig: 0x006D9960 - 151 rows or more is a fatal error (0x008889B0), not a packet the client takes.
    if (count > kMaxMerchantItems) {
        return std::unexpected(std::format("vendor list of {} items (the client stops at 150)", count));
    }
    if (count == 0) {
        out.error = r.read<std::uint8_t>();
        return out;
    }
    out.items.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        MerchantItem m;
        m.slot = r.read<std::uint32_t>();
        m.item = r.read<std::uint32_t>();
        m.displayId = r.read<std::uint32_t>();
        m.stock = r.read<std::uint32_t>();
        m.price = r.read<std::uint32_t>();
        m.durability = r.read<std::uint32_t>();
        m.buyCount = r.read<std::uint32_t>();
        m.extendedCost = r.read<std::uint32_t>();
        out.items.push_back(m);
    }
    return out;
}

std::expected<BuyItem, std::string> parseBuyItem(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    BuyItem out;
    out.vendor = r.read<std::uint64_t>();
    out.slot = r.read<std::uint32_t>();
    out.stock = r.read<std::uint32_t>();
    out.count = r.read<std::uint32_t>();
    return out;
}

std::expected<BuyFailed, std::string> parseBuyFailed(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    BuyFailed out;
    out.vendor = r.read<std::uint64_t>();
    out.item = r.read<std::uint32_t>();
    out.error = r.read<std::uint8_t>();
    return out;
}

std::expected<SellItem, std::string> parseSellItem(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    SellItem out;
    out.vendor = r.read<std::uint64_t>();
    out.item = r.read<std::uint64_t>();
    out.error = r.read<std::uint8_t>();
    return out;
}

std::expected<TrainerList, std::string> parseTrainerList(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    TrainerList out;
    out.trainer = r.read<std::uint64_t>();
    out.type = r.read<std::uint32_t>();
    const auto count = r.read<std::uint32_t>();
    if (r.past()) {
        return std::unexpected("truncated trainer list");
    }
    // orig: 0x006D12C0 reads `count` services into arrays on its stack (alloca, no bound) - rows past the payload
    // read as zeros. A count far past the payload would overflow the client's stack, so we read no more rows than
    // the payload could hold plus the one it ends in.
    const std::size_t kept = std::min<std::size_t>(count, (r.remaining() / kServiceBytes) + 1);
    out.services.reserve(kept);
    for (std::size_t i = 0; i < kept; ++i) {
        TrainerService s;
        s.spell = r.read<std::uint32_t>();
        s.state = r.read<std::uint8_t>();
        s.cost = r.read<std::uint32_t>();
        s.profDialog = r.read<std::uint32_t>();
        s.profButton = r.read<std::uint32_t>();
        s.level = r.read<std::uint8_t>();
        s.skill = r.read<std::uint32_t>();
        s.skillValue = r.read<std::uint32_t>();
        for (auto& a : s.abilities) {
            a = r.read<std::uint32_t>();
        }
        out.services.push_back(s);
    }
    out.greeting = r.string(kTrainerGreetingCap);
    return out;
}

std::expected<TrainerBuyFailed, std::string> parseTrainerBuyFailed(std::span<const std::uint8_t> payload) {
    LenientReader r(payload);
    TrainerBuyFailed out;
    out.trainer = r.read<std::uint64_t>();
    out.spell = r.read<std::uint32_t>();
    out.reason = r.read<std::uint32_t>();
    return out;
}

std::vector<std::uint8_t> buildNpcGuid(std::uint64_t npc) {
    core::ByteWriter w;
    w.put(npc);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildBuyItem(std::uint64_t vendor, std::uint32_t item, std::uint32_t slot,
                                       std::uint32_t count) {
    core::ByteWriter w;
    w.put(vendor).put(item).put(slot).put(count).put(std::uint8_t{1});
    return std::move(w).data();
}

std::vector<std::uint8_t> buildSellItem(std::uint64_t vendor, std::uint64_t item, std::uint32_t count) {
    core::ByteWriter w;
    w.put(vendor).put(item).put(count);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildBuybackItem(std::uint64_t vendor, std::uint32_t slot) {
    core::ByteWriter w;
    w.put(vendor).put(slot);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildRepairItem(std::uint64_t vendor, std::uint64_t item, bool guildBank) {
    core::ByteWriter w;
    w.put(vendor).put(item).put(static_cast<std::uint8_t>(guildBank ? 1 : 0));
    return std::move(w).data();
}

std::vector<std::uint8_t> buildTrainerBuySpell(std::uint64_t trainer, std::uint32_t spell) {
    core::ByteWriter w;
    w.put(trainer).put(spell);
    return std::move(w).data();
}

} // namespace ow::net
