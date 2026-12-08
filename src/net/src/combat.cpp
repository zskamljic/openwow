#include "ow/net/combat.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/movement.hpp" // writePackedGuid
#include "ow/net/opcodes.hpp"
#include "ow/net/update_object.hpp" // readPackedGuid
#include "packet_end.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace ow::net {

std::expected<AttackStart, std::string> parseAttackStart(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    AttackStart out;
    out.attacker = r.getOr<std::uint64_t>(0); // full u64, not packed (orig: FUN_0047B400)
    out.target = r.getOr<std::uint64_t>(0);
    return finishPacket(r, out, "attack start");
}

std::expected<AttackStop, std::string> parseAttackStop(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    AttackStop out;
    out.attacker = readPackedGuid(r); // packed here, unlike the attack start (orig: 0x144)
    out.target = readPackedGuid(r);
    out.nowDead = r.getOr<std::uint32_t>(0);
    return finishPacket(r, out, "attack stop");
}

std::optional<SwingError> swingError(std::uint32_t op) {
    using namespace opcode;
    switch (op) {
    case SMSG_ATTACKSWING_NOTINRANGE: return SwingError::NotInRange;
    case SMSG_ATTACKSWING_BADFACING: return SwingError::BadFacing;
    case SMSG_ATTACKSWING_DEADTARGET: return SwingError::DeadTarget;
    case SMSG_ATTACKSWING_CANT_ATTACK: return SwingError::CantAttack;
    default: return std::nullopt;
    }
}

std::expected<AttackerStateUpdate, std::string> parseAttackerStateUpdate(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    AttackerStateUpdate out;
    out.hitInfo = r.getOr<std::uint32_t>(0);
    out.attacker = readPackedGuid(r);
    out.target = readPackedGuid(r);
    out.damage = r.getOr<std::uint32_t>(0);
    out.overkill = r.getOr<std::uint32_t>(0);

    // The client's arrays hold six schools; a hostile count is rejected rather than read past.
    const auto count = r.getOr<std::uint8_t>(0);
    if (count > kMaxSchools) {
        return std::unexpected(std::format("{} schools in one swing", count));
    }
    out.schoolCount = count;
    for (std::size_t i = 0; i < count; ++i) {
        out.schools[i].mask = r.getOr<std::uint32_t>(0);
        out.schools[i].damage = r.getOr<float>(0.0f);
        out.schools[i].amount = r.getOr<std::uint32_t>(0);
    }
    if (out.hit(hit_flag::FullAbsorb) || out.hit(hit_flag::PartialAbsorb)) {
        for (std::size_t i = 0; i < count; ++i) {
            out.absorbed[i] = r.getOr<std::uint32_t>(0);
        }
    }
    if (out.hit(hit_flag::FullResist) || out.hit(hit_flag::PartialResist)) {
        for (std::size_t i = 0; i < count; ++i) {
            out.resisted[i] = r.getOr<std::uint32_t>(0);
        }
    }

    out.victimState = r.getOr<std::uint8_t>(0);
    out.attackerState = r.getOr<std::uint32_t>(0);
    out.meleeSpellId = r.getOr<std::uint32_t>(0);
    if (out.hit(hit_flag::Block)) {
        out.blocked = r.getOr<std::uint32_t>(0);
    }
    if (out.hit(hit_flag::RageGain)) {
        out.rageGain = r.getOr<std::uint32_t>(0);
    }
    if (out.hit(hit_flag::Debug)) {
        // u32, twelve floats (eight roll chances then four miss reasons) and a u32: the client's
        // debug tail. Nothing in it is read beyond being consumed. AzerothCore writes thirteen
        // floats here and says so itself ("probably used for debugging purposes, as it is not
        // known to appear on retail servers"); the client wins, and the flag is not seen live.
        (void)r.getOr<std::uint32_t>(0);
        for (int i = 0; i < 12; ++i) {
            (void)r.getOr<float>(0.0f);
        }
        (void)r.getOr<std::uint32_t>(0);
    }
    return finishPacket(r, out, "attacker state update");
}

std::expected<EnvironmentalDamage, std::string> parseEnvironmentalDamageLog(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    EnvironmentalDamage out;
    out.victim = r.getOr<std::uint64_t>(0); // full u64, not packed (orig: 0x1FC case)
    out.type = r.getOr<std::uint8_t>(0);
    out.damage = r.getOr<std::uint32_t>(0);
    out.absorbed = r.getOr<std::uint32_t>(0);
    out.resisted = r.getOr<std::uint32_t>(0);
    return finishPacket(r, out, "environmental damage log");
}

std::expected<EnergizeLog, std::string> parseEnergizeLog(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    EnergizeLog out;
    out.target = readPackedGuid(r);
    out.caster = readPackedGuid(r);
    out.spellId = r.getOr<std::uint32_t>(0);
    const auto powerType = r.getOr<std::uint32_t>(0); // a u32 on the wire; a real type is a byte
    out.amount = r.getOr<std::uint32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated energize log");
    }
    if (powerType > 0xFF) {
        return std::unexpected("energize power type out of range");
    }
    out.powerType = static_cast<std::uint8_t>(powerType);
    return finishPacket(r, out, "energize log");
}

std::expected<ThreatUpdate, std::string> parseThreatUpdate(std::span<const std::uint8_t> payload, bool hasHighest) {
    core::ByteReader r(payload);
    ThreatUpdate out;
    out.unit = readPackedGuid(r);
    out.hasHighest = hasHighest;
    if (hasHighest) {
        out.highest = readPackedGuid(r);
    }
    const auto count = r.get<std::uint32_t>();
    if (!count) {
        return std::unexpected("truncated threat update");
    }
    if (*count > r.remaining() / 5) {
        return std::unexpected("truncated threat update");
    }
    out.entries.reserve(*count);
    for (std::uint32_t i = 0; i < *count; ++i) {
        out.entries.push_back({.victim = readPackedGuid(r), .threat = r.getOr<std::uint32_t>(0)});
    }
    return finishPacket(r, std::move(out), "threat update");
}

std::expected<ThreatRemove, std::string> parseThreatRemove(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const ThreatRemove out{.unit = readPackedGuid(r), .victim = readPackedGuid(r)};
    return finishPacket(r, out, "threat remove");
}

std::expected<std::uint64_t, std::string> parseThreatClear(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto unit = readPackedGuid(r);
    return finishPacket(r, unit, "threat clear");
}

std::expected<AiReaction, std::string> parseAiReaction(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const AiReaction out{.unit = r.getOr<std::uint64_t>(0), .reaction = r.getOr<std::uint32_t>(0)};
    return finishPacket(r, out, "AI reaction");
}

std::expected<Emote, std::string> parseEmote(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const Emote out{.id = r.getOr<std::uint32_t>(0), .unit = r.getOr<std::uint64_t>(0)};
    return finishPacket(r, out, "emote");
}

std::vector<std::uint8_t> buildAttackSwing(std::uint64_t target) {
    core::ByteWriter w;
    w.put(target); // the full guid, not a packed one (orig: FUN_006E2610)
    return std::move(w).data();
}

std::vector<std::uint8_t> buildSetSheathed(std::uint8_t state) {
    core::ByteWriter w;
    w.put(static_cast<std::uint32_t>(state)); // orig: 0x00736D30 CDataStore__PutUInt32(+0x2D7)
    return std::move(w).data();
}

} // namespace ow::net
