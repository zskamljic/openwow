#pragma once

// The small server messages around the character: a power tick (mana, rage, energy, ...), the
// experience gain and the exploration discovery, an item the server pushes into our bags, and an
// enchantment it applies.
//
// Every layout below was read out of the original client, not from a protocol description:
//
//   * SMSG_POWER_UPDATE (0x480): 0x007236C0, which hands the value to CGUnit_C::SetPower
//     (0x00722C50) - that clamps it to the unit's maximum for the power type;
//   * SMSG_LOG_XPGAIN (0x1D0): 0x0050C720, the XP gain and the client's own "you gain N
//     experience" text;
//   * SMSG_EXPLORATION_EXPERIENCE (0x1F8): 0x006E2E90's case, which shows "Discovered %s" and, in
//     a second message (0x14E), the experience;
//   * SMSG_ITEM_PUSH_RESULT (0x166): 0x006E2E90's other case (docs/protocol/items.md);
//   * SMSG_ENCHANTMENTLOG (0x1D7): 0x00751050.
//
// Cross-checked field by field against AzerothCore's writers (Player::SendLogXPGain,
// Player::SendExplorationExperience, Player::SendItemPushResult, Unit::SendEnchantmentLog); the
// client wins where they would differ. docs/protocol/logs.md.
//
// The two combat logs that also feed the floating text (SMSG_ENVIRONMENTAL_DAMAGE_LOG and
// SMSG_SPELLENERGIZELOG) are in combat.hpp, next to the events they become.

#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace ow::net {

// SMSG_POWER_UPDATE: **packed** guid unit, u8 power type, u32 value. The server sends it for a
// mana/rage/energy/happiness/runic tick or a rage gain from a swing, usually between two update
// blocks. orig: 0x007236C0, which finds the unit and hands the value to CGUnit_C::SetPower
// (0x00722C50); that clamps it to the unit's maximum for the type (`if (max < value) value = max`)
// and writes it to the unit's own power array, which mirrors UNIT_FIELD_POWER1 + type. The handler
// filters nothing; this build has a field only for types 0..6, so a higher type has nowhere to go
// and openwow drops it.
struct PowerUpdate {
    std::uint64_t unit = 0;
    std::uint8_t powerType = 0;
    std::uint32_t value = 0;
};
[[nodiscard]] std::expected<PowerUpdate, std::string> parsePowerUpdate(std::span<const std::uint8_t> payload);

// The power types 3.3.5a has a UNIT_FIELD_POWER field for (0..6).
namespace power {
inline constexpr std::uint8_t kMana = 0;
inline constexpr std::uint8_t kRage = 1;
inline constexpr std::uint8_t kFocus = 2;
inline constexpr std::uint8_t kEnergy = 3;
inline constexpr std::uint8_t kHappiness = 4;
inline constexpr std::uint8_t kRunes = 5;
inline constexpr std::uint8_t kRunicPower = 6;
inline constexpr std::uint8_t kMaxType = kRunicPower;
} // namespace power

// SMSG_LOG_XPGAIN: full u64 victim (0 for quest and exploration xp), u32 total xp, u8 type
// (0 kill, 1 non-kill), and **only for type 0** u32 base xp and f32 group bonus rate, then u8
// recruit-a-friend bonus. orig: 0x0050C720 (a 14-byte payload in the 2026-10-13 capture: two
// non-kill gains).
struct XpGain {
    std::uint64_t victim = 0;
    std::uint32_t total = 0;
    std::uint8_t type = 0; // 0 a kill (base and group rate follow), 1 quest/other (they do not)
    std::uint32_t base = 0;
    float groupRate = 1.0f; // 1.0 when the packet carries none, as the client's local starts
    std::uint8_t recruitAFriend = 0;
};
[[nodiscard]] std::expected<XpGain, std::string> parseLogXpGain(std::span<const std::uint8_t> payload);

// SMSG_EXPLORATION_EXPERIENCE: u32 AreaTable id, u32 xp. orig: 0x006E2E90's 0x1F8 case.
struct ExplorationExperience {
    std::uint32_t area = 0;
    std::uint32_t xp = 0;
};
[[nodiscard]] std::expected<ExplorationExperience, std::string>
parseExplorationExperience(std::span<const std::uint8_t> payload);

// SMSG_ITEM_PUSH_RESULT: full u64 player, u32 received (0 looted, 1 from an NPC), u32 created,
// u32 show in chat, u8 bag, u32 slot, u32 item entry, u32 suffix factor, u32 random property,
// u32 count, u32 count in inventory. orig: 0x006E2E90's 0x166 case. A bag of 0xFF is the
// backpack; the client only shows the line (and plays the sound) when `showInChat` is set.
struct ItemPushResult {
    std::uint64_t player = 0;
    std::uint32_t received = 0, created = 0, showInChat = 0;
    std::uint8_t bag = 0;
    std::uint32_t slot = 0, itemEntry = 0, suffixFactor = 0, randomProperty = 0, count = 0, countInInventory = 0;
};
[[nodiscard]] std::expected<ItemPushResult, std::string> parseItemPushResult(std::span<const std::uint8_t> payload);

// SMSG_ENCHANTMENTLOG: packed guid target, packed guid caster, u32 item entry, u32 enchant spell.
// orig: 0x00751050.
struct EnchantmentLog {
    std::uint64_t target = 0, caster = 0;
    std::uint32_t itemEntry = 0, enchantSpell = 0;
};
[[nodiscard]] std::expected<EnchantmentLog, std::string> parseEnchantmentLog(std::span<const std::uint8_t> payload);

} // namespace ow::net
