#include "ow/net/query.hpp"

#include <array>
#include <format>

#include "ow/core/bytes.hpp"
#include "ow/net/update_object.hpp"

namespace ow::net {

std::vector<std::uint8_t> buildNameQuery(std::uint64_t guid) {
    core::ByteWriter w;
    w.put(guid);
    return std::move(w).data();
}

std::expected<PlayerName, std::string> parseNameQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    PlayerName out;
    out.guid = readPackedGuid(r);
    const auto status = r.get<std::uint8_t>();
    if (!status) {
        return std::unexpected("name query response: truncated");
    }
    if (*status != 0) {
        return out; // 1: unknown guid; 2/3 are the client's own "deleted"/"unavailable" cases
    }
    auto name = r.cstring();
    auto realm = r.cstring();
    const auto race = r.get<std::uint8_t>();
    const auto gender = r.get<std::uint8_t>();
    const auto cls = r.get<std::uint8_t>();
    if (!name || !realm || !race || !gender || !cls) {
        return std::unexpected("name query response: truncated");
    }
    out.found = true;
    out.name = std::move(*name);
    out.realm = std::move(*realm);
    out.race = *race;
    out.gender = *gender;
    out.cls = *cls;
    return out; // the declined names (Russian clients) are not used
}

std::vector<std::uint8_t> buildCreatureQuery(std::uint32_t entry, std::uint64_t guid) {
    core::ByteWriter w;
    w.put(entry).put(guid);
    return std::move(w).data();
}

std::expected<CreatureName, std::string> parseCreatureQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto entry = r.get<std::uint32_t>();
    if (!entry) {
        return std::unexpected("creature query response: truncated");
    }
    CreatureName out;
    out.entry = *entry & 0x7FFFFFFFu;
    if ((*entry & 0x80000000u) != 0) {
        return out;
    }
    auto name = r.cstring();
    for (int i = 0; i < 3; ++i) {
        r.cstring(); // name2..name4, empty in 3.3.5a
    }
    const auto subName = r.cstring();
    const auto icon = r.cstring();
    // One declarator per statement, every one of them checked: a single `const auto a = r.get<...>(),
    // b = r.get<...>()` hid three unchecked optionals here, and `*optional` on a disengaged optional is
    // undefined behaviour (T-0132). tools/lint.py's optional-deref rule keeps it that way.
    const auto typeFlags = r.get<std::uint32_t>();
    const auto type = r.get<std::uint32_t>();
    const auto family = r.get<std::uint32_t>();
    const auto rank = r.get<std::uint32_t>();
    if (!name || !subName || !icon || !typeFlags || !type || !family || !rank) {
        return std::unexpected("creature query response: truncated");
    }
    out.found = true;
    out.name = std::move(*name);
    out.subName = *subName;
    out.icon = *icon;
    out.typeFlags = *typeFlags;
    out.type = *type;
    out.family = *family;
    out.rank = *rank;
    return out;
}

