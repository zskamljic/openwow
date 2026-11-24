#include "ow/net/inventory.hpp"

#include "ow/core/bytes.hpp"

#include <array>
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

std::vector<std::uint8_t> buildOpenItem(std::uint8_t bag, std::uint8_t slot) { return {bag, slot}; }

std::vector<std::uint8_t> buildSetAmmo(std::uint32_t entry) {
    core::ByteWriter w;
    w.put(entry);
    return std::move(w).data();
}

namespace {
// By the failure's error, 0..0x5B (extracted from the switch at 0x00753BB0 and the error table 0x00AC8AF0).
constexpr std::array<std::string_view, 0x5C> kInventoryErrors{
    "",
    "ERR_CANT_EQUIP_LEVEL_I",
    "ERR_CANT_EQUIP_SKILL",
    "ERR_WRONG_SLOT",
    "ERR_BAG_FULL",
    "ERR_BAG_IN_BAG",
    "ERR_TRADE_EQUIPPED_BAG",
    "ERR_AMMO_ONLY",
    "ERR_PROFICIENCY_NEEDED",
    "ERR_NO_SLOT_AVAILABLE",
    "ERR_CANT_EQUIP_EVER",
    "ERR_CANT_EQUIP_EVER",
    "ERR_NO_SLOT_AVAILABLE",
    "ERR_2HANDED_EQUIPPED",
    "ERR_2HSKILLNOTFOUND",
    "ERR_WRONG_BAG_TYPE",
    "ERR_WRONG_BAG_TYPE",
    "ERR_ITEM_MAX_COUNT",
    "ERR_NO_SLOT_AVAILABLE",
    "ERR_CANT_STACK",
    "ERR_NOT_EQUIPPABLE",
    "ERR_CANT_SWAP",
    "ERR_SLOT_EMPTY",
    "ERR_ITEM_NOT_FOUND",
    "ERR_DROP_BOUND_ITEM",
    "ERR_OUT_OF_RANGE",
    "ERR_TOO_FEW_TO_SPLIT",
    "ERR_SPLIT_FAILED",
    "ERR_SPELL_FAILED_REAGENTS_GENERIC",
    "ERR_NOT_ENOUGH_MONEY",
    "ERR_NOT_A_BAG",
    "ERR_DESTROY_NONEMPTY_BAG",
    "ERR_NOT_OWNER",
    "ERR_ONLY_ONE_QUIVER",
    "ERR_NO_BANK_SLOT",
    "ERR_NO_BANK_HERE",
    "ERR_ITEM_LOCKED",
    "ERR_GENERIC_STUNNED",
    "ERR_PLAYER_DEAD",
    "ERR_CLIENT_LOCKED_OUT",
    "ERR_INTERNAL_BAG_ERROR",
    "ERR_ONLY_ONE_BOLT",
    "ERR_ONLY_ONE_AMMO",
    "ERR_CANT_WRAP_STACKABLE",
    "ERR_CANT_WRAP_EQUIPPED",
    "ERR_CANT_WRAP_WRAPPED",
    "ERR_CANT_WRAP_BOUND",
    "ERR_CANT_WRAP_UNIQUE",
    "ERR_CANT_WRAP_BAGS",
    "ERR_LOOT_GONE",
    "ERR_INV_FULL",
    "ERR_BANK_FULL",
    "ERR_VENDOR_SOLD_OUT",
    "ERR_BAG_FULL",
    "ERR_ITEM_NOT_FOUND",
    "ERR_CANT_STACK",
    "ERR_BAG_FULL",
    "ERR_VENDOR_SOLD_OUT",
    "ERR_OBJECT_IS_BUSY",
    "ERR_CANT_BE_DISENCHANTED",
    "ERR_NOT_IN_COMBAT",
    "ERR_NOT_WHILE_DISARMED",
    "ERR_BAG_FULL",
    "ERR_CANT_EQUIP_RANK",
    "ERR_CANT_EQUIP_REPUTATION",
    "ERR_TOO_MANY_SPECIAL_BAGS",
    "ERR_LOOT_CANT_LOOT_THAT_NOW",
    "ERR_ITEM_UNIQUE_EQUIPPABLE",
    "ERR_VENDOR_MISSING_TURNINS",
    "ERR_NOT_ENOUGH_HONOR_POINTS",
    "ERR_NOT_ENOUGH_ARENA_POINTS",
    "ERR_ITEM_MAX_COUNT_SOCKETED",
    "ERR_MAIL_BOUND_ITEM",
    "ERR_INTERNAL_BAG_ERROR",
    "ERR_BAG_FULL",
    "ERR_ITEM_MAX_COUNT_EQUIPPED_SOCKETED",
    "ERR_ITEM_UNIQUE_EQUIPPABLE_SOCKETED",
    "ERR_TOO_MUCH_GOLD",
    "ERR_NOT_DURING_ARENA_MATCH",
    "ERR_TRADE_BOUND_ITEM",
    "ERR_CANT_EQUIP_RATING",
    "",
    "ERR_NOT_SAME_ACCOUNT",
    "",
    "ERR_ITEM_MAX_LIMIT_CATEGORY_COUNT_EXCEEDED_IS",
    "ERR_ITEM_MAX_LIMIT_CATEGORY_SOCKETED_EXCEEDED_IS",
    "ERR_SCALING_STAT_ITEM_LEVEL_EXCEEDED",
    "ERR_PURCHASE_LEVEL_TOO_LOW",
    "ERR_CANT_EQUIP_NEED_TALENT",
    "ERR_ITEM_MAX_LIMIT_CATEGORY_EQUIPPED_EXCEEDED_IS",
    "ERR_SHAPESHIFT_FORM_CANNOT_EQUIP",
    "ERR_ITEM_INVENTORY_FULL_SATCHEL",
};
} // namespace

std::string_view inventoryErrorKey(std::uint8_t error) {
    return error < kInventoryErrors.size() ? kInventoryErrors[error] : "ERR_BAG_FULL";
}

std::vector<std::uint8_t> buildItemTextQuery(std::uint64_t item) {
    core::ByteWriter w;
    w.put(item);
    return std::move(w).data();
}

std::expected<ItemTextResponse, std::string> parseItemTextResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ItemTextResponse out;
    out.more = r.getOr<std::uint8_t>(0) != 0;
    if (!r.ok()) {
        return std::unexpected("truncated item text response");
    }
    if (out.more) {
        return out; // the client's handler stops at the flag (0x00635A40)
    }
    out.item = r.getOr<std::uint64_t>(0);
    while (r.ok()) {
        const auto c = r.getOr<std::uint8_t>(0);
        if (c == 0) {
            return out;
        }
        out.text.push_back(static_cast<char>(c));
    }
    return std::unexpected("item text is not NUL-terminated");
}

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
