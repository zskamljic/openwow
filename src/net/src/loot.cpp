#include "ow/net/loot.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/update_object.hpp"

#include <algorithm>
#include <format>
#include <string_view>

namespace ow::net {

namespace {

// The client never checks the end of a loot packet (see loot.hpp), so only a short read is an error.
template <class T> std::expected<T, std::string> finish(const core::ByteReader& r, T out, std::string_view what) {
    if (!r.ok()) {
        return std::unexpected(std::format("truncated {}", what));
    }
    return out;
}

RollItem readRollHead(core::ByteReader& r) {
    RollItem item;
    item.lootGuid = r.getOr<std::uint64_t>(0);
    item.slot = r.getOr<std::uint32_t>(0);
    return item;
}

std::vector<std::uint8_t> guidOnly(std::uint64_t guid) {
    core::ByteWriter w;
    w.put(guid);
    return std::move(w).data();
}

} // namespace

std::expected<LootResponse, std::string> parseLootResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    LootResponse out;
    out.guid = r.getOr<std::uint64_t>(0);
    out.type = r.getOr<std::uint8_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated loot response");
    }
    if (out.type == lootKind::kNone) {
        // 0x006D53B0 reads the error byte only when there is one left.
        if (r.remaining() != 0) {
            out.error = r.getOr<std::uint8_t>(0);
        }
        return out;
    }
    out.money = r.getOr<std::uint32_t>(0);
    const std::size_t count = std::min<std::size_t>(r.getOr<std::uint8_t>(0), kMaxLootSlots);
    out.items.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        LootItem item;
        item.slot = r.getOr<std::uint8_t>(0);
        item.itemId = r.getOr<std::uint32_t>(0);
        item.count = r.getOr<std::uint32_t>(0);
        item.displayId = r.getOr<std::uint32_t>(0);
        item.randomSuffix = r.getOr<std::uint32_t>(0);
        item.randomPropertyId = r.getOr<std::uint32_t>(0);
        item.slotType = r.getOr<std::uint8_t>(0);
        out.items.push_back(item);
    }
    return finish(r, std::move(out), "loot response");
}

std::expected<LootReleaseResponse, std::string> parseLootReleaseResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const LootReleaseResponse out{.guid = r.getOr<std::uint64_t>(0), .closed = r.getOr<std::uint8_t>(0)};
    return finish(r, out, "loot release response");
}

std::expected<std::uint8_t, std::string> parseLootRemoved(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto slot = r.getOr<std::uint8_t>(0);
    return finish(r, slot, "loot removed");
}

std::expected<LootMoneyNotify, std::string> parseLootMoneyNotify(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const LootMoneyNotify out{.amount = r.getOr<std::uint32_t>(0), .soleLooter = r.getOr<std::uint8_t>(0)};
    return finish(r, out, "loot money notify");
}

std::expected<LootItemNotify, std::string> parseLootItemNotify(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const LootItemNotify out{
        .guid = r.getOr<std::uint64_t>(0),
        .unknown1 = r.getOr<std::uint8_t>(0),
        .unknown2 = r.getOr<std::uint8_t>(0),
        .unknown3 = r.getOr<std::uint32_t>(0),
    };
    return finish(r, out, "loot item notify");
}

std::expected<LootSlotChanged, std::string> parseLootSlotChanged(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    LootSlotChanged out;
    out.guid = r.getOr<std::uint64_t>(0);
    out.slot = r.getOr<std::uint8_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated loot slot changed");
    }
    if (r.remaining() >= 5 * sizeof(std::uint32_t)) {
        LootItem item;
        item.slot = out.slot;
        item.itemId = r.getOr<std::uint32_t>(0);
        item.displayId = r.getOr<std::uint32_t>(0);
        item.randomSuffix = r.getOr<std::uint32_t>(0);
        item.randomPropertyId = r.getOr<std::uint32_t>(0);
        item.count = r.getOr<std::uint32_t>(0);
        out.item = item;
    }
    return out;
}