std::vector<std::uint8_t> buildSetSelection(std::uint64_t guid) {
    core::ByteWriter w;
    w.put(guid);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildItemQuery(std::uint32_t entry) {
    core::ByteWriter w;
    w.put(entry);
    return std::move(w).data();
}

namespace {

void parseItemHeader(core::ByteReader& r, ItemStats& out) {
    const auto u32 = [&r] { return r.getOr<std::uint32_t>(0); };
    const auto i32 = [&r] { return r.getOr<std::int32_t>(0); };
    out.itemClass = u32();
    out.subClass = u32();
    out.soundOverrideSubClass = i32();
    out.name = r.cstring().value_or("");
    for (int i = 0; i < 3; ++i) {
        (void)r.cstring(); // names 2..4, empty in 3.3.5a
    }
    out.displayId = u32();
    out.quality = u32();
    out.flags = u32();
    out.flags2 = u32();
    out.buyPrice = u32();
    out.sellPrice = u32();
    out.inventoryType = u32();
    out.allowableClass = u32();
    out.allowableRace = u32();
    out.itemLevel = u32();
    out.requiredLevel = u32();
    out.requiredSkill = u32();
    out.requiredSkillRank = u32();
    out.requiredSpell = u32();
    out.requiredHonorRank = u32();
    out.requiredCityRank = u32();
    out.requiredReputationFaction = u32();
    out.requiredReputationRank = u32();
    out.maxCount = i32();
    out.stackable = i32();
    out.containerSlots = u32();
}

std::expected<void, std::string> parseItemStatsAndScaling(core::ByteReader& r, ItemStats& out) {
    const auto u32 = [&r] { return r.getOr<std::uint32_t>(0); };
    const auto i32 = [&r] { return r.getOr<std::int32_t>(0); };
    // The client reads as many stats as the count says into room for ten; a count above ten is refused here.
    const auto statCount = u32();
    if (statCount > ItemStats::kMaxStats) {
        return std::unexpected(std::format("item query response: {} stats", statCount));
    }
    for (std::uint32_t i = 0; i < statCount; ++i) {
        ItemStats::Stat stat;
        stat.type = u32();
        stat.value = i32();
        out.stats.push_back(stat);
    }
    out.scalingStatDistribution = u32();
    out.scalingStatValue = u32();
    return {};
}

void parseItemDamageAndArmor(core::ByteReader& r, ItemStats& out) {
    const auto u32 = [&r] { return r.getOr<std::uint32_t>(0); };
    const auto f32 = [&r] { return r.getOr<float>(0.0f); };
    for (auto& d : out.damage) {
        d.min = f32();
        d.max = f32();
        d.school = u32();
    }
    for (auto& value : out.armorAndResistances) {
        value = u32();
    }
    out.delay = u32();
    out.ammoType = u32();
    out.rangedModRange = f32();
}

void parseItemSpells(core::ByteReader& r, ItemStats& out) {
    const auto u32 = [&r] { return r.getOr<std::uint32_t>(0); };
    const auto i32 = [&r] { return r.getOr<std::int32_t>(0); };
    for (auto& spell : out.spells) {
        spell.id = u32();
        spell.trigger = u32();
        spell.charges = i32();
        spell.cooldown = i32();
        spell.category = u32();
        spell.categoryCooldown = i32();
    }
}

void parseItemDescriptionAndTail(core::ByteReader& r, ItemStats& out) {
    const auto u32 = [&r] { return r.getOr<std::uint32_t>(0); };
    const auto i32 = [&r] { return r.getOr<std::int32_t>(0); };
    out.bonding = u32();
    out.description = r.cstring().value_or("");
    out.pageText = u32();
    out.language = u32();
    out.pageMaterial = u32();
    out.startQuest = u32();
    out.lockId = u32();
    out.material = i32();
    out.sheath = u32();
    out.randomProperty = u32();
    out.randomSuffix = u32();
    out.block = u32();
    out.itemSet = u32();
    out.maxDurability = u32();
    out.area = u32();
    out.map = u32();
    out.bagFamily = u32();
    out.totemCategory = u32();
}

void parseItemSocketsAndLimits(core::ByteReader& r, ItemStats& out) {
    const auto u32 = [&r] { return r.getOr<std::uint32_t>(0); };
    const auto f32 = [&r] { return r.getOr<float>(0.0f); };
    for (auto& socket : out.sockets) {
        socket.colour = u32();
        socket.content = u32();
    }
    out.socketBonus = u32();
    out.gemProperties = u32();
    out.requiredDisenchantSkill = u32();
    out.armorDamageModifier = f32();
    out.duration = u32();
    out.itemLimitCategory = u32();
    out.holiday = u32();
}

} // namespace

std::expected<ItemStats, std::string> parseItemQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto entry = r.get<std::uint32_t>();
    if (!entry) {
        return std::unexpected("item query response: truncated");
    }
    ItemStats out;
    out.entry = *entry & 0x7FFFFFFFu;
    if ((*entry & 0x80000000u) != 0) {
        return out;
    }
    parseItemHeader(r, out);
    if (auto statsRes = parseItemStatsAndScaling(r, out); !statsRes) {
        return std::unexpected(statsRes.error());
    }
    parseItemDamageAndArmor(r, out);
    parseItemSpells(r, out);
    parseItemDescriptionAndTail(r, out);
    parseItemSocketsAndLimits(r, out);
    if (!r.ok()) {
        return std::unexpected("item query response: truncated");
    }
    out.found = true;
    return out;
}

std::vector<std::uint8_t> buildGameObjectQuery(std::uint32_t entry, std::uint64_t guid) {
    core::ByteWriter w;
    w.put(entry).put(guid);
    return std::move(w).data();
}

namespace {

constexpr std::uint32_t kQueryNotFound = 0x80000000u;
constexpr std::uint32_t kQueryEntryMask = 0x7FFFFFFFu;

bool queryNotFound(std::uint32_t responseId) { return (responseId & kQueryNotFound) != 0; }

std::uint32_t queryEntry(std::uint32_t responseId) { return responseId & kQueryEntryMask; }

} // namespace

