#pragma once

// A pet's action bar: what the server says the pet can do (SMSG_PET_SPELLS) and how the client tells it
// to do something (CMSG_PET_ACTION). Read out of Wow.exe build 12340; docs/re/action-bar.md "The pet bar".

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

inline constexpr std::size_t kPetActionSlots = 10;

// A pet action slot is an id in the low 24 bits and its kind in bits 24..29 (the top two bits are the
// autocast state of a spell). orig: the switch on `(slot >> 24) & 0x3F` in 0x005D4210 / GetPetActionInfo.
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace pet_action {
inline constexpr std::uint8_t Reaction = 6; // id: 0 passive, 1 defensive, 2 aggressive (PET_MODE_*)
inline constexpr std::uint8_t Command = 7;  // id: 0 stay (WAIT), 1 follow, 2 attack, 3 dismiss (PET_ACTION_*)
// NOLINTEND(readability-identifier-naming)
inline constexpr std::uint8_t kCommandStay = 0, kCommandFollow = 1, kCommandAttack = 2, kCommandDismiss = 3;
} // namespace pet_action
[[nodiscard]] constexpr std::uint32_t petActionId(std::uint32_t slot) { return slot & 0x00FFFFFF; }
[[nodiscard]] constexpr std::uint8_t petActionKind(std::uint32_t slot) { return (slot >> 24) & 0x3F; }
// The spell-kind test the original uses in 0x005D3FD0 (slot usable) and 0x005D5280 (cooldown): kind 1 or
// 8..0x11. Unlike isPetSpellAction it includes an empty spell slot (id 0, e.g. 0x01000000): the original still
// enters the spell branch for it, so the slot is not usable, but its cooldown reads as enabled. T-0512 live
// parity on Owhunt's boar (slot 7 = 0x01000000) pinned both behaviours.
[[nodiscard]] constexpr bool petActionKindIsSpell(std::uint8_t kind) {
    return kind == 1 || (kind >= 8 && kind <= 0x11);
}
// A spell slot with a non-zero id (0x81 disabled, 0xC1 enabled autocast set the top two bits).
[[nodiscard]] constexpr bool isPetSpellAction(std::uint32_t slot) {
    return petActionId(slot) != 0 && petActionKindIsSpell(petActionKind(slot));
}
// The top two bits of a spell slot: allowed to autocast, and autocast on (0x005D4EC0's two flag tests).
[[nodiscard]] constexpr bool petAutoCastAllowed(std::uint32_t slot) { return (slot & 0x80000000u) != 0; }
[[nodiscard]] constexpr bool petAutoCastEnabled(std::uint32_t slot) { return (slot & 0x40000000u) != 0; }

struct PetSpellCooldown {
    std::uint32_t spellId = 0;
    std::uint16_t category = 0;
    std::uint32_t cooldownMs = 0, categoryCooldownMs = 0;
    bool onHold = false; // the category cooldown's top bit (the client passes it on separately)
};

// SMSG_PET_SPELLS: u64 pet guid (0: no pet any more, nothing follows); u16 family, u32 duration, u32 state
// (react state in the low byte, command state in the next); 10 x u32 action slots; u8 count + count x u32
// spells (with their autocast state in the top byte); u8 count + count x (u32 spell, u16 category, u32
// cooldown, u32 category cooldown). orig: 0x005D6B90.
struct PetSpells {
    std::uint64_t pet = 0;
    std::uint16_t family = 0;
    std::uint32_t durationMs = 0; // 0: permanent
    std::uint32_t state = 0;
    std::array<std::uint32_t, kPetActionSlots> actions{};
    std::vector<std::uint32_t> spells;
    std::vector<PetSpellCooldown> cooldowns;

    [[nodiscard]] std::uint8_t reactState() const { return static_cast<std::uint8_t>(state); }
    [[nodiscard]] std::uint8_t commandState() const { return static_cast<std::uint8_t>(state >> 8); }
};
[[nodiscard]] std::expected<PetSpells, std::string> parsePetSpells(std::span<const std::uint8_t> payload);

// CMSG_PET_ACTION: u64 pet guid, u32 the slot's action as it is, u64 target (the player's target unless the
// action names another). orig: 0x005D4210, for every kind of slot (spells, commands and reactions).
[[nodiscard]] std::vector<std::uint8_t> buildPetAction(std::uint64_t pet, std::uint32_t action, std::uint64_t target);

} // namespace ow::net
