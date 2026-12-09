#include "ow/net/spell.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/log.hpp"
#include "ow/net/movement.hpp" // writePackedGuid
#include "ow/net/opcodes.hpp"
#include "packet_end.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <format>
#include <string_view>
#include <utility>

namespace ow::net {

namespace {

// SpellCastResult -> the GlobalStrings token the client shows, without its "SPELL_FAILED_" prefix:
// the switch in FUN_007FCCA0, 187 results (0..186); anything past them is "UNKNOWN" there too.
constexpr std::array<std::string_view, 187> kCastResults{
    "SUCCESS",
    "AFFECTING_COMBAT",
    "ALREADY_AT_FULL_HEALTH",
    "ALREADY_AT_FULL_MANA",
    "ALREADY_AT_FULL_POWER",
    "ALREADY_BEING_TAMED",
    "ALREADY_HAVE_CHARM",
    "ALREADY_HAVE_SUMMON",
    "ALREADY_OPEN",
    "AURA_BOUNCED",
    "AUTOTRACK_INTERRUPTED",
    "BAD_IMPLICIT_TARGETS",
    "BAD_TARGETS",
    "CANT_BE_CHARMED",
    "CANT_BE_DISENCHANTED",
    "CANT_BE_DISENCHANTED_SKILL",
    "CANT_BE_MILLED",
    "CANT_BE_PROSPECTED",
    "CANT_CAST_ON_TAPPED",
    "CANT_DUEL_WHILE_INVISIBLE",
    "CANT_DUEL_WHILE_STEALTHED",
    "CANT_STEALTH",
    "CASTER_AURASTATE",
    "CASTER_DEAD",
    "CHARMED",
    "CHEST_IN_USE",
    "CONFUSED",
    "DONT_REPORT",
    "EQUIPPED_ITEM",
    "EQUIPPED_ITEM_CLASS",
    "EQUIPPED_ITEM_CLASS_MAINHAND",
    "EQUIPPED_ITEM_CLASS_OFFHAND",
    "ERROR",
    "FIZZLE",
    "FLEEING",
    "FOOD_LOWLEVEL",
    "HIGHLEVEL",
    "HUNGER_SATIATED",
    "IMMUNE",
    "INCORRECT_AREA",
    "INTERRUPTED",
    "INTERRUPTED_COMBAT",
    "ITEM_ALREADY_ENCHANTED",
    "ITEM_GONE",
    "ITEM_NOT_FOUND",
    "ITEM_NOT_READY",
    "LEVEL_REQUIREMENT",
    "LINE_OF_SIGHT",
    "LOWLEVEL",
    "LOW_CASTLEVEL",
    "MAINHAND_EMPTY",
    "MOVING",
    "NEED_AMMO",
    "NEED_AMMO_POUCH",
    "NEED_EXOTIC_AMMO",
    "NEED_MORE_ITEMS",
    "NOPATH",
    "NOT_BEHIND",
    "NOT_FISHABLE",
    "NOT_FLYING",
    "NOT_HERE",
    "NOT_INFRONT",
    "NOT_IN_CONTROL",
    "NOT_KNOWN",
    "NOT_MOUNTED",
    "NOT_ON_TAXI",
    "NOT_ON_TRANSPORT",
    "NOT_READY",
    "NOT_SHAPESHIFT",
    "NOT_STANDING",
    "NOT_TRADEABLE",
    "NOT_TRADING",
    "NOT_UNSHEATHED",
    "NOT_WHILE_GHOST",
    "NOT_WHILE_LOOTING",
    "NO_AMMO",
    "NO_CHARGES_REMAIN",
    "NO_CHAMPION",
    "NO_COMBO_POINTS",
    "NO_DUELING",
    "NO_ENDURANCE",
    "NO_FISH",
    "NO_ITEMS_WHILE_SHAPESHIFTED",
    "NO_MOUNTS_ALLOWED",
    "NO_PET",
    "NO_POWER",
    "NOTHING_TO_DISPEL",
    "NOTHING_TO_STEAL",
    "ONLY_ABOVEWATER",
    "ONLY_DAYTIME",
    "ONLY_INDOORS",
    "ONLY_MOUNTED",
    "ONLY_NIGHTTIME",
    "ONLY_OUTDOORS",
    "ONLY_SHAPESHIFT",
    "ONLY_STEALTHED",
    "ONLY_UNDERWATER",
    "OUT_OF_RANGE",
    "PACIFIED",
    "POSSESSED",
    "REAGENTS",
    "REQUIRES_AREA",
    "REQUIRES_SPELL_FOCUS",
    "ROOTED",
    "SILENCED",
    "SPELL_IN_PROGRESS",
    "SPELL_LEARNED",
    "SPELL_UNAVAILABLE",
    "STUNNED",
    "TARGETS_DEAD",
    "TARGET_AFFECTING_COMBAT",
    "TARGET_AURASTATE",
    "TARGET_DUELING",
    "TARGET_ENEMY",
    "TARGET_ENRAGED",
    "TARGET_FRIENDLY",
    "TARGET_IN_COMBAT",
    "TARGET_IS_PLAYER",
    "TARGET_IS_PLAYER_CONTROLLED",
    "TARGET_NOT_DEAD",
    "TARGET_NOT_IN_PARTY",
    "TARGET_NOT_LOOTED",
    "TARGET_NOT_PLAYER",
    "TARGET_NO_POCKETS",
    "TARGET_NO_WEAPONS",
    "TARGET_NO_RANGED_WEAPONS",
    "TARGET_UNSKINNABLE",
    "THIRST_SATIATED",
    "TOO_CLOSE",
    "TOO_MANY_OF_ITEM",
    "TOTEM_CATEGORY",
    "TOTEMS",
    "TRY_AGAIN",
    "UNIT_NOT_BEHIND",
    "UNIT_NOT_INFRONT",
    "WRONG_PET_FOOD",
    "NOT_WHILE_FATIGUED",
    "TARGET_NOT_IN_INSTANCE",
    "NOT_WHILE_TRADING",
    "TARGET_NOT_IN_RAID",
    "TARGET_FREEFORALL",
    "NO_EDIBLE_CORPSES",
    "ONLY_BATTLEGROUNDS",
    "TARGET_NOT_GHOST",
    "TRANSFORM_UNUSABLE",
    "WRONG_WEATHER",
    "DAMAGE_IMMUNE",
    "PREVENTED_BY_MECHANIC",
    "PLAY_TIME",
    "REPUTATION",
    "MIN_SKILL",
    "NOT_IN_ARENA",
    "NOT_ON_SHAPESHIFT",
    "NOT_ON_STEALTHED",
    "NOT_ON_DAMAGE_IMMUNE",
    "NOT_ON_MOUNTED",
    "TOO_SHALLOW",
    "TARGET_NOT_IN_SANCTUARY",
    "TARGET_IS_TRIVIAL",
    "BM_OR_INVISGOD",
    "EXPERT_RIDING_REQUIREMENT",
    "ARTISAN_RIDING_REQUIREMENT",
    "NOT_IDLE",
    "NOT_INACTIVE",
    "PARTIAL_PLAYTIME",
    "NO_PLAYTIME",
    "NOT_IN_BATTLEGROUND",
    "NOT_IN_RAID_INSTANCE",
    "ONLY_IN_ARENA",
    "TARGET_LOCKED_TO_RAID_INSTANCE",
    "ON_USE_ENCHANT",
    "NOT_ON_GROUND",
    "CUSTOM_ERROR",
    "CANT_DO_THAT_RIGHT_NOW",
    "TOO_MANY_SOCKETS",
    "INVALID_GLYPH",
    "UNIQUE_GLYPH",
    "GLYPH_SOCKET_LOCKED",
    "NO_VALID_TARGETS",
    "ITEM_AT_MAX_CHARGES",
    "NOT_IN_BARBERSHOP",
    "FISHING_TOO_LOW",
    "ITEM_ENCHANT_TRADE_WINDOW",
    "SUMMON_PENDING",
    "MAX_SOCKETS",
    "PET_CAN_RENAME",
    "TARGET_CANNOT_BE_RESURRECTED",
};

void writeVec3(core::ByteWriter& w, const Vec3& v) { w.put(v.x).put(v.y).put(v.z); }

// The rune list of cast_flag::RuneList: which of the six runes were ready before and after, then
// one byte (the rune's regeneration) per rune that was spent (orig: FUN_00806700's loop).
RuneList readRunes(core::ByteReader& r) {
    RuneList runes;
    runes.before = r.getOr<std::uint8_t>(0);
    runes.after = r.getOr<std::uint8_t>(0);
    for (std::size_t i = 0; i < kRunes; ++i) {
        const auto bit = static_cast<std::uint8_t>(1u << i);
        if ((runes.before & bit) != 0 && (runes.after & bit) == 0) {
            runes.regenerated.at(i) = r.getOr<std::uint8_t>(0);
        }
    }
    return runes;
}

void readCastHeader(core::ByteReader& r, SpellCast& out) {
    out.casterItem = readPackedGuid(r);
    out.caster = readPackedGuid(r);
    out.castCount = r.getOr<std::uint8_t>(0);
    out.spellId = r.getOr<std::uint32_t>(0);
    out.castFlags = r.getOr<std::uint32_t>(0);
}

std::expected<SpellCast, std::string> finish(const core::ByteReader& r, SpellCast&& out, std::string_view what,
                                             bool allowTrailing) {
    if (allowTrailing && r.ok()) {
        return std::move(out);
    }
    return finishPacket(r, std::move(out), what);
}

} // namespace

bool readSpellTargets(core::ByteReader& r, SpellTargets& out) {
    out.mask = r.getOr<std::uint32_t>(0);
    if ((out.mask & target_flag::UnitMask) != 0u) {
        out.unit = readPackedGuid(r);
    }
    if ((out.mask & target_flag::ItemMask) != 0u) {
        out.item = readPackedGuid(r);
    }
    if ((out.mask & target_flag::SourceLocation) != 0u) {
        out.sourceTransport = readPackedGuid(r);
        out.source = readVec3(r);
    }
    if ((out.mask & target_flag::DestLocation) != 0u) {
        out.destTransport = readPackedGuid(r);
        out.dest = readVec3(r);
    }
    if ((out.mask & target_flag::String) != 0u) {
        const auto text = r.bytes(out.text.size());
        if (text) {
            std::memcpy(out.text.data(), text->data(), out.text.size());
        }
    }
    return r.ok();
}

void writeSpellTargets(core::ByteWriter& w, const SpellTargets& t) {
    w.put(t.mask);
    if ((t.mask & target_flag::UnitMask) != 0u) {
        writePackedGuid(w, t.unit);
    }
    if ((t.mask & target_flag::ItemMask) != 0u) {
        writePackedGuid(w, t.item);
    }
    if ((t.mask & target_flag::SourceLocation) != 0u) {
        writePackedGuid(w, t.sourceTransport);
        writeVec3(w, t.source);
    }
    if ((t.mask & target_flag::DestLocation) != 0u) {
        writePackedGuid(w, t.destTransport);
        writeVec3(w, t.dest);
    }
    if ((t.mask & target_flag::String) != 0u) {
        w.bytes(t.text);
    }
}

std::expected<RuneResync, std::string> parseResyncRunes(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto count = r.getOr<std::uint32_t>(0);
    if (count > kRunes) {
        return std::unexpected(std::format("resync runes: {} runes", count));
    }
    RuneResync out;
    for (std::uint32_t i = 0; i < count && r.ok(); ++i) {
        RuneResync::Rune rune;
        rune.type = r.getOr<std::uint8_t>(0);
        rune.regenerated = r.getOr<std::uint8_t>(0);
        out.runes.push_back(rune);
    }
    if (!r.ok()) {
        return std::unexpected("resync runes: truncated");
    }
    return out;
}

std::expected<RuneConversion, std::string> parseConvertRune(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    RuneConversion out;
    out.index = r.getOr<std::uint8_t>(0);
    out.type = r.getOr<std::uint8_t>(0);
    if (!r.ok()) {
        return std::unexpected("convert rune: truncated");
    }
    return out;
}

std::expected<RunePower, std::string> parseAddRunePower(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    RunePower out{.mask = r.getOr<std::uint32_t>(0)};
    if (!r.ok()) {
        return std::unexpected("add rune power: truncated");
    }
    return out;
}

std::expected<SpellCast, std::string> parseSpellStart(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    SpellCast out;
    readCastHeader(r, out);
    // orig: FUN_00806700
    out.castTime = r.getOr<std::uint32_t>(0);
    readSpellTargets(r, out.targets);
    if ((out.castFlags & cast_flag::PowerLeft) != 0u) {
        out.power = r.getOr<std::uint32_t>(0);
    }
    if ((out.castFlags & cast_flag::RuneList) != 0) {
        out.runes = readRunes(r);
    }
    if ((out.castFlags & cast_flag::Projectile) != 0u) {
        r.skip(8);
    }
    if ((out.castFlags & cast_flag::Immunity) != 0u) {
        r.skip(8);
    }
    return finish(r, std::move(out), "spell start", false);
}

std::expected<SpellCast, std::string> parseSpellGo(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    SpellCast out;
    readCastHeader(r, out);
    // orig: FUN_0080E1B0
    out.castTime = r.getOr<std::uint32_t>(0);
    const auto hits = r.getOr<std::uint8_t>(0);
    for (std::uint8_t i = 0; i < hits && r.ok(); ++i) {
        out.hits.push_back(r.getOr<std::uint64_t>(0));
    }
    const auto misses = r.getOr<std::uint8_t>(0);
    for (std::uint8_t i = 0; i < misses && r.ok(); ++i) {
        SpellCast::Miss m;
        m.guid = r.getOr<std::uint64_t>(0);
        m.reason = r.getOr<std::uint8_t>(0);
        if (m.reason == 11) {
            m.reflect = r.getOr<std::uint8_t>(0); // SPELL_MISS_REFLECT
        }
        out.misses.push_back(m);
    }
    readSpellTargets(r, out.targets);
    if ((out.castFlags & cast_flag::PowerLeft) != 0u) {
        out.power = r.getOr<std::uint32_t>(0);
    }
    if ((out.castFlags & cast_flag::RuneList) != 0) {
        out.runes = readRunes(r);
    }
    if ((out.castFlags & cast_flag::AdjustMissile) != 0u) {
        out.missileElevation = r.getOr<float>(0.0f);
        out.missileDelay = r.getOr<std::uint32_t>(0);
    }
    if ((out.castFlags & cast_flag::Projectile) != 0u) {
        r.skip(8);
    }
    if ((out.castFlags & cast_flag::VisualChain) != 0u) {
        r.skip(8);
    }
    // What follows depends on the target mask (a destination adds a u8 and, when it is not 0, a
    // block FUN_0080E100 reads) and is not needed here, so the tail is left unread.
    return finish(r, std::move(out), "spell go", true);
}

std::expected<CastFailed, std::string> parseCastFailed(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    CastFailed out;
    out.castCount = r.getOr<std::uint8_t>(0);
    out.spellId = r.getOr<std::uint32_t>(0);
    out.result = r.getOr<std::uint8_t>(0);
    // The client reads each extra value only while the store has bytes left.
    if (r.remaining() >= 4) {
        out.arg1 = r.getOr<std::uint32_t>(0);
    }
    if (r.remaining() >= 4) {
        out.arg2 = r.getOr<std::uint32_t>(0);
    }
    if (!r.ok()) {
        return std::unexpected("truncated cast failed");
    }
    return out;
}

std::expected<SpellFailure, std::string> parseSpellFailure(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    SpellFailure out;
    out.caster = readPackedGuid(r);
    out.castCount = r.getOr<std::uint8_t>(0);
    out.spellId = r.getOr<std::uint32_t>(0);
    out.reason = r.getOr<std::uint8_t>(0);
    return finishPacket(r, out, "spell failure");
}

std::expected<ChannelStart, std::string> parseChannelStart(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ChannelStart out;
    out.caster = readPackedGuid(r);
    out.spellId = r.getOr<std::uint32_t>(0);
    out.duration = r.getOr<std::int32_t>(0);
    return finishPacket(r, out, "channel start");
}

std::expected<CastTimeChange, std::string> parseCastTimeChange(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    CastTimeChange out;
    out.caster = readPackedGuid(r);
    out.time = r.getOr<std::uint32_t>(0);
    return finishPacket(r, out, "cast time change");
}

std::expected<SpellCooldown, std::string> parseSpellCooldown(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    SpellCooldown out;
    out.guid = r.getOr<std::uint64_t>(0);
    out.flags = r.getOr<std::uint8_t>(0);
    // The client loops until the store is used up; an odd tail is a broken packet.
    while (r.ok() && r.remaining() > 0) {
        SpellCooldown::Entry e;
        e.spellId = r.getOr<std::uint32_t>(0);
        e.cooldown = r.getOr<std::uint32_t>(0);
        out.spells.push_back(e);
    }
    if (!r.ok()) {
        return std::unexpected("truncated spell cooldown");
    }
    return out;
}

std::expected<CooldownEvent, std::string> parseCooldownEvent(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    CooldownEvent out;
    out.spellId = r.getOr<std::uint32_t>(0);
    out.guid = r.getOr<std::uint64_t>(0);
    return finishPacket(r, out, "cooldown event");
}

std::expected<SpellChange, std::string> parseLearnedSpell(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto spell = r.get<std::uint32_t>();
    if (!spell) {
        return std::unexpected("truncated learned spell");
    }
    return SpellChange{.spell = *spell, .replaced = 0};
}

std::expected<SpellChange, std::string> parseSupercededSpell(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto old = r.get<std::uint32_t>();
    const auto spell = r.get<std::uint32_t>();
    if (!old || !spell) {
        return std::unexpected("truncated superceded spell");
    }
    return SpellChange{.spell = *spell, .replaced = *old};
}

std::expected<SpellChange, std::string> parseRemovedSpell(std::span<const std::uint8_t> payload) {
    return parseLearnedSpell(payload);
}

std::expected<InitialSpells, std::string> parseInitialSpells(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    InitialSpells out;
    (void)r.getOr<std::uint8_t>(0); // the client reads and drops it (the talent group)
    const auto spells = r.getOr<std::uint16_t>(0);
    out.spells.reserve(std::min<std::size_t>(spells, r.remaining() / 6));
    for (std::uint16_t i = 0; i < spells && r.ok(); ++i) {
        out.spells.push_back(r.getOr<std::uint32_t>(0));
        (void)r.getOr<std::uint16_t>(0);
    }
    if (!r.ok()) {
        return std::unexpected("truncated initial spells");
    }
    // AzerothCore counts cooldowns it then leaves out (those the client tracks itself, such as a Charge cast just
    // before logging out: docs/re/server-quirks.md), so the block may end before the count does. The client reads
    // on regardless: CDataStore::FetchRead fails each read past the end and leaves its value as it was, so the
    // extra entries repeat the last whole one. We keep the whole entries and stop at the end of the data.
    constexpr std::size_t kCooldownSize = 16;
    const auto cooldowns = r.getOr<std::uint16_t>(0);
    for (std::uint16_t i = 0; i < cooldowns && r.ok() && r.remaining() >= kCooldownSize; ++i) {
        InitialSpells::Cooldown c;
        c.spellId = r.getOr<std::uint32_t>(0);
        c.itemId = r.getOr<std::uint16_t>(0);
        c.category = r.getOr<std::uint16_t>(0);
        c.cooldown = r.getOr<std::uint32_t>(0);
        const auto category = r.getOr<std::uint32_t>(0);
        c.categoryCooldown = category & 0x7FFFFFFF;
        c.flag = (category & 0x80000000) != 0;
        out.cooldowns.push_back(c);
    }
    return finishPacket(r, std::move(out), "initial spells");
}

std::expected<ActionButtons, std::string> parseActionButtons(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ActionButtons out;
    out.state = r.getOr<std::uint8_t>(0);
    if (out.state == 0 || out.state == 1) {
        for (auto& slot : out.slots) {
            slot = r.getOr<std::uint32_t>(0);
        }
    }
    return finishPacket(r, out, "action buttons");
}

std::expected<SpellDamage, std::string> parseSpellDamage(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    SpellDamage out;
    out.target = readPackedGuid(r);
    out.caster = readPackedGuid(r);
    out.spellId = r.getOr<std::uint32_t>(0);
    out.damage = r.getOr<std::uint32_t>(0);
    out.overkill = r.getOr<std::uint32_t>(0);
    out.schoolMask = r.getOr<std::uint8_t>(0);
    out.absorbed = r.getOr<std::uint32_t>(0);
    out.resisted = r.getOr<std::uint32_t>(0);
    out.physical = r.getOr<std::uint8_t>(0) != 0;
    (void)r.getOr<std::uint8_t>(0); // read and dropped by the client
    out.blocked = r.getOr<std::uint32_t>(0);
    out.hitInfo = r.getOr<std::uint32_t>(0);
    if (r.getOr<std::uint8_t>(0) != 0) {
        // The debug tail: two floats per set bit of 1 and 4, six for 0x20 (orig: FUN_006D3840).
        if ((out.hitInfo & 0x01) != 0u) {
            r.skip(8);
        }
        if ((out.hitInfo & 0x04) != 0u) {
            r.skip(8);
        }
        if ((out.hitInfo & 0x20) != 0u) {
            r.skip(24);
        }
    }
    return finishPacket(r, out, "spell damage log");
}

std::expected<PeriodicLog, std::string> parsePeriodicLog(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    PeriodicLog out;
    out.target = readPackedGuid(r);
    out.caster = readPackedGuid(r);
    out.spellId = r.getOr<std::uint32_t>(0);
    const auto count = r.getOr<std::uint32_t>(0);
    for (std::uint32_t i = 0; i < count && r.ok(); ++i) {
        PeriodicTick t;
        t.auraType = r.getOr<std::uint32_t>(0);
        if (t.damage()) {
            t.amount = r.getOr<std::uint32_t>(0);
            t.over = r.getOr<std::uint32_t>(0);
            t.schoolMask = r.getOr<std::uint32_t>(0);
            t.absorbed = r.getOr<std::uint32_t>(0);
            t.resisted = r.getOr<std::uint32_t>(0);
            t.crit = r.getOr<std::uint8_t>(0) != 0;
        } else if (t.heal()) {
            t.amount = r.getOr<std::uint32_t>(0);
            t.over = r.getOr<std::uint32_t>(0);
            t.absorbed = r.getOr<std::uint32_t>(0);
            t.crit = r.getOr<std::uint8_t>(0) != 0;
        } else if (t.energize()) {
            t.powerType = r.getOr<std::uint32_t>(0);
            t.amount = r.getOr<std::uint32_t>(0);
        } else if (t.leech()) {
            t.powerType = r.getOr<std::uint32_t>(0);
            t.amount = r.getOr<std::uint32_t>(0);
            t.multiplier = r.getOr<float>(0.0f);
        } else {
            // The client's default case: it skips the rest of the packet and keeps what it read.
            log::debug("periodic aura log: aura type {} ends the packet (the client stops there too)", t.auraType);
            break;
        }
        out.ticks.push_back(t);
    }
    if (!r.ok()) {
        return std::unexpected("truncated periodic aura log");
    }
    return out;
}

std::expected<AuraUpdate, std::string> parseAuraUpdate(std::span<const std::uint8_t> payload, bool all) {
    core::ByteReader r(payload);
    AuraUpdate out;
    out.all = all;
    out.unit = readPackedGuid(r);
    while (r.ok() && r.remaining() > 0) {
        AuraSlot a;
        a.slot = r.getOr<std::uint8_t>(0);
        a.spellId = r.getOr<std::uint32_t>(0);
        if (a.spellId != 0) {
            a.flags = r.getOr<std::uint8_t>(0);
            a.level = r.getOr<std::uint8_t>(0);
            a.stack = r.getOr<std::uint8_t>(0);
            a.caster = ((a.flags & aura_flag::NotCaster) != 0) ? out.unit : readPackedGuid(r);
            if ((a.flags & aura_flag::Duration) != 0) {
                a.duration = r.getOr<std::uint32_t>(0);
                a.remaining = r.getOr<std::uint32_t>(0);
            }
        }
        out.slots.push_back(a);
    }
    if (!r.ok()) {
        return std::unexpected("truncated aura update");
    }
    return out;
}

std::string_view castResultName(std::uint8_t result) {
    return result < kCastResults.size() ? kCastResults[result] : std::string_view{"UNKNOWN"};
}

namespace {

// One bit of a watermarked float is a check bit of the others (the 0x28D7 nibble table).
std::uint32_t checkBit(std::uint32_t v, std::uint32_t bit) {
    const std::uint32_t rest = v & ~bit;
    std::uint32_t x = rest ^ (v >> 16);
    x ^= x >> 8;
    const auto nibble = (static_cast<std::uint8_t>(x >> 4) ^ static_cast<std::uint8_t>(x)) & 0xF;
    return ((0x28D7u >> nibble) & 1) * bit | rest;
}

void writeTrajectory(core::ByteWriter& w, const MissileTrajectory& t) {
    w.put(t.pitch).put(t.speed);
    if (!t.mover) {
        w.put(std::uint8_t{0});
        return;
    }
    w.put(std::uint8_t{1}).put(opcode::MSG_MOVE_STOP);
    writePackedGuid(w, *t.mover);
    writeMovementInfo(w, t.movement);
}

void writeCastBody(core::ByteWriter& w, std::uint8_t castCount, std::uint32_t spellId, const SpellTargets& targets,
                   const MissileTrajectory* trajectory) {
    w.put(castCount).put(spellId).put(trajectory != nullptr ? std::uint8_t{2} : std::uint8_t{0});
    writeSpellTargets(w, targets);
    if (trajectory != nullptr) {
        writeTrajectory(w, *trajectory);
    }
}

} // namespace

// orig: Spell_C_WatermarkTrajectory @ 0x007FE520
void watermarkTrajectory(const core::StormHashTable& table, std::uint32_t counter, float& pitch, float& speed,
                         Vec3& source, Vec3& dest) {
    auto p = std::bit_cast<std::uint32_t>(pitch);
    auto v = std::bit_cast<std::uint32_t>(speed);
    std::array s{
        std::bit_cast<std::uint32_t>(source.x),
        std::bit_cast<std::uint32_t>(source.y),
        std::bit_cast<std::uint32_t>(source.z),
    };
    std::array d{
        std::bit_cast<std::uint32_t>(dest.x),
        std::bit_cast<std::uint32_t>(dest.y),
        std::bit_cast<std::uint32_t>(dest.z),
    };
    const std::uint32_t key = ((((s[2] & 0xF000) ^ s[0]) & 0x2F000) ^ (s[1] & 0x300EE630) ^ (p & 0x06000CF0) ^
                               (d[1] & 0x060E0400) ^ (v & 0x00240E00) ^ (d[0] & 0xA9070F01) ^ counter) |
                              0x01010101;
    const std::array<std::uint8_t, 4> text{
        static_cast<std::uint8_t>(key),
        static_cast<std::uint8_t>(key >> 8),
        static_cast<std::uint8_t>(key >> 16),
        static_cast<std::uint8_t>(key >> 24),
    };
    const std::uint32_t h = core::stormHash(table, text, true);
    p = ((h >> 27) & 2) | ((h >> 10) & 1) | (p & ~3u);
    v = ((h >> 19) & 8) | ((h >> 1) & 1) | (v & ~9u);
    s[0] = ((((h >> 9) & 0x10000) | (h & 0x8000)) >> 14) | (s[0] & ~6u);
    s[1] ^= (s[1] ^ (h >> 1)) & 2;
    s[1] ^= ((h >> 11) ^ s[1]) & 8;
    s[2] ^= (s[2] ^ (h >> 6)) & 8;
    s[2] ^= ((h >> 28) ^ s[2]) & 4;
    d[0] = ((h >> 3) & 4) | ((h >> 6) & 2) | (d[0] & ~6u);
    d[1] ^= ((h >> 29) ^ d[1]) & 1;
    d[1] ^= (d[1] ^ (h >> 3)) & 8;
    d[2] ^= ((h >> 20) ^ d[2]) & 1;
    d[2] ^= (d[2] ^ (h >> 10)) & 4;
    pitch = std::bit_cast<float>(checkBit(p, 8));
    speed = std::bit_cast<float>(checkBit(v, 2));
    source = {
        .x = std::bit_cast<float>(checkBit(s[0], 8)),
        .y = std::bit_cast<float>(checkBit(s[1], 4)),
        .z = std::bit_cast<float>(checkBit(s[2], 1)),
    };
    dest = {
        .x = std::bit_cast<float>(checkBit(d[0], 1)),
        .y = std::bit_cast<float>(checkBit(d[1], 4)),
        .z = std::bit_cast<float>(checkBit(d[2], 2)),
    };
}

std::vector<std::uint8_t> buildCastSpell(std::uint8_t castCount, std::uint32_t spellId, const SpellTargets& targets,
                                         const MissileTrajectory* trajectory) {
    core::ByteWriter w;
    writeCastBody(w, castCount, spellId, targets, trajectory);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildPetCastSpell(std::uint64_t caster, std::uint8_t castCount, std::uint32_t spellId,
                                            const SpellTargets& targets, const MissileTrajectory* trajectory) {
    core::ByteWriter w;
    w.put(caster);
    writeCastBody(w, castCount, spellId, targets, trajectory);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildSetActionButton(std::uint8_t slot, std::uint32_t action) {
    core::ByteWriter w;
    w.put(slot).put(action);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildUseItem(std::uint8_t castCount, std::uint32_t spellId, const ItemPlace& item,
                                       const SpellTargets& targets) {
    core::ByteWriter w;
    w.put(item.bag).put(item.slot).put(castCount).put(spellId).put(item.guid);
    w.put(std::uint32_t{0}).put(std::uint8_t{0}); // no glyph, no missile trajectory
    writeSpellTargets(w, targets);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildCancelCast(std::uint32_t spellId) {
    core::ByteWriter w;
    w.put(std::uint8_t{0}).put(spellId);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildSkillId(std::uint32_t skill) {
    core::ByteWriter w;
    w.put(skill);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildSkillBuyRank(std::span<const std::pair<std::uint32_t, std::uint32_t>> ups) {
    core::ByteWriter w;
    w.put(static_cast<std::uint32_t>(ups.size()));
    for (const auto& [skill, points] : ups) {
        w.put(skill).put(points);
    }
    return std::move(w).data();
}

std::expected<SpellModifierUpdate, std::string> parseSpellModifier(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    SpellModifierUpdate out;
    out.bit = r.getOr<std::uint8_t>(0);
    out.op = r.getOr<std::uint8_t>(0);
    out.value = r.getOr<std::int32_t>(0);
    if (!r.ok()) {
        return std::unexpected("truncated spell modifier");
    }
    if (out.bit >= kSpellModifierBits || out.op >= kSpellModifierOps) {
        return std::unexpected("spell modifier out of range");
    }
    return out;
}

} // namespace ow::net