// orig: NetClient_HandleGameObjectQueryResponse @ 0x006351B0; GameObjectStats::Read @ 0x0098D750
// (docs/protocol/world.md).
std::expected<GameObjectStats, std::string> parseGameObjectQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto responseId = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("gameobject query response: truncated");
    }
    GameObjectStats out;
    out.entry = queryEntry(responseId);
    if (queryNotFound(responseId)) {
        return out;
    }
    out.type = r.getOr<std::uint32_t>(0);
    out.displayId = r.getOr<std::uint32_t>(0);
    for (auto& name : out.names) {
        auto value = r.cstring().value_or("");
        if (value.size() > 0x60) {
            return std::unexpected("gameobject query response: invalid name");
        }
        name = std::move(value);
    }
    out.icon = r.cstring().value_or("");
    out.castBarCaption = r.cstring().value_or("");
    out.unknown = r.cstring().value_or("");
    if (out.icon.size() > 0x60 || out.castBarCaption.size() > 0x60 || out.unknown.size() > 0x60) {
        return std::unexpected("gameobject query response: invalid strings");
    }
    for (auto& value : out.data) {
        value = r.getOr<std::uint32_t>(0);
    }
    out.size = r.getOr<float>(0.0f);
    for (auto& value : out.questItems) {
        value = r.getOr<std::uint32_t>(0);
    }
    if (!r.ok()) {
        return std::unexpected("gameobject query response: truncated");
    }
    out.found = true;
    return out;
}

std::vector<std::uint8_t> buildGuildQuery(std::uint32_t guildId) {
    core::ByteWriter w;
    w.put(guildId);
    return std::move(w).data();
}

// orig: NetClient_HandleGuildQueryResponse @ 0x006359E0 -> reader 0x0075B3E0 (docs/protocol/world.md).
std::expected<GuildInfo, std::string> parseGuildQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto responseId = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("guild query response: truncated id");
    }
    GuildInfo out;
    out.id = queryEntry(responseId);
    if (queryNotFound(responseId)) {
        return out;
    }
    auto name = r.cstring().value_or("");
    if (name.size() > 0x60) {
        return std::unexpected("guild query response: invalid name");
    }
    out.name = std::move(name);
    for (auto& rank : out.ranks) {
        auto value = r.cstring().value_or("");
        if (value.size() > 0x40) {
            return std::unexpected("guild query response: invalid rank");
        }
        rank = std::move(value);
    }
    out.emblemStyle = r.getOr<std::uint32_t>(0);
    out.emblemColour = r.getOr<std::uint32_t>(0);
    out.borderStyle = r.getOr<std::uint32_t>(0);
    out.borderColour = r.getOr<std::uint32_t>(0);
    out.backgroundColour = r.getOr<std::uint32_t>(0);
    out.rankCount = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("guild query response: truncated");
    }
    if (out.rankCount > 10) {
        return std::unexpected("guild query response: invalid emblem or rank count");
    }
    out.found = true;
    return out;
}

std::vector<std::uint8_t> buildPetNameQuery(std::uint32_t petNumber, std::uint64_t guid) {
    core::ByteWriter w;
    w.put(petNumber).put(guid);
    return std::move(w).data();
}

// orig: NetClient_HandlePetNameQueryResponse @ 0x006352C0 (docs/protocol/world.md).
std::expected<PetName, std::string> parsePetNameQueryResponse(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto responseId = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("pet name query response: truncated number");
    }
    PetName out;
    out.number = queryEntry(responseId);
    if (queryNotFound(responseId)) {
        return out;
    }
    auto name = r.cstring().value_or("");
    const auto timestamp = r.getOr<std::uint32_t>(0);
    const auto declined = r.getOr<std::uint8_t>(0);
    if (name.size() > 0x50 || declined > 1) {
        return std::unexpected("pet name query response: invalid header");
    }
    out.name = std::move(name);
    out.timestamp = timestamp;
    out.found = !out.name.empty();
    out.hasDeclinedNames = declined != 0;
    if (out.hasDeclinedNames) {
        for (auto& declinedName : out.declinedNames) {
            auto value = r.cstring().value_or("");
            if (value.size() > 0x60) {
                return std::unexpected("pet name query response: invalid declined name");
            }
            declinedName = std::move(value);
        }
    }
    if (!r.ok()) {
        return std::unexpected("pet name query response: truncated");
    }
    return out;
}

} // namespace ow::net
