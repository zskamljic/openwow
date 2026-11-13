#include "ow/net/char_enum.hpp"

#include "ow/core/bytes.hpp"

#include <format>

namespace ow::net {

std::expected<std::vector<CharacterInfo>, std::string> parseCharEnum(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.getOr<std::uint8_t>(0);
    std::vector<CharacterInfo> out;
    out.reserve(count);
    for (std::uint8_t i = 0; i < count && r.ok(); ++i) {
        CharacterInfo c;
        c.guid = r.getOr<std::uint64_t>(0);
        c.name = r.cstring().value_or("");
        c.race = r.getOr<std::uint8_t>(0);
        c.cls = r.getOr<std::uint8_t>(0);
        c.gender = r.getOr<std::uint8_t>(0);
        c.skin = r.getOr<std::uint8_t>(0);
        c.face = r.getOr<std::uint8_t>(0);
        c.hairStyle = r.getOr<std::uint8_t>(0);
        c.hairColor = r.getOr<std::uint8_t>(0);
        c.facialHair = r.getOr<std::uint8_t>(0);
        c.level = r.getOr<std::uint8_t>(0);
        c.zone = r.getOr<std::uint32_t>(0);
        c.map = r.getOr<std::uint32_t>(0);
        c.x = r.getOr<float>(0);
        c.y = r.getOr<float>(0);
        c.z = r.getOr<float>(0);
        c.guildId = r.getOr<std::uint32_t>(0);
        c.flags = r.getOr<std::uint32_t>(0);
        c.customizeFlags = r.getOr<std::uint32_t>(0);
        c.firstLogin = r.getOr<std::uint8_t>(0) != 0;
        c.petDisplayId = r.getOr<std::uint32_t>(0);
        c.petLevel = r.getOr<std::uint32_t>(0);
        c.petFamily = r.getOr<std::uint32_t>(0);
        for (auto& e : c.equipment) {
            e.displayId = r.getOr<std::uint32_t>(0);
            e.inventoryType = r.getOr<std::uint8_t>(0);
            e.enchantAuraId = r.getOr<std::uint32_t>(0);
        }
        out.push_back(std::move(c));
    }
    if (!r.ok()) {
        return std::unexpected("truncated SMSG_CHAR_ENUM");
    }
    if (r.remaining() != 0) {
        return std::unexpected(std::format("{} unexpected trailing bytes in SMSG_CHAR_ENUM", r.remaining()));
    }
    return out;
}

std::vector<std::uint8_t> buildCharCreate(const NewCharacter& c) {
    core::ByteWriter w;
    w.cstring(c.name);
    for (const std::uint8_t b :
         {c.race, c.cls, c.gender, c.skin, c.face, c.hairStyle, c.hairColor, c.facialHair, c.outfit}) {
        w.put(b);
    }
    return std::move(w).data();
}

} // namespace ow::net
