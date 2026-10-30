#pragma once

// Melee combat: our own attack request (CMSG_ATTACKSWING / CMSG_ATTACKSTOP) and what the server
// answers with (SMSG_ATTACKSTART, SMSG_ATTACKSTOP, SMSG_ATTACKERSTATEUPDATE and the swing errors).
// Casts are T-0126 and do not go through here.
//
// Every layout below was read out of the original client, not from a protocol description:
//
//   * one handler for all of them, FUN_00756800 (".\\UnitCombat_C.cpp"), switching on the opcode;
//   * SMSG_ATTACKERSTATEUPDATE is read by FUN_00755630 (the file/line arguments in its
//     ObjectManager_FindByGuid calls say which part of the handler each read belongs to);
//   * the damage text is built from the parsed struct by FUN_007512B0 ("UnitCombatLog_C.cpp").
//
// Cross-checked against AzerothCore's writers (Unit::SendAttackStateUpdate,
// Unit::SendMeleeAttackStart/Stop, WorldSession::HandleAttackSwing/Stop), which agree field for
// field; the original client wins where they would not. docs/protocol/combat.md.

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// SMSG_ATTACKSTART: u64 attacker, u64 target. The guids are **full u64s, not packed** - orig:
// FUN_0047B400 (read 8 bytes into a 2-dword guid) twice in FUN_00756800's 0x143 case. Then the
// attacker's swing timer at unit+0xA28 is set to zero, which is what makes it swing at once.
// A packed guid here reads the rest of the packet as guid bytes and leaves 10 stray bytes
// (measured live: the server sends 16-byte payloads, 2026-10-17).
struct AttackStart {
    std::uint64_t attacker = 0, target = 0;
};
[[nodiscard]] std::expected<AttackStart, std::string> parseAttackStart(std::span<const std::uint8_t> payload);

// SMSG_ATTACKSTOP: **packed** guid attacker, **packed** guid target, u32 nowDead - orig:
// FUN_00756800's 0x144 case, which uses CDataStore_ReadPackedGuid twice and GetUInt32 (the 0x143
// case above uses full u64s instead; the asymmetry is real, and a live capture shows 16-byte
// ATTACKSTART and 13-byte ATTACKSTOP payloads).
struct AttackStop {
    std::uint64_t attacker = 0, target = 0;
    std::uint32_t nowDead = 0;
};
[[nodiscard]] std::expected<AttackStop, std::string> parseAttackStop(std::span<const std::uint8_t> payload);

// The swing errors, which carry no payload: the client shows the message and drops the swing
// (FUN_006CEE70). DeadTarget and CantAttack are handled together (UnitCombat_C.cpp:0x66).
enum class SwingError {
    NotInRange, // SMSG_ATTACKSWING_NOTINRANGE
    BadFacing,  // SMSG_ATTACKSWING_BADFACING
    DeadTarget, // SMSG_ATTACKSWING_DEADTARGET
    CantAttack, // SMSG_ATTACKSWING_CANT_ATTACK
};
[[nodiscard]] std::optional<SwingError> swingError(std::uint32_t opcode);

// The hit flags of SMSG_ATTACKERSTATEUPDATE (its first field). Named after what the client's
// combat text does with them (FUN_007512B0) and the server's comments; "sub damage" is the
// per-school split that follows the count.
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
namespace hit_flag {
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t Debug = 0x00000001; // the debug tail follows
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t Offhand = 0x00000004; // the off-hand swing
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t Miss = 0x00000010; // dodged, parried, blocked or missed
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t FullAbsorb = 0x00000020; // the absorb list follows
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t PartialAbsorb = 0x00000040; // ... and so does this one
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t FullResist = 0x00000080; // the resist list follows
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t PartialResist = 0x00000100; // ... and so does this one
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t CriticalHit = 0x00000200; // crit
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t RolledDodge = 0x00000400;
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t RolledParry = 0x00000800;
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t RolledBlock = 0x00001000;
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t Block = 0x00002000; // the blocked amount follows
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t NoAnimation = 0x00040000;
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t Glancing = 0x00010000;
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t Crushing = 0x00020000;
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t RageGain = 0x00800000; // an extra amount follows
// NOLINTNEXTLINE(readability-identifier-naming) wire protocol field or flag spelling
inline constexpr std::uint32_t FakeDamage = 0x01000000;
} // namespace hit_flag

// How many schools (sub damages) a single swing can carry. The client has room for six; the server
// sends one (physical) plus one more when a spell school is involved.
inline constexpr std::size_t kMaxSchools = 7;

struct SchoolDamage {
    std::uint32_t mask = 0;   // SpellSchoolMask bit
    float damage = 0.0f;      // as sent (float)
    std::uint32_t amount = 0; // the same damage as an integer, which is what the text shows
};

