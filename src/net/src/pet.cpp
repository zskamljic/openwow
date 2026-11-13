#include "ow/net/pet.hpp"

#include "ow/core/bytes.hpp"

namespace ow::net {

std::expected<PetSpells, std::string> parsePetSpells(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    PetSpells out;
    out.pet = r.getOr<std::uint64_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated SMSG_PET_SPELLS");
    }
    if (out.pet == 0) {
        return out; // the pet is gone: the client clears the bar and reads no further
    }
    out.family = r.getOr<std::uint16_t>(0);
    out.durationMs = r.getOr<std::uint32_t>(0);
    out.state = r.getOr<std::uint32_t>(0);
    for (auto& slot : out.actions) {
        slot = r.getOr<std::uint32_t>(0);
    }
    const auto spells = r.getOr<std::uint8_t>(0);
    out.spells.reserve(spells);
    for (std::uint8_t i = 0; i < spells && r.ok(); ++i) {
        out.spells.push_back(r.getOr<std::uint32_t>(0));
    }
    const auto cooldowns = r.getOr<std::uint8_t>(0);
    out.cooldowns.reserve(cooldowns);
    for (std::uint8_t i = 0; i < cooldowns && r.ok(); ++i) {
        PetSpellCooldown c;
        c.spellId = r.getOr<std::uint32_t>(0);
        c.category = r.getOr<std::uint16_t>(0);
        c.cooldownMs = r.getOr<std::uint32_t>(0);
        const auto category = r.getOr<std::uint32_t>(0);
        c.categoryCooldownMs = category & 0x7FFFFFFF;
        c.onHold = (category >> 31) != 0;
        out.cooldowns.push_back(c);
    }
    if (!r.ok()) {
        return std::unexpected("truncated SMSG_PET_SPELLS");
    }
    return out;
}

std::vector<std::uint8_t> buildPetAction(std::uint64_t pet, std::uint32_t action, std::uint64_t target) {
    core::ByteWriter w;
    w.put(pet).put(action).put(target);
    return std::move(w).data();
}

} // namespace ow::net
