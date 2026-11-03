#include "ow/net/inventory.hpp"

#include "ow/core/bytes.hpp"

#include <utility>

namespace ow::net {

std::vector<std::uint8_t> buildSwapInvItem(std::uint8_t dstSlot, std::uint8_t srcSlot) { return {dstSlot, srcSlot}; }

std::vector<std::uint8_t> buildSwapItem(std::uint8_t dstBag, std::uint8_t dstSlot, std::uint8_t srcBag,
                                        std::uint8_t srcSlot) {
    return {dstBag, dstSlot, srcBag, srcSlot};
}

std::vector<std::uint8_t> buildAutoStoreBagItem(std::uint8_t srcBag, std::uint8_t srcSlot, std::uint8_t dstBag) {
    return {srcBag, srcSlot, dstBag};
}

std::vector<std::uint8_t> buildAutoEquipItem(std::uint8_t bag, std::uint8_t slot) { return {bag, slot}; }

std::expected<InventoryChangeFailure, std::string> parseInventoryChangeFailure(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    InventoryChangeFailure out;
    out.error = r.getOr<std::uint8_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated inventory change failure");
    }
    if (out.error == 0) {
        return out; // the client reads nothing more
    }
    out.item1 = r.getOr<std::uint64_t>(0);
    out.item2 = r.getOr<std::uint64_t>(0);
    out.bagSubclass = r.getOr<std::uint8_t>(0);
    switch (out.error) {
    case 0x01:
    case 0x57:
    case 0x54:
    case 0x55:
    case 0x59: out.extra = r.getOr<std::uint32_t>(0); break;
    case 0x51: // u64, u32, u64 (a stack's split): read past, kept by nobody yet
        (void)r.getOr<std::uint64_t>(0);
        out.extra = r.getOr<std::uint32_t>(0);
        (void)r.getOr<std::uint64_t>(0);
        break;
    default: break;
    }
    if (!r.ok()) {
        return std::unexpected("truncated inventory change failure");
    }
    return out;
}

} // namespace ow::net
