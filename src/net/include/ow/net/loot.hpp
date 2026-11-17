#pragma once

// Opening things and taking what is in them: the loot window, group rolls, and the "hello" packets the
// client sends when the player right-clicks a unit or a game object.
//
// Every layout is read out of Wow.exe (build 12340); the server handlers all go through one dispatcher,
// 0x006D84F0, which drops every loot packet while there is no active player. See docs/protocol/loot.md.
//
// Leniency (AGENTS.md §9): the client's handlers never look at the end of the packet, so trailing bytes
// are kept here as well; a packet too short for the fields the client reads is refused, since the
// client would act on fields it never received.

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::net {

// The client's loot table (0x00C9D340) has 18 rows of 24 bytes; SMSG_LOOT_RESPONSE's item count is
// clamped to this (0x006D53B0: `if (0x12 < count) count = 0x12`).
inline constexpr std::size_t kMaxLootSlots = 18;

// SMSG_LOOT_RESPONSE's loot type byte. The client tests only the values below; the names are
// AzerothCore's (LootType), the meaning of each value the client gives it is in the comments.
namespace lootKind {
inline constexpr std::uint8_t kNone = 0;   // a refusal: an error byte (LootError) may follow
inline constexpr std::uint8_t kCorpse = 1; // accepted only for the guid we asked for with CMSG_LOOT
inline constexpr std::uint8_t kPickpocketing = 2;
inline constexpr std::uint8_t kFishing = 3;
inline constexpr std::uint8_t kDisenchanting = 4;
inline constexpr std::uint8_t kSkinning = 6;
inline constexpr std::uint8_t kProspecting = 7;
inline constexpr std::uint8_t kMilling = 8;
// The types 0x006D53B0 accepts while no loot is open (they come from a spell, not from CMSG_LOOT).
[[nodiscard]] constexpr bool opensWithoutRequest(std::uint8_t type) noexcept {
    return type == kPickpocketing || type == kFishing || type == kDisenchanting || type == kSkinning ||
           type == kProspecting || type == kMilling;
}
} // namespace lootKind

// One row of the loot table. The wire order is itemId, count, displayId, randomSuffix,
// randomPropertyId; the client stores them at +0, +8, +4, +0xC, +0x10 (count/displayId by the
// AzerothCore writer's order, LootItem's operator<<).
struct LootItem {
    std::uint8_t slot = 0; // index into the 18-row table; not bounds-checked by the client
    std::uint32_t itemId = 0;
    std::uint32_t count = 0;
    std::uint32_t displayId = 0;
    std::uint32_t randomSuffix = 0;
    std::uint32_t randomPropertyId = 0;
    std::uint8_t slotType = 0; // 0 may take, 1 roll (error 0x1BB), 2 master looter, 3 locked, 4 owner
};

// SMSG_LOOT_RESPONSE (0x006D53B0): u64 guid, u8 type; type 0 is a refusal with an optional error
// byte; anything else carries u32 money, u8 count (clamped to 18) and that many items.
struct LootResponse {
    std::uint64_t guid = 0; // a full u64 (GetGuid64)
    std::uint8_t type = 0;
    std::optional<std::uint8_t> error; // type 0 only, when the server sent it
    std::uint32_t money = 0;           // copper
    std::vector<LootItem> items;
};
[[nodiscard]] std::expected<LootResponse, std::string> parseLootResponse(std::span<const std::uint8_t> payload);

// SMSG_LOOT_RELEASE_RESPONSE (0x006D59E0): u64 guid, u8 flag; the client closes the window only when
// the flag is non-zero and the guid is the one it is looting.
struct LootReleaseResponse {
    std::uint64_t guid = 0;
    std::uint8_t closed = 0;
};
[[nodiscard]] std::expected<LootReleaseResponse, std::string>
parseLootReleaseResponse(std::span<const std::uint8_t> payload);

// SMSG_LOOT_REMOVED (0x006D5860): u8 slot, cleared from the open window.
[[nodiscard]] std::expected<std::uint8_t, std::string> parseLootRemoved(std::span<const std::uint8_t> payload);

// SMSG_LOOT_MONEY_NOTIFY (0x006CECA0): u32 copper, u8 sole looter (1 "You loot %s", 0 "Your share of
// the loot is %s"); nothing is printed for 0 copper.
struct LootMoneyNotify {
    std::uint32_t amount = 0;
    std::uint8_t soleLooter = 0;
};
[[nodiscard]] std::expected<LootMoneyNotify, std::string> parseLootMoneyNotify(std::span<const std::uint8_t> payload);

// SMSG_LOOT_ITEM_NOTIFY (0x006CED80): read and dropped by the client (u64, u8, u8, u32).
struct LootItemNotify {
    std::uint64_t guid = 0;
    std::uint8_t unknown1 = 0, unknown2 = 0;
    std::uint32_t unknown3 = 0;
};
[[nodiscard]] std::expected<LootItemNotify, std::string> parseLootItemNotify(std::span<const std::uint8_t> payload);

// SMSG_LOOT_SLOT_CHANGED (0x006D58D0): u64 guid, u8 slot, then - read only when the guid is the loot we
// have open - u32 itemId, displayId, randomSuffix, randomPropertyId, count (a different order from the
// response). The client skips the rest of the packet for any other guid, so `item` is empty when the
// five fields are not all there.
struct LootSlotChanged {
    std::uint64_t guid = 0;
    std::uint8_t slot = 0;
    std::optional<LootItem> item;
};
[[nodiscard]] std::expected<LootSlotChanged, std::string> parseLootSlotChanged(std::span<const std::uint8_t> payload);

// The item a group roll is about; every roll packet begins with the loot guid and the slot.
struct RollItem {
    std::uint64_t lootGuid = 0;
    std::uint32_t slot = 0;
    std::uint32_t itemId = 0;
    std::uint32_t randomSuffix = 0;
    std::uint32_t randomPropertyId = 0;
};

// SMSG_LOOT_START_ROLL (0x006FB2C0): u64 guid, u32 map (the client drops the roll unless it is the map
// we are on), u32 slot, itemId, randomSuffix, randomPropertyId, count, countdown ms, u8 vote mask.
struct LootStartRoll {
    RollItem item;
    std::uint32_t map = 0;
    std::uint32_t count = 0;
    std::uint32_t countdownMs = 0;
    std::uint8_t voteMask = 0;
};
[[nodiscard]] std::expected<LootStartRoll, std::string> parseLootStartRoll(std::span<const std::uint8_t> payload);

// SMSG_LOOT_ROLL (0x006FAE40): u64 guid, u32 slot, u64 roller, u32 itemId, randomSuffix,
// randomPropertyId, u8 roll number, u8 roll type, u8 auto-pass.
struct LootRoll {
    RollItem item;
    std::uint64_t roller = 0;
    std::uint8_t rollNumber = 0;
    std::uint8_t rollType = 0;
    bool autoPass = false;
};
[[nodiscard]] std::expected<LootRoll, std::string> parseLootRoll(std::span<const std::uint8_t> payload);

// SMSG_LOOT_ROLL_WON (0x006FBB10): u64 guid, u32 slot, itemId, randomSuffix, randomPropertyId,
// u64 winner, u8 roll number, u8 roll type.
struct LootRollWon {
    RollItem item;
    std::uint64_t winner = 0;
    std::uint8_t rollNumber = 0;
    std::uint8_t rollType = 0;
};
[[nodiscard]] std::expected<LootRollWon, std::string> parseLootRollWon(std::span<const std::uint8_t> payload);

// SMSG_LOOT_ALL_PASSED (0x006FB600): u64 guid, u32 slot, itemId, randomPropertyId, randomSuffix (the
// last two the other way round from the roll packets).
[[nodiscard]] std::expected<RollItem, std::string> parseLootAllPassed(std::span<const std::uint8_t> payload);

// SMSG_LOOT_MASTER_LIST (0x006FA690): u8 count, then that many u64 guids - the players the master
// looter may give an item to. The client files them into a 40-entry table by raid subgroup; it writes the n-th
// guid outside a raid without a bound check, so a count over 40 would overwrite what follows the table.
[[nodiscard]] std::expected<std::vector<std::uint64_t>, std::string>
parseLootMasterList(std::span<const std::uint8_t> payload);

// SMSG_LOOT_LIST (0x0071CA50 -> 0x0071BC00): u64 creature, then two packed guids the client keeps on the unit
// (+0xC40 the master looter, +0xC48 the looter; the unit tooltip's MASTER_LOOTER and LOOTER lines). The client
// skips the rest when the creature is not a unit it knows.
struct LootList {
    std::uint64_t creature = 0;
    std::uint64_t masterLooter = 0;
    std::uint64_t looter = 0;
};
[[nodiscard]] std::expected<LootList, std::string> parseLootList(std::span<const std::uint8_t> payload);

// Client -> server. Each is PutUInt32(opcode) and the fields below.
[[nodiscard]] std::vector<std::uint8_t> buildLoot(std::uint64_t guid);             // CMSG_LOOT, 0x006DAC40
[[nodiscard]] std::vector<std::uint8_t> buildLootMoney();                          // CMSG_LOOT_MONEY, 0x006D4B90
[[nodiscard]] std::vector<std::uint8_t> buildLootRelease(std::uint64_t guid);      // CMSG_LOOT_RELEASE, 0x00523640
[[nodiscard]] std::vector<std::uint8_t> buildAutostoreLootItem(std::uint8_t slot); // 0x006D2C20
// CMSG_LOOT_ROLL (0x006FAFD0): u64 loot guid, u32 slot, u8 roll type (0 pass, 1 need, 2 greed,
// 3 disenchant).
[[nodiscard]] std::vector<std::uint8_t> buildLootRoll(std::uint64_t lootGuid, std::uint32_t slot,
                                                      std::uint8_t rollType);
// CMSG_LOOT_MASTER_GIVE (0x005893A0): u64 loot guid, u8 the server's table slot, u64 the player given it.
[[nodiscard]] std::vector<std::uint8_t> buildLootMasterGive(std::uint64_t lootGuid, std::uint8_t slot,
                                                            std::uint64_t target);
// CMSG_GROUP_INVITE (0x006D4300 from InviteUnit): CString name, u32 flags (InviteUnit's arguments 2..4 set 2, 4, 8).
// CMSG_GROUP_ACCEPT (0x006D4450 from AcceptGroup): u32 flags, the same bits.
[[nodiscard]] std::vector<std::uint8_t> buildGroupInvite(std::string_view name, std::uint32_t flags = 0);
[[nodiscard]] std::vector<std::uint8_t> buildGroupAccept(std::uint32_t flags = 0);
[[nodiscard]] std::vector<std::uint8_t> buildGameObjUse(std::uint64_t guid);      // 0x007116C0
[[nodiscard]] std::vector<std::uint8_t> buildGossipHello(std::uint64_t guid);     // 0x006D1E20
[[nodiscard]] std::vector<std::uint8_t> buildQuestGiverHello(std::uint64_t guid); // 0x006D1EA0

} // namespace ow::net
