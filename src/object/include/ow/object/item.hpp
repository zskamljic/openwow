#pragma once

// The item-field questions several modules ask of an item object, answered once: the UI's inventory functions and
// the app's spell bar used to have different answers for Item_IsSoulbound (T-0538).

#include "ow/core/function_ref.hpp"
#include "ow/net/query.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"

#include <cstdint>

namespace ow::object {

// The item's enchantment fields are three u32 each, in ITEM_FIELD_ENCHANTMENT_1_1.._3_1 (0x00708520).
inline constexpr std::uint32_t kItemEnchantSlots = 12;

// Item_IsSoulbound (orig: 0x00708520): ITEM_FIELD_FLAGS bit 0, or an enchantment in any of the item's 12 slots
// whose SpellItemEnchantment flags have bit 0 (0x007073E0), except for a charter (ItemStats flags 0x2000).
// `enchantFlags(id)` returns that DBC row's flags (0 when there is no row); callers own the table lookup.
[[nodiscard]] inline bool isSoulbound(const Object& item, const net::ItemStats* stats,
                                      core::FunctionRef<std::uint32_t(std::uint32_t)> enchantFlags) {
    if ((item.u32(net::uf::ITEM_FIELD_FLAGS) & net::item_flag::Soulbound) != 0) {
        return true;
    }
    if (stats != nullptr && (stats->flags & net::item_flag::Charter) != 0) {
        return false;
    }
    for (std::uint32_t s = 0; s < kItemEnchantSlots; ++s) {
        const auto id = item.u32(static_cast<std::uint16_t>(net::uf::ITEM_FIELD_ENCHANTMENT_1_1 + (s * 3)));
        if (id != 0 && (enchantFlags(id) & net::item_flag::EnchantBinds) != 0) {
            return true;
        }
    }
    return false;
}

} // namespace ow::object
