#include "ow/net/logs.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp"      // writePackedGuid
#include "ow/net/update_object.hpp" // readPackedGuid

namespace ow::net {

std::expected<PowerUpdate, std::string> parsePowerUpdate(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    PowerUpdate out;
    out.unit = readPackedGuid(r);
    out.powerType = r.getOr<std::uint8_t>(0);
    out.value = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated power update");
    }
    if (r.remaining() != 0) {
        return std::unexpected("trailing bytes after power update");
    }
    return out;
}

std::expected<XpGain, std::string> parseLogXpGain(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    XpGain out;
    out.victim = r.getOr<std::uint64_t>(0); // full u64, not packed
    out.total = r.getOr<std::uint32_t>(0);
    out.type = r.getOr<std::uint8_t>(0);
    // The client's locals start at base 0 and group rate 1.0, and only a kill (type 0) overwrites
    // them (orig: 0x0050C720).
    if (out.type == 0) {
        out.base = r.getOr<std::uint32_t>(0);
        out.groupRate = r.getOr<float>(1.0f);
    }
    out.recruitAFriend = r.getOr<std::uint8_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated xp gain");
    }
    if (r.remaining() != 0) {
        return std::unexpected("trailing bytes after xp gain");
    }
    return out;
}

std::expected<ExplorationExperience, std::string> parseExplorationExperience(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ExplorationExperience out;
    out.area = r.getOr<std::uint32_t>(0);
    out.xp = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated exploration experience");
    }
    if (r.remaining() != 0) {
        return std::unexpected("trailing bytes after exploration experience");
    }
    return out;
}

std::expected<ItemPushResult, std::string> parseItemPushResult(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ItemPushResult out;
    out.player = r.getOr<std::uint64_t>(0); // full u64, not packed
    out.received = r.getOr<std::uint32_t>(0);
    out.created = r.getOr<std::uint32_t>(0);
    out.showInChat = r.getOr<std::uint32_t>(0);
    out.bag = r.getOr<std::uint8_t>(0);
    out.slot = r.getOr<std::uint32_t>(0);
    out.itemEntry = r.getOr<std::uint32_t>(0);
    out.suffixFactor = r.getOr<std::uint32_t>(0);
    out.randomProperty = r.getOr<std::uint32_t>(0);
    out.count = r.getOr<std::uint32_t>(0);
    out.countInInventory = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated item push result");
    }
    if (r.remaining() != 0) {
        return std::unexpected("trailing bytes after item push result");
    }
    return out;
}

std::expected<EnchantmentLog, std::string> parseEnchantmentLog(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    EnchantmentLog out;
    out.target = readPackedGuid(r);
    out.caster = readPackedGuid(r);
    out.itemEntry = r.getOr<std::uint32_t>(0);
    out.enchantSpell = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated enchantment log");
    }
    if (r.remaining() != 0) {
        return std::unexpected("trailing bytes after enchantment log");
    }
    return out;
}

} // namespace ow::net