std::expected<LootStartRoll, std::string> parseLootStartRoll(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    LootStartRoll out;
    out.item.lootGuid = r.getOr<std::uint64_t>(0);
    out.map = r.getOr<std::uint32_t>(0);
    out.item.slot = r.getOr<std::uint32_t>(0);
    out.item.itemId = r.getOr<std::uint32_t>(0);
    out.item.randomSuffix = r.getOr<std::uint32_t>(0);
    out.item.randomPropertyId = r.getOr<std::uint32_t>(0);
    out.count = r.getOr<std::uint32_t>(0);
    out.countdownMs = r.getOr<std::uint32_t>(0);
    out.voteMask = r.getOr<std::uint8_t>(0);
    return finish(r, out, "loot start roll");
}

std::expected<LootRoll, std::string> parseLootRoll(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    LootRoll out;
    out.item = readRollHead(r);
    out.roller = r.getOr<std::uint64_t>(0);
    out.item.itemId = r.getOr<std::uint32_t>(0);
    out.item.randomSuffix = r.getOr<std::uint32_t>(0);
    out.item.randomPropertyId = r.getOr<std::uint32_t>(0);
    out.rollNumber = r.getOr<std::uint8_t>(0);
    out.rollType = r.getOr<std::uint8_t>(0);
    out.autoPass = r.getOr<std::uint8_t>(0) != 0;
    return finish(r, out, "loot roll");
}

std::expected<LootRollWon, std::string> parseLootRollWon(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    LootRollWon out;
    out.item = readRollHead(r);
    out.item.itemId = r.getOr<std::uint32_t>(0);
    out.item.randomSuffix = r.getOr<std::uint32_t>(0);
    out.item.randomPropertyId = r.getOr<std::uint32_t>(0);
    out.winner = r.getOr<std::uint64_t>(0);
    out.rollNumber = r.getOr<std::uint8_t>(0);
    out.rollType = r.getOr<std::uint8_t>(0);
    return finish(r, out, "loot roll won");
}

std::expected<RollItem, std::string> parseLootAllPassed(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    RollItem out = readRollHead(r);
    out.itemId = r.getOr<std::uint32_t>(0);
    out.randomPropertyId = r.getOr<std::uint32_t>(0);
    out.randomSuffix = r.getOr<std::uint32_t>(0);
    return finish(r, out, "loot all passed");
}

std::expected<std::vector<std::uint64_t>, std::string> parseLootMasterList(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.getOr<std::uint8_t>(0);
    std::vector<std::uint64_t> out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        out.push_back(r.getOr<std::uint64_t>(0));
    }
    return finish(r, std::move(out), "loot master list");
}

std::expected<LootList, std::string> parseLootList(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    LootList out;
    out.creature = r.getOr<std::uint64_t>(0);
    out.masterLooter = readPackedGuid(r);
    out.looter = readPackedGuid(r);
    return finish(r, out, "loot list");
}

std::vector<std::uint8_t> buildLoot(std::uint64_t guid) { return guidOnly(guid); }
std::vector<std::uint8_t> buildLootMoney() { return {}; }
std::vector<std::uint8_t> buildLootRelease(std::uint64_t guid) { return guidOnly(guid); }

std::vector<std::uint8_t> buildAutostoreLootItem(std::uint8_t slot) { return {slot}; }

std::vector<std::uint8_t> buildLootRoll(std::uint64_t lootGuid, std::uint32_t slot, std::uint8_t rollType) {
    core::ByteWriter w;
    w.put(lootGuid);
    w.put(slot);
    w.put(rollType);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildLootMasterGive(std::uint64_t lootGuid, std::uint8_t slot, std::uint64_t target) {
    core::ByteWriter w;
    w.put(lootGuid);
    w.put(slot);
    w.put(target);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildGroupInvite(std::string_view name, std::uint32_t flags) {
    core::ByteWriter w;
    w.cstring(name);
    w.put(flags);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildGroupAccept(std::uint32_t flags) {
    core::ByteWriter w;
    w.put(flags);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildGameObjUse(std::uint64_t guid) { return guidOnly(guid); }
std::vector<std::uint8_t> buildGossipHello(std::uint64_t guid) { return guidOnly(guid); }
std::vector<std::uint8_t> buildQuestGiverHello(std::uint64_t guid) { return guidOnly(guid); }

} // namespace ow::net
