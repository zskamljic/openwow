#pragma once

// Spells on the wire: our own cast request (CMSG_CAST_SPELL / CMSG_CANCEL_CAST), what the server
// says about everyone's casts (SMSG_SPELL_START / GO / FAILURE, SMSG_CAST_FAILED), cooldowns, what
// we know at login (SMSG_INITIAL_SPELLS, SMSG_ACTION_BUTTONS), the damage a spell did
// (SMSG_SPELLNONMELEEDAMAGELOG, SMSG_PERIODICAURALOG) and the auras on a unit (SMSG_AURA_UPDATE).
//
// Every layout below was read out of the original client's handlers, which are registered together
// by FUN_008100E0 (".\\Spell_C.cpp"; the rest by the object/combat registrars); the addresses are
// next to each reader and in docs/protocol/spell.md. AzerothCore's writers (Spell::SendSpellStart,
// SendSpellGo, Unit::SendSpellNonMeleeDamageLog, ...) agree where they write the same thing.

#include "ow/core/storm_hash.hpp"
#include "ow/net/movement.hpp"
#include "ow/net/update_object.hpp" // Vec3

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::core {
class ByteReader;
class ByteWriter;
} // namespace ow::core

namespace ow::net {

// SpellCastTargets::m_targetMask. Which bits pull which field is the reader's test
// (FUN_009AB9C0) and the writer's (FUN_009AB8B0), not a guess from the names.
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace target_flag {
inline constexpr std::uint32_t Unit = 0x00000002;
inline constexpr std::uint32_t Item = 0x00000010;
inline constexpr std::uint32_t SourceLocation = 0x00000020; // a packed transport guid + x, y, z
inline constexpr std::uint32_t DestLocation = 0x00000040;   // ... the same for the destination
inline constexpr std::uint32_t String = 0x00002000;         // 128 bytes
inline constexpr std::uint32_t UnitMask = 0x00018A02;       // any of these: the unit/object guid follows
inline constexpr std::uint32_t ItemMask = 0x00001010;       // any of these: the item guid follows
} // namespace target_flag
// NOLINTEND(readability-identifier-naming)

struct SpellTargets {
    std::uint32_t mask = 0; // 0: the caster itself
    std::uint64_t unit = 0, item = 0;
    std::uint64_t sourceTransport = 0, destTransport = 0;
    Vec3 source, dest;
    std::array<std::uint8_t, 128> text{}; // target_flag::String: a fixed 128-byte field, not a C string
};
// False when the payload ends inside the targets.
bool readSpellTargets(core::ByteReader& r, SpellTargets& out);
void writeSpellTargets(core::ByteWriter& w, const SpellTargets& targets);

// SMSG_SPELL_START / SMSG_SPELL_GO cast flags: the ones that add fields to the packet.
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace cast_flag {
inline constexpr std::uint32_t Pending = 0x00000001;       // no cast animation (FUN_00806700: !(flags & 1))
inline constexpr std::uint32_t Projectile = 0x00000020;    // u32 ammo display id, u32 inventory type
inline constexpr std::uint32_t PowerLeft = 0x00000800;     // u32 the caster's power after the cast
inline constexpr std::uint32_t AdjustMissile = 0x00020000; // float elevation, u32 delay (GO only)
inline constexpr std::uint32_t VisualChain = 0x00080000;   // u32, u32 (GO only)
inline constexpr std::uint32_t RuneList = 0x00200000;      // u8 before, u8 after, a u8 per spent rune
inline constexpr std::uint32_t Immunity = 0x04000000;      // u32 school, u32 mechanic (START only)
} // namespace cast_flag
// NOLINTEND(readability-identifier-naming)

// The common part of SMSG_SPELL_START and SMSG_SPELL_GO (orig: FUN_0080FEE0, which reads it and
// then hands the rest to FUN_00806700 for a start, FUN_0080E1B0 for a go).
// A death knight's six runes, as the cast packets and the rune packets carry them (docs/re/spell-rules.md "Runes").
inline constexpr std::size_t kRunes = 6;
// cast_flag::RuneList (orig: 0x00806700's loop): which runes were ready before and after the cast, and for each one it
// spent (ready before, not after), how far it has regenerated already, in 255ths, by rune index.
struct RuneList {
    std::uint8_t before = 0;
    std::uint8_t after = 0;
    std::array<std::uint8_t, kRunes> regenerated{};
};

struct SpellCast {
    std::uint64_t casterItem = 0; // the item the spell came from, or the caster again
    std::uint64_t caster = 0;
    std::uint8_t castCount = 0; // our CMSG_CAST_SPELL's counter, echoed
    std::uint32_t spellId = 0;
    std::uint32_t castFlags = 0;
    std::uint32_t castTime = 0; // START: the cast time in ms; GO: the server's clock
    SpellTargets targets;
    std::uint32_t power = 0;       // cast_flag::PowerLeft
    std::optional<RuneList> runes; // cast_flag::RuneList
    // GO, cast_flag::AdjustMissile: the trajectory missile's pitch and its delay in ms (orig: 0x0080E1B0 keeps them in
    // the cast at +0x11C/+0x120; 0x00733E20 gives them to the missile with flags 0x10800).
    float missileElevation = 0.0f;
    std::uint32_t missileDelay = 0;
    // GO only: who it hit and who it missed (the guids are full u64s here, not packed).
    struct Miss {
        std::uint64_t guid = 0;
        std::uint8_t reason = 0;  // SpellMissInfo: 1 miss, 2 resist, 3 dodge, ..., 11 reflect
        std::uint8_t reflect = 0; // only for reason 11
    };
    std::vector<std::uint64_t> hits;
    std::vector<Miss> misses;
};
[[nodiscard]] std::expected<SpellCast, std::string> parseSpellStart(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<SpellCast, std::string> parseSpellGo(std::span<const std::uint8_t> payload);

// SMSG_RESYNC_RUNES (orig: 0x005EE440): u32 count, then per rune its type (0 blood, 1 unholy, 2 frost, 3 death) and
// how far it has regenerated, in 255ths.
struct RuneResync {
    struct Rune {
        std::uint8_t type = 0;
        std::uint8_t regenerated = 0;
    };
    std::vector<Rune> runes;
};
[[nodiscard]] std::expected<RuneResync, std::string> parseResyncRunes(std::span<const std::uint8_t> payload);
// SMSG_CONVERT_RUNE (orig: the shared handler 0x006E2E90 -> 0x005EE020): u8 rune index, u8 its new type.
struct RuneConversion {
    std::uint8_t index = 0;
    std::uint8_t type = 0;
};
[[nodiscard]] std::expected<RuneConversion, std::string> parseConvertRune(std::span<const std::uint8_t> payload);
// SMSG_ADD_RUNE_POWER (orig: 0x005EE520): u32 mask of the runes that are fully regenerated now.
struct RunePower {
    std::uint32_t mask = 0;
};
[[nodiscard]] std::expected<RunePower, std::string> parseAddRunePower(std::span<const std::uint8_t> payload);

// SMSG_CAST_FAILED: our own cast was refused before it began (orig: FUN_00809AF0). `result` is a
// SpellCastResult; the two optional values follow for some results (the client reads each only
// when bytes remain).
struct CastFailed {
    std::uint8_t castCount = 0;
    std::uint32_t spellId = 0;
    std::uint8_t result = 0;
    std::optional<std::uint32_t> arg1, arg2;
};
[[nodiscard]] std::expected<CastFailed, std::string> parseCastFailed(std::span<const std::uint8_t> payload);
// The client's name for a SpellCastResult without its "SPELL_FAILED_" prefix ("OUT_OF_RANGE"), which is
// the GlobalStrings key of the message it shows (orig: FUN_007FCCA0). 0 is "SUCCESS", unknown values "UNKNOWN".
[[nodiscard]] std::string_view castResultName(std::uint8_t result);

// SMSG_SET_FLAT_SPELL_MODIFIER (0x266) / SMSG_SET_PCT_SPELL_MODIFIER (0x267): what our talents and auras add to
// our class's spells - u8 SpellFamilyFlags bit (0..95), u8 modifier op (0..30: 0 damage, 5 range, 14 cost, ...),
// i32 value (the total for that bit and op, not a change). orig: 0x007FDC60, stored at bit * 31 + op.
struct SpellModifierUpdate {
    std::uint8_t bit = 0, op = 0;
    std::int32_t value = 0;
};
inline constexpr std::size_t kSpellModifierBits = 96, kSpellModifierOps = 31;
[[nodiscard]] std::expected<SpellModifierUpdate, std::string> parseSpellModifier(std::span<const std::uint8_t> payload);

// The SpellCastResults the client also gives itself, before it sends a cast (docs/re/spell-rules.md).
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace cast_result {
inline constexpr std::uint8_t AffectingCombat = 0x01;
// NOLINTEND(readability-identifier-naming)
// NOLINTNEXTLINE(readability-identifier-naming) the namespace's style, T-0212
inline constexpr std::uint8_t AlreadyHaveCharm = 0x06;
// NOLINTNEXTLINE(readability-identifier-naming) the namespace's style, T-0212
inline constexpr std::uint8_t AlreadyHaveSummon = 0x07;
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint8_t BadImplicitTargets = 0x0B;
inline constexpr std::uint8_t BadTargets = 0x0C;
inline constexpr std::uint8_t CantBeMilled = 0x10;
inline constexpr std::uint8_t CantBeProspected = 0x11;
inline constexpr std::uint8_t NeedMoreItems = 0x37;
inline constexpr std::uint8_t MinSkill = 0x96;
inline constexpr std::uint8_t OnUseEnchant = 0xAA;
inline constexpr std::uint8_t CasterAuraState = 0x16;
inline constexpr std::uint8_t CasterDead = 0x17;
inline constexpr std::uint8_t Confused = 0x1A;
inline constexpr std::uint8_t EquippedItemClass = 0x1D;
inline constexpr std::uint8_t EquippedItemClassMainHand = 0x1E;
inline constexpr std::uint8_t EquippedItemClassOffHand = 0x1F;
inline constexpr std::uint8_t Fleeing = 0x22;
inline constexpr std::uint8_t ItemNotReady = 0x2D;
inline constexpr std::uint8_t Moving = 0x33;
// NOLINTEND(readability-identifier-naming)
inline constexpr std::uint8_t NeedAmmo = 0x34; // NOLINT(readability-identifier-naming) the namespace's style, T-0212
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint8_t NotMounted = 0x40;
inline constexpr std::uint8_t NotReady = 0x43;
inline constexpr std::uint8_t NotShapeshift = 0x44;
inline constexpr std::uint8_t NotStanding = 0x45;
// NOLINTEND(readability-identifier-naming)
inline constexpr std::uint8_t NoPet = 0x54; // NOLINT(readability-identifier-naming) the namespace's style, T-0212
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint8_t NoPower = 0x55;
inline constexpr std::uint8_t OnlyShapeshift = 0x5E;
inline constexpr std::uint8_t OnlyStealthed = 0x5F;
inline constexpr std::uint8_t OutOfRange = 0x61;
inline constexpr std::uint8_t Pacified = 0x62;
inline constexpr std::uint8_t Reagents = 0x64;
inline constexpr std::uint8_t Silenced = 0x68;
inline constexpr std::uint8_t SpellInProgress = 0x69;
inline constexpr std::uint8_t Stunned = 0x6C;
inline constexpr std::uint8_t TargetAuraState = 0x6F;
inline constexpr std::uint8_t TooClose = 0x80;
// NOLINTEND(readability-identifier-naming)
// NOLINTNEXTLINE(readability-identifier-naming) the namespace's style, T-0212
inline constexpr std::uint8_t TotemCategory = 0x82;
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint8_t Totems = 0x83;
} // namespace cast_result

// SMSG_SPELL_FAILURE and SMSG_SPELL_FAILED_OTHER: someone's cast was interrupted (orig:
// FUN_00809C70 and FUN_00806AD0, which read the same thing).
struct SpellFailure {
    std::uint64_t caster = 0; // packed on the wire
    std::uint8_t castCount = 0;
    std::uint32_t spellId = 0;
    std::uint8_t reason = 0;
};
[[nodiscard]] std::expected<SpellFailure, std::string> parseSpellFailure(std::span<const std::uint8_t> payload);

// MSG_CHANNEL_START (0x139): a unit began to channel a spell (orig: FUN_00801C90 reads a packed guid, the spell
// and the duration as a signed int; AzerothCore: Spell::SendChannelStart).
struct ChannelStart {
    std::uint64_t caster = 0; // packed on the wire
    std::uint32_t spellId = 0;
    std::int32_t duration = 0; // ms
};
[[nodiscard]] std::expected<ChannelStart, std::string> parseChannelStart(std::span<const std::uint8_t> payload);

// MSG_CHANNEL_UPDATE (0x13A): the time a unit's channel has left, 0 when it is over (orig: FUN_00801DB0;
// AzerothCore: Spell::SendChannelUpdate). SMSG_SPELL_DELAYED (0x1E2): the time a unit's cast was pushed back by
// (orig: FUN_00801B80; AzerothCore: Spell::Delayed). Both are a packed guid and a u32 of ms.
struct CastTimeChange {
    std::uint64_t caster = 0; // packed on the wire
    std::uint32_t time = 0;   // ms: the channel's time left, or the cast's delay
};
[[nodiscard]] std::expected<CastTimeChange, std::string> parseCastTimeChange(std::span<const std::uint8_t> payload);

// SMSG_SPELL_COOLDOWN: cooldowns starting on our own (or our pet's) spells (orig: FUN_00806DD0).
// A cooldown of 0 means "the spell's own" - Spell.dbc's RecoveryTime or CategoryRecoveryTime.
struct SpellCooldown {
    std::uint64_t guid = 0; // a full u64
    std::uint8_t flags = 0; // 1: the cooldown starts when the spell's effect ends; 2: no GCD
    struct Entry {
        std::uint32_t spellId = 0, cooldown = 0; // ms
    };
    std::vector<Entry> spells;
};
[[nodiscard]] std::expected<SpellCooldown, std::string> parseSpellCooldown(std::span<const std::uint8_t> payload);

// SMSG_COOLDOWN_EVENT (the deferred cooldown starts now) and SMSG_CLEAR_COOLDOWN (it is gone):
// u32 spell, u64 guid (orig: FUN_00804010).
struct CooldownEvent {
    std::uint32_t spellId = 0;
    std::uint64_t guid = 0;
};
[[nodiscard]] std::expected<CooldownEvent, std::string> parseCooldownEvent(std::span<const std::uint8_t> payload);

// SMSG_INITIAL_SPELLS: every spell we know and the cooldowns still running (orig: FUN_006DF050).
struct InitialSpells {
    std::vector<std::uint32_t> spells;
    struct Cooldown {
        std::uint32_t spellId = 0;
        std::uint16_t itemId = 0, category = 0;
        std::uint32_t cooldown = 0, categoryCooldown = 0; // ms left
        bool flag = false;                                // categoryCooldown's top bit, split off by the client
    };
    std::vector<Cooldown> cooldowns;
};
[[nodiscard]] std::expected<InitialSpells, std::string> parseInitialSpells(std::span<const std::uint8_t> payload);

// SMSG_LEARNED_SPELL (u32 spell, u16 the client passes on; orig 0x006E7D60), SMSG_SUPERCEDED_SPELL (u32 the old rank,
// u32 the new; 0x006E7E00) and SMSG_REMOVED_SPELL (u32; 0x006E7840): `replaced` is 0 but for the superseding.
struct SpellChange {
    std::uint32_t spell = 0;
    std::uint32_t replaced = 0;
};
[[nodiscard]] std::expected<SpellChange, std::string> parseLearnedSpell(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<SpellChange, std::string> parseSupercededSpell(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<SpellChange, std::string> parseRemovedSpell(std::span<const std::uint8_t> payload);

// SMSG_ACTION_BUTTONS: the 144 action bar slots (orig: FUN_006D8750). Each is an action id in the
// low 24 bits and its type in the top byte; type 0 is a spell. State 2 clears the bars and carries no
// slots.
inline constexpr std::size_t kActionButtons = 144;
// One bar of them: slots 0..11 are the main bar (ACTIONBUTTON1..12), the rest the other bars and pages.
inline constexpr std::size_t kSlotsPerBar = 12;
// The client fills the possess bar's 12 action words (slot 120..131) with type 0x10 and the pet-action index in
// the low byte when a pet/vehicle bar is up (FUN_005AB800 0x005AB800 -> FUN_005D3240 0x005D3240; the words start
// at the table +0x78). GetActionInfo's 0x10 branch (0x005A8F10) reads the spell from the pet-action list at
// 0x00C23508 through FUN_005A80E0 0x005A80E0.
inline constexpr std::size_t kPetBarFirst = 120;
inline constexpr std::uint8_t kPetBarType = 0x10;
[[nodiscard]] constexpr std::uint32_t petBarAction(std::size_t index) {
    return (static_cast<std::uint32_t>(kPetBarType) << 24) | (static_cast<std::uint32_t>(index) & 0x00FFFFFFU);
}
[[nodiscard]] constexpr bool isPetBarAction(std::uint32_t slot) {
    return (slot & 0xF0000000U) == (static_cast<std::uint32_t>(kPetBarType) << 24);
}
[[nodiscard]] constexpr std::size_t petBarIndex(std::uint32_t slot) {
    return static_cast<std::size_t>(slot & 0x00FFFFFFU);
}
struct ActionButtons {
    std::uint8_t state = 0;
    std::array<std::uint32_t, kActionButtons> slots{};
};
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace action_type {
inline constexpr std::uint8_t Spell = 0x00;
inline constexpr std::uint8_t Macro = 0x40;
inline constexpr std::uint8_t Item = 0x80;
} // namespace action_type
// NOLINTEND(readability-identifier-naming)
[[nodiscard]] constexpr std::uint32_t actionId(std::uint32_t slot) { return slot & 0x00FFFFFF; }
[[nodiscard]] constexpr std::uint8_t actionType(std::uint32_t slot) { return static_cast<std::uint8_t>(slot >> 24); }
// A slot value from its type byte and its 24-bit id, as CMSG_SET_ACTION_BUTTON carries it.
[[nodiscard]] constexpr std::uint32_t makeAction(std::uint8_t type, std::uint32_t id) {
    return (static_cast<std::uint32_t>(type) << 24) | actionId(id);
}
// A spell slot: the top byte 0, the spell id the whole value (CursorHasSpell 0x00515140; also how GetActionInfo,
// GetActionTexture and GameTooltip:SetAction read a spell here). An empty slot (0) passes too: callers that mean
// "holds a spell" test 0 as well.
[[nodiscard]] constexpr bool isSpellAction(std::uint32_t slot) { return actionType(slot) == action_type::Spell; }
// An item slot as GetActionInfo, GetActionTexture and GameTooltip:SetAction read it here: the top byte 0x80, the entry
// in the low 24 bits (actionId). Not checked against those client functions; the item-slot queries use itemActionEntry.
[[nodiscard]] constexpr bool isItemAction(std::uint32_t slot) { return actionType(slot) == action_type::Item; }
// The entry Action_GetItemEntry (0x005A8070) reads from an item slot: the top nibble 8 and the low 31 bits; 0 for
// another type. Wider than actionId on purpose: that function does not clear bits 24..30.
[[nodiscard]] constexpr std::uint32_t itemActionEntry(std::uint32_t slot) {
    return (slot & 0xF0000000) == 0x80000000 ? slot & 0x7FFFFFFF : 0;
}
// The slot PlaceAction gives an item (0x005AB120's item branch): 0x80000000 | the entry.
[[nodiscard]] constexpr std::uint32_t itemAction(std::uint32_t entry) { return 0x80000000 | entry; }
// A macro slot: the client tests only the top nibble (0x005648A0: `& 0xF0000000 == 0x40000000`) and the macro's id is
// the low 28 bits - a character macro is stored as type 0x41, id 1 (0x41000001: macro id 0x01000001), measured with
// the original on 2026-10-21 (T-0195).
[[nodiscard]] constexpr bool isMacroAction(std::uint32_t slot) { return (slot & 0xF0000000) == 0x40000000; }
[[nodiscard]] constexpr std::uint32_t macroId(std::uint32_t slot) { return slot & 0x0FFFFFFF; }
// The id the client's macro lookups take from a macro slot (Macro_IndexOfId's caller 0x005A7A40, 0x005A7A90,
// GetActionText 0x005A7D90: `& 0xBFFFFFFF`): only bit 30 cleared, so a character macro's 0x01000000 stays.
// GetCursorInfo reports macroId's narrower value instead.
[[nodiscard]] constexpr std::uint32_t macroRecordId(std::uint32_t slot) { return slot & 0xBFFFFFFF; }
// An equipment set slot (T-0434): the top nibble 2 (0x005A78F0) and the set's index 0..9 in the rest, the slot's
// value with bit 29 cleared (0x005A7950: `& 0xDFFFFFFF`).
[[nodiscard]] constexpr bool isEquipmentSetAction(std::uint32_t slot) { return (slot & 0xF0000000) == 0x20000000; }
[[nodiscard]] constexpr std::uint32_t equipmentSetIndex(std::uint32_t slot) { return slot & 0xDFFFFFFF; }
// An action slot holding set `index` (isEquipmentSetAction): 0x20000000 | index. Our cursor keeps a picked-up set
// in the same form; the client's keeps the index apart (cursor type 0xD, 0x00520DC0).
[[nodiscard]] constexpr std::uint32_t equipmentSetAction(std::uint32_t index) { return 0x20000000 | index; }
[[nodiscard]] std::expected<ActionButtons, std::string> parseActionButtons(std::span<const std::uint8_t> payload);
// CMSG_SET_ACTION_BUTTON (0x128): u8 slot (0..143), u32 the action as SMSG_ACTION_BUTTONS has it (0 clears it). The
// server answers nothing; the client changes its own bar (PlaceAction). Opcode from AzerothCore's table.
[[nodiscard]] std::vector<std::uint8_t> buildSetActionButton(std::uint8_t slot, std::uint32_t action);

// SMSG_SPELLNONMELEEDAMAGELOG: what a spell's direct damage did (orig: FUN_006D3840).
struct SpellDamage {
    std::uint64_t target = 0, caster = 0; // packed, the target first
    std::uint32_t spellId = 0;
    std::uint32_t damage = 0, overkill = 0;
    std::uint8_t schoolMask = 0;
    std::uint32_t absorbed = 0, resisted = 0, blocked = 0;
    bool physical = false;
    std::uint32_t hitInfo = 0; // 2: critical (the client's text tests bit 1)

    [[nodiscard]] bool crit() const { return (hitInfo & 0x2) != 0; }
};
[[nodiscard]] std::expected<SpellDamage, std::string> parseSpellDamage(std::span<const std::uint8_t> payload);

// SMSG_PERIODICAURALOG: an aura's tick (orig: FUN_007531F0). Only the damage and heal entries are
// understood here; the client reads others too (energize, leech, ...), and parsing stops at the
// first one it does not know, as the client's own default case does.
struct PeriodicTick {
    // 3/89 periodic damage (percent), 8/20 periodic heal (obs. mod health), 21/24 periodic energize
    // (obs. mod power), 64 periodic mana leech
    std::uint32_t auraType = 0;
    std::uint32_t amount = 0, over = 0;
    std::uint32_t schoolMask = 0, absorbed = 0, resisted = 0;
    bool crit = false;
    std::uint32_t powerType = 0; // energize and leech: Powers (0 mana, 1 rage, 3 energy, 6 runic power)
    float multiplier = 0.0f;     // leech: the gain per point drained

    [[nodiscard]] bool damage() const { return auraType == 3 || auraType == 89; }
    [[nodiscard]] bool heal() const { return auraType == 8 || auraType == 20; }
    [[nodiscard]] bool energize() const { return auraType == 21 || auraType == 24; }
    [[nodiscard]] bool leech() const { return auraType == 64; }
};
struct PeriodicLog {
    std::uint64_t target = 0, caster = 0;
    std::uint32_t spellId = 0;
    std::vector<PeriodicTick> ticks;
};
[[nodiscard]] std::expected<PeriodicLog, std::string> parsePeriodicLog(std::span<const std::uint8_t> payload);

// SMSG_AURA_UPDATE / SMSG_AURA_UPDATE_ALL: a unit's aura slots (orig: FUN_007300A0, entries read by
// FUN_00716510). A spell id of 0 empties the slot; _ALL replaces every slot the unit had.
// NOLINTBEGIN(readability-identifier-naming) wire protocol field or flag spelling
namespace aura_flag {
inline constexpr std::uint8_t NotCaster = 0x08; // no caster guid follows: the unit cast it on itself
inline constexpr std::uint8_t Positive = 0x10;
inline constexpr std::uint8_t Duration = 0x20; // u32 full duration, u32 remaining follow
inline constexpr std::uint8_t Negative = 0x80;
} // namespace aura_flag
// NOLINTEND(readability-identifier-naming)
struct AuraSlot {
    std::uint8_t slot = 0;
    std::uint32_t spellId = 0; // 0: the slot is empty now
    std::uint8_t flags = 0, level = 0, stack = 0;
    std::uint64_t caster = 0;
    std::uint32_t duration = 0, remaining = 0; // ms; aura_flag::Duration
};
struct AuraUpdate {
    std::uint64_t unit = 0;
    bool all = false;
    std::vector<AuraSlot> slots;
};
[[nodiscard]] std::expected<AuraUpdate, std::string> parseAuraUpdate(std::span<const std::uint8_t> payload, bool all);

// The missile-trajectory part of a cast request (cast flag 2; orig: Spell_C_SendCastSpell @ 0x0080AC90,
// docs/re/spell-rules.md "The missile trajectory"): after the targets a float pitch, a float speed, then u8 1, u32
// MSG_MOVE_STOP, the mover's packed guid and MovementInfo (Unit_WriteMovementForSpell 0x0071F060), or u8 0.
struct MissileTrajectory {
    float pitch = 0, speed = 0;
    std::optional<std::uint64_t> mover; // none: no movement block (the u8 0)
    MovementInfo movement;
};
// Spell_C_WatermarkTrajectory (0x007FE520): a Storm hash (0x0076F340, flag 1) of a mix of the coordinates' bits
// and `counter` replaces low mantissa bits of the pitch, the speed, the source and the destination, then one more
// bit of each becomes a check bit of the rest. The client does it before it writes the targets, so the targets
// carry the changed coordinates. `counter` is the client's (0x00D3F4EC): our player's guid's low dword at login,
// one more after each call.
void watermarkTrajectory(const core::StormHashTable& table, std::uint32_t counter, float& pitch, float& speed,
                         Vec3& source, Vec3& dest);

// CMSG_CAST_SPELL: u8 cast count, u32 spell, u8 cast flags (2 with a missile trajectory, else 0), the targets,
// then the trajectory (orig: FUN_0080AC90).
[[nodiscard]] std::vector<std::uint8_t> buildCastSpell(std::uint8_t castCount, std::uint32_t spellId,
                                                       const SpellTargets& targets,
                                                       const MissileTrajectory* trajectory = nullptr);
// CMSG_PET_CAST_SPELL (0x1F0), what the client sends when the caster is not our player (a pet, the vehicle we
// drive): the caster's u64 guid, then CMSG_CAST_SPELL's body (orig: the same function).
[[nodiscard]] std::vector<std::uint8_t> buildPetCastSpell(std::uint64_t caster, std::uint8_t castCount,
                                                          std::uint32_t spellId, const SpellTargets& targets,
                                                          const MissileTrajectory* trajectory = nullptr);
// Where a carried item is, as CMSG_USE_ITEM names it: the bag (0xFF for the player's own slots - worn and the
// backpack; else the equipment slot 19..22 of the bag holding it) and the slot in it (0x006D29F0, 0x00589C00).
struct ItemPlace {
    std::uint8_t bag = 0xFF, slot = 0;
    std::uint64_t guid = 0;
};
// CMSG_USE_ITEM (0x0AB): u8 bag, u8 slot, u8 cast count, u32 spell, u64 item guid, u32 glyph index (0), u8 cast
// flags (0), then the targets as CMSG_CAST_SPELL has them (orig: Spell_C_SendCastSpell's item branch, 0x0080AC90).
[[nodiscard]] std::vector<std::uint8_t> buildUseItem(std::uint8_t castCount, std::uint32_t spellId,
                                                     const ItemPlace& item, const SpellTargets& targets);
// CMSG_CANCEL_CAST: u8 0, u32 spell (orig: FUN_00808200 - the client always writes a 0 counter).
[[nodiscard]] std::vector<std::uint8_t> buildCancelCast(std::uint32_t spellId);
// CMSG_UNLEARN_SKILL (AbandonSkill, 0x005CE2C0) and CMSG_SKILL_BUY_STEP (BuySkillTier, 0x005CE6F0): u32 skill.
[[nodiscard]] std::vector<std::uint8_t> buildSkillId(std::uint32_t skill);
// CMSG_SKILL_BUY_RANK (AcceptSkillUps, 0x005CE5D0): u32 count, then count x (u32 skill, u32 points).
[[nodiscard]] std::vector<std::uint8_t> buildSkillBuyRank(std::span<const std::pair<std::uint32_t, std::uint32_t>> ups);

} // namespace ow::net
