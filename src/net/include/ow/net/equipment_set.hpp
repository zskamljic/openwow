#pragma once

// The equipment manager's packets (T-0434; docs/protocol/items.md "Equipment sets", docs/re/equipment-sets.md).
// Registered by 0x005AFBB0 (EquipmentManager.cpp). A set's 19 item guids are the equipment slots 0..18: 0 for a slot
// the set leaves empty, 1 for one it ignores (kIgnoredSlot), else the item's guid.

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::net {

inline constexpr std::size_t kEquipmentSetSlots = 19;       // the equipment slots 0..18
inline constexpr std::size_t kMaxEquipmentSets = 10;        // the client keeps at most ten (0x005AF460)
inline constexpr std::uint64_t kIgnoredSlot = 1;            // a slot the set leaves as it is
inline constexpr std::size_t kEquipmentSetNameSize = 0x80;  // record +0x114
inline constexpr std::size_t kEquipmentSetIconSize = 0x100; // record +0x14

struct EquipmentSetRecord {
    std::uint64_t guid = 0;  ///< the server's id for the set (record +8); 0 until SMSG_EQUIPMENT_SET_SAVED gives one
    std::uint32_t index = 0; ///< its slot 0..9 (record +0x10): what an action slot of type 0x20 names
    std::string name;        ///< record +0x114
    std::string icon;        ///< a texture name in Interface\Icons, record +0x14
    std::array<std::uint64_t, kEquipmentSetSlots> items{}; ///< record +0x198
    bool unsaved = false; ///< record +0x230, the client's own: sent as new, no SMSG_EQUIPMENT_SET_SAVED yet
};

// SMSG_EQUIPMENT_SET_LIST (0x4BC, 0x005AF490): u32 count, then per set a packed guid, u32 index, the name (a 0x80
// buffer), the icon (0x100) and 19 packed item guids. The client reads at most ten sets and stops there; it reads as
// leniently as ever (0x0047B480: past the end, or past a string too long for its buffer, everything reads as zero).
struct EquipmentSetList {
    std::uint32_t count = 0;
    std::vector<EquipmentSetRecord> sets; ///< min(count, 10)
    bool past = false;                    ///< a read went past the packet's end (for the log)
};
[[nodiscard]] EquipmentSetList parseEquipmentSetList(std::span<const std::uint8_t> payload);

// SMSG_EQUIPMENT_SET_SAVED (0x137, 0x005AF6C0 -> 0x005AE760): u32 index, packed guid: the set with that index now has
// that guid (0 deletes it).
struct EquipmentSetSaved {
    std::uint32_t index = 0;
    std::uint64_t guid = 0;
};
[[nodiscard]] EquipmentSetSaved parseEquipmentSetSaved(std::span<const std::uint8_t> payload);

// SMSG_EQUIPMENT_SET_USE_RESULT (0x4D6, 0x005AF710): u8 result, 0 for success (4: the bags are full).
[[nodiscard]] std::uint8_t parseEquipmentSetUseResult(std::span<const std::uint8_t> payload);

// CMSG_EQUIPMENT_SET_SAVE (0x4BD, 0x005ADE50): packed set guid, u32 index, the name and the icon (zero-terminated)
// and the 19 packed item guids.
[[nodiscard]] std::vector<std::uint8_t> buildEquipmentSetSave(const EquipmentSetRecord& set);
// CMSG_DELETEEQUIPMENT_SET (0x13E, 0x005AE260): the set's packed guid.
[[nodiscard]] std::vector<std::uint8_t> buildDeleteEquipmentSet(std::uint64_t guid);

// One slot of CMSG_EQUIPMENT_SET_USE: the item to wear there (0 empty the slot, kIgnoredSlot leave it) and where it
// is now (a bag as in inventory.hpp: 255 the player's own slots, 19..22 and 67..73 a bag's inventory slot).
struct EquipmentSetUseSlot {
    std::uint64_t item = kIgnoredSlot;
    std::uint8_t bag = 0, slot = 0;
};
// CMSG_EQUIPMENT_SET_USE (0x4D5, 0x005ADA20): 19 x (packed guid, u8 bag, u8 slot).
[[nodiscard]] std::vector<std::uint8_t>
buildEquipmentSetUse(const std::array<EquipmentSetUseSlot, kEquipmentSetSlots>& slots);

} // namespace ow::net
