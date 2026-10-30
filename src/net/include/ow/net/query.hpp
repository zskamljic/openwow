#pragma once

// The name caches' queries: who a player is (CMSG_NAME_QUERY) and what a creature entry is
// (CMSG_CREATURE_QUERY). The client keeps the answers in its DBCache (orig: the handlers
// 0x006357D0 and 0x00635190 -> CreatureStats reader 0x0098D4C0); docs/protocol/world.md.

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// SMSG_NAME_QUERY_RESPONSE: packed guid, u8 status (0 = found), then name, realm (empty unless
// cross-realm), u8 race, u8 gender, u8 class, u8 declined (+ 5 declined names when set).
struct PlayerName {
    std::uint64_t guid = 0;
    bool found = false; // false: the server doesn't know the guid; the fields below are empty
    std::string name, realm;
    std::uint8_t race = 0, gender = 0, cls = 0;
};
std::vector<std::uint8_t> buildNameQuery(std::uint64_t guid);
std::expected<PlayerName, std::string> parseNameQueryResponse(std::span<const std::uint8_t> payload);

// SMSG_CREATURE_QUERY_RESPONSE: u32 entry (bit 31 set = unknown entry, nothing follows), four names
// (only the first is used in 3.3.5a), subname ("<Innkeeper>"), cursor icon, u32 type flags, type
// (CreatureType.dbc), family (CreatureFamily.dbc), rank (0 normal, 1 elite, 2 rare elite, 3 boss,
// 4 rare), ... The rest (kill credit, display ids, modifiers, quest items) is not read.
struct CreatureName {
    std::uint32_t entry = 0;
    bool found = false;
    std::string name, subName, icon;
    std::uint32_t typeFlags = 0, type = 0, family = 0, rank = 0;
};
std::vector<std::uint8_t> buildCreatureQuery(std::uint32_t entry, std::uint64_t guid);
std::expected<CreatureName, std::string> parseCreatureQueryResponse(std::span<const std::uint8_t> payload);

// SMSG_ITEM_QUERY_SINGLE_RESPONSE: u32 entry (bit 31 set = unknown entry, nothing follows), then the item's record
// as the client's cache reads it (orig: the handler 0x006354D0 -> ItemStats::Read @ 0x0098D910;
// docs/protocol/items.md). CMSG_ITEM_QUERY_SINGLE asks with the entry alone (4 bytes, as the original sends it).
struct ItemStats {
    static constexpr std::size_t kMaxStats = 10;
    struct Stat {
        std::uint32_t type = 0;
        std::int32_t value = 0;
    };
    struct Damage {
        float min = 0.0f, max = 0.0f;
        std::uint32_t school = 0;
    };
    struct Spell {
        std::uint32_t id = 0, trigger = 0;
        std::int32_t charges = 0, cooldown = 0;
        std::uint32_t category = 0;
        std::int32_t categoryCooldown = 0;
    };
    struct Socket {
        std::uint32_t colour = 0, content = 0;
    };
    std::uint32_t entry = 0;
    bool found = false; // false: the server has no such item; the rest is empty
    std::uint32_t itemClass = 0, subClass = 0;
    std::int32_t soundOverrideSubClass = -1;
    std::string name; // the first of the four; the others are empty in 3.3.5a
    std::uint32_t displayId = 0, quality = 0, flags = 0, flags2 = 0, buyPrice = 0, sellPrice = 0, inventoryType = 0;
    std::uint32_t allowableClass = 0, allowableRace = 0, itemLevel = 0, requiredLevel = 0, requiredSkill = 0;
    std::uint32_t requiredSkillRank = 0, requiredSpell = 0, requiredHonorRank = 0, requiredCityRank = 0;
    std::uint32_t requiredReputationFaction = 0, requiredReputationRank = 0;
    std::int32_t maxCount = 0, stackable = 0;
    std::uint32_t containerSlots = 0;
    std::vector<Stat> stats; // at most kMaxStats
    std::uint32_t scalingStatDistribution = 0, scalingStatValue = 0;
    std::array<Damage, 2> damage{};
    std::array<std::uint32_t, 7> armorAndResistances{}; // armor, then holy, fire, nature, frost, shadow, arcane
    std::uint32_t delay = 0;                            // ms between swings
    std::uint32_t ammoType = 0;
    float rangedModRange = 0.0f;
    std::array<Spell, 5> spells{};
    std::uint32_t bonding = 0;
    std::string description;
    std::uint32_t pageText = 0, language = 0, pageMaterial = 0, startQuest = 0, lockId = 0;
    std::int32_t material = 0; // -1 for consumables, as in Item.dbc
    std::uint32_t sheath = 0, randomProperty = 0, randomSuffix = 0, block = 0, itemSet = 0, maxDurability = 0;
    std::uint32_t area = 0, map = 0, bagFamily = 0, totemCategory = 0;
    std::array<Socket, 3> sockets{};
    std::uint32_t socketBonus = 0, gemProperties = 0, requiredDisenchantSkill = 0;
    float armorDamageModifier = 0.0f;
    std::uint32_t duration = 0, itemLimitCategory = 0, holiday = 0;
};
std::vector<std::uint8_t> buildItemQuery(std::uint32_t entry);
std::expected<ItemStats, std::string> parseItemQueryResponse(std::span<const std::uint8_t> payload);

struct GameObjectStats {
    std::uint32_t entry = 0;
    bool found = false;
    std::uint32_t type = 0, displayId = 0;
    std::array<std::string, 4> names{};
    std::string icon, castBarCaption, unknown;
    std::array<std::uint32_t, 24> data{};
    float size = 0.0f;
    std::array<std::uint32_t, 6> questItems{};
};
std::vector<std::uint8_t> buildGameObjectQuery(std::uint32_t entry, std::uint64_t guid);
std::expected<GameObjectStats, std::string> parseGameObjectQueryResponse(std::span<const std::uint8_t> payload);

struct GuildInfo {
    std::uint32_t id = 0;
    bool found = false;
    std::string name;
    std::array<std::string, 10> ranks{};
    std::uint32_t emblemStyle = 0, emblemColour = 0, borderStyle = 0, borderColour = 0, backgroundColour = 0,
                  rankCount = 0;
};
std::vector<std::uint8_t> buildGuildQuery(std::uint32_t guildId);
std::expected<GuildInfo, std::string> parseGuildQueryResponse(std::span<const std::uint8_t> payload);

struct PetName {
    std::uint32_t number = 0;
    bool found = false;
    std::string name;
    std::uint32_t timestamp = 0;
    bool hasDeclinedNames = false;
    std::array<std::string, 5> declinedNames{};
};
std::vector<std::uint8_t> buildPetNameQuery(std::uint32_t petNumber, std::uint64_t guid);
std::expected<PetName, std::string> parsePetNameQueryResponse(std::span<const std::uint8_t> payload);

// CMSG_SET_SELECTION: the guid we target, 0 when the target is cleared (orig: 0x00524BF0 / 0x005241B0).
std::vector<std::uint8_t> buildSetSelection(std::uint64_t guid);

} // namespace ow::net