struct AttackerStateUpdate {
    std::uint32_t hitInfo = 0;
    std::uint64_t attacker = 0, target = 0;
    std::uint32_t damage = 0, // the full damage, all schools
        overkill = 0;         // damage beyond the victim's remaining health
    std::size_t schoolCount = 0;
    std::array<SchoolDamage, kMaxSchools> schools{};
    std::array<std::uint32_t, kMaxSchools> absorbed{}, resisted{};
    std::uint8_t victimState = 0;    // 1 hurt, 2 dodged, 3 parried, 4 blocked, 5 blocked, 6 missed
    std::uint32_t attackerState = 0; // never used by the client (FUN_007512B0 ignores it)
    std::uint32_t meleeSpellId = 0;  // 0 for a plain swing, a spell id when a melee spell hit
    std::uint32_t blocked = 0;       // hit_flag::Block
    std::uint32_t rageGain = 0;      // hit_flag::RageGain

    [[nodiscard]] bool hit(std::uint32_t flag) const { return (hitInfo & flag) != 0; }
    [[nodiscard]] bool miss() const { return hit(hit_flag::Miss); }
    [[nodiscard]] bool crit() const { return hit(hit_flag::CriticalHit); }
};
[[nodiscard]] std::expected<AttackerStateUpdate, std::string>
parseAttackerStateUpdate(std::span<const std::uint8_t> payload);

// SMSG_ENVIRONMENTAL_DAMAGE_LOG: full u64 victim, u8 type, u32 damage, u32 **absorbed**, u32
// resisted. orig: FUN_00756800's 0x1FC case, which reads the victim as a full u64 (like
// SMSG_ATTACKSTART, unlike the packed attack stop) and shows the type's own message. The order is
// the client's: a 21-byte live payload has its damage right after the type (2026-10-13). AzerothCore
// writes amount, **resisted, absorbed**, i.e. the last two swapped (docs/re/server-quirks.md).
namespace environmentDamage {
inline constexpr std::uint8_t kExhausted = 0; // fatigue: out of breath in deep water
inline constexpr std::uint8_t kDrowning = 1;
inline constexpr std::uint8_t kFall = 2;
inline constexpr std::uint8_t kLava = 3;
inline constexpr std::uint8_t kSlime = 4;
inline constexpr std::uint8_t kFire = 5;
} // namespace environmentDamage

struct EnvironmentalDamage {
    std::uint64_t victim = 0;
    std::uint8_t type = 0; // an environmentDamage value
    std::uint32_t damage = 0, absorbed = 0, resisted = 0;
};
[[nodiscard]] std::expected<EnvironmentalDamage, std::string>
parseEnvironmentalDamageLog(std::span<const std::uint8_t> payload);

// SMSG_SPELLENERGIZELOG: packed guid target, packed guid caster, u32 spell, u32 power type, u32
// amount. orig: 0x006D3EF0 -> 0x006D3DF0; the client shows the gain as floating text over the
// target (the druid's Innervate, a potion, ...).
struct EnergizeLog {
    std::uint64_t target = 0, caster = 0;
    std::uint32_t spellId = 0;
    std::uint8_t powerType = 0;
    std::uint32_t amount = 0;
};
[[nodiscard]] std::expected<EnergizeLog, std::string> parseEnergizeLog(std::span<const std::uint8_t> payload);

// SMSG_THREAT_UPDATE and SMSG_HIGHEST_THREAT_UPDATE: packed unit guid, then (for the latter)
// packed highest-threat victim, u32 count, and count packed victim/u32 threat pairs. orig:
// 0x00741C90 -> 0x007417A0 (docs/protocol/combat.md).
struct ThreatEntry {
    std::uint64_t victim = 0;
    std::uint32_t threat = 0;
};
struct ThreatUpdate {
    std::uint64_t unit = 0;
    std::uint64_t highest = 0;
    bool hasHighest = false;
    std::vector<ThreatEntry> entries;
};
[[nodiscard]] std::expected<ThreatUpdate, std::string> parseThreatUpdate(std::span<const std::uint8_t> payload,
                                                                         bool hasHighest);

struct ThreatRemove {
    std::uint64_t unit = 0, victim = 0;
};
[[nodiscard]] std::expected<ThreatRemove, std::string> parseThreatRemove(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<std::uint64_t, std::string> parseThreatClear(std::span<const std::uint8_t> payload);

struct AiReaction {
    std::uint64_t unit = 0;
    std::uint32_t reaction = 0;
};
[[nodiscard]] std::expected<AiReaction, std::string> parseAiReaction(std::span<const std::uint8_t> payload);

struct Emote {
    std::uint32_t id = 0;
    std::uint64_t unit = 0;
};
[[nodiscard]] std::expected<Emote, std::string> parseEmote(std::span<const std::uint8_t> payload);

// CMSG_ATTACKSWING: the target's guid and nothing else. The client checks range, facing and
// CanAttack itself first (CGUnit_C::MeleeAttack, FUN_0072BDB0), and the guid is a **full u64,
// not packed** - orig: Player_C.cpp:0x2e10, FUN_006E2610, which does PutUInt32(0x141) followed by
// CDataStore::PutUInt64(target). (AzerothCore reads it with `recvData >> guid` on an ObjectGuid,
// which is the unpacked form too; a packed guid here makes the server throw a ByteBufferException.)
[[nodiscard]] std::vector<std::uint8_t> buildAttackSwing(std::uint64_t target);

} // namespace ow::net
