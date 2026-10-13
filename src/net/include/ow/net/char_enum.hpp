#pragma once

// SMSG_CHAR_ENUM (character select list), 3.3.5a layout. docs/protocol/world.md.

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

struct CharacterEquipment {
    std::uint32_t displayId = 0;
    std::uint8_t inventoryType = 0;
    std::uint32_t enchantAuraId = 0;
};

struct CharacterInfo {
    std::uint64_t guid = 0;
    std::string name;
    std::uint8_t race = 0, cls = 0, gender = 0;
    std::uint8_t skin = 0, face = 0, hairStyle = 0, hairColor = 0, facialHair = 0;
    std::uint8_t level = 0;
    std::uint32_t zone = 0, map = 0;
    float x = 0, y = 0, z = 0;
    std::uint32_t guildId = 0;
    std::uint32_t flags = 0;
    std::uint32_t customizeFlags = 0;
    bool firstLogin = false;
    std::uint32_t petDisplayId = 0, petLevel = 0, petFamily = 0;
    std::array<CharacterEquipment, 23> equipment{}; // equipment slots 0-18 plus 4 bags
};

std::expected<std::vector<CharacterInfo>, std::string> parseCharEnum(std::span<const std::uint8_t> payload);

// CMSG_CHAR_CREATE: name, then race, class, gender, skin, face, hair style, hair colour, facial hair, outfit.
struct NewCharacter {
    std::string name;
    std::uint8_t race = 1, cls = 1, gender = 0; // human warrior, male
    std::uint8_t skin = 0, face = 0, hairStyle = 0, hairColor = 0, facialHair = 0, outfit = 0;
};
std::vector<std::uint8_t> buildCharCreate(const NewCharacter& c);
// SMSG_CHAR_CREATE carries one result byte; this is success.
inline constexpr std::uint8_t kCharCreateSuccess = 0x2F;

} // namespace ow::net
