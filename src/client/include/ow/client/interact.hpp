#pragma once

// What a right-click on a unit or a game object does, decided the way the client decides it.
//
// The client's InteractUnit (0x005277B0) targets the object and calls its vtable +0xB0: CGUnit_C (and
// CGPlayer_C) 0x00731260, CGCorpse_C 0x00706010, and for a game object a per-type use handler (the
// plain one is 0x007116C0, which sends CMSG_GAMEOBJ_USE). This file is the decision; Session::interact
// sends the packet. See docs/protocol/loot.md "Interacting".

#include "ow/net/unit_flags.hpp"
#include "ow/object/object_manager.hpp"

#include <cstdint>

namespace ow::client {

enum class Interaction : std::uint8_t {
    None,          // nothing the client would do (or a branch we do not take yet, see below)
    Loot,          // a dead creature we may loot: CMSG_LOOT
    Skin,          // dead, not lootable, UNIT_FLAG_SKINNABLE: the client casts its skinning spell
    Gossip,        // UNIT_NPC_FLAGS 0x1: CMSG_GOSSIP_HELLO
    QuestGiver,    // a quest giver with a status other than none/unavailable: CMSG_QUESTGIVER_HELLO
    Vendor,        // UNIT_NPC_FLAGS 0x80: CMSG_LIST_INVENTORY (0x006DAF60)
    Trainer,       // UNIT_NPC_FLAGS 0x10: CMSG_TRAINER_LIST (0x006D1F20)
    SpellClick,    // UNIT_NPC_FLAGS 0x01000000: CMSG_SPELLCLICK (0x006D2740; a vehicle's seat, docs/re/vehicles.md)
    OtherNpc,      // the client's other NPC branches (taxi, banker, ...): later tasks
    Attack,        // not an NPC we can talk to: the client starts a melee attack if it can
    UseGameObject, // CMSG_GAMEOBJ_USE
};

// UNIT_DYNAMIC_FLAGS bit 0x1: the server says we may loot this corpse.
inline constexpr std::uint32_t kDynamicFlagLootable = 0x1;
// UNIT_FIELD_FLAGS 0x04000000: skinnable once looted (AzerothCore's UNIT_FLAG_SKINNABLE).
inline constexpr std::uint32_t kUnitFlagSkinnable = net::unit_flag::Skinnable;
// UNIT_FIELD_FLAGS 0x02000000: the client never treats a unit with it as an NPC to talk to (0x00729530).
inline constexpr std::uint32_t kUnitFlagNoNpcInteract = net::unit_flag::NoNpcInteract;
// UNIT_FIELD_FLAGS_2 0x4000: an NPC that talks to us whatever its reaction (AzerothCore's
// UNIT_FLAG2_ALLOW_ENEMY_INTERACT).
inline constexpr std::uint32_t kUnitFlag2AllowEnemyInteract = net::unit_flag2::AllowEnemyInteract;
// UNIT_NPC_FLAGS 0x1: gossip; 0x10 trainer, 0x80 vendor, 0x2000 flight master (the chooser asks the flight
// master before the vendor).
inline constexpr std::uint32_t kNpcFlagGossip = 0x1;
inline constexpr std::uint32_t kNpcFlagTrainer = 0x10;
inline constexpr std::uint32_t kNpcFlagVendor = 0x80;
inline constexpr std::uint32_t kNpcFlagFlightMaster = 0x2000;
// UNIT_NPC_FLAGS 0x4000..0x800000: the chooser's branches after the trainer's and before the spell click's.
inline constexpr std::uint32_t kNpcFlagsBeforeSpellClick = 0x00FFC000;
inline constexpr std::uint32_t kNpcFlagSpellClick = 0x01000000;
// UNIT_FIELD_FLAGS_2 (0x0071C570): 0x2000 no spell click; 0x1000 only for a unit in our party or raid
// (Party_IsSelfOrMember 0x0052C8C0, the raid walk 0x00573200), including its charmer or creator.
inline constexpr std::uint32_t kUnitFlag2NoSpellClick = net::unit_flag2::NoSpellClick;
inline constexpr std::uint32_t kUnitFlag2SpellClickInGroup = net::unit_flag2::SpellClickInGroup;
// SMSG_QUESTGIVER_STATUS values the client does not open a quest dialog for (0x006D1DE0): none and
// unavailable.
inline constexpr std::uint8_t kQuestStatusNone = 0, kQuestStatusUnavailable = 1;

// Loot range. The client sends CMSG_LOOT for a creature within max(5, our combat reach + its combat
// reach + 4/3) yards (0x004F5F40, the melee range); beyond that, with the autoInteract cvar, it walks
// there first (click-to-move action 6) and sends nothing yet. orig: 0x006DAD90.
[[nodiscard]] float lootRange(const object::Object& self, const object::Object& target);
// How far a game object's use handler reaches, from GAMEOBJECT_BYTES_1's type byte. The chest handler (type 4,
// also the herbs and mines; 0x0070C4E0) sets 10 yards at 0x00A33578; 0 means the handler has no range limit
// (the type's own spell/lock tests decide). The check itself expands the object's model box by this distance
// (0x0070FA70), which we approximate with the distance to its position. orig: 0x0070F680 -> handler +0x1C.
[[nodiscard]] float gameObjectUseRange(const object::Object& gameObject);
// An NPC within its combat reach + 4 yards answers (0x006DDBB0); beyond that the client walks there
// (click-to-move action 5) or, without the autoInteract cvar, says ERR_TOO_FAR_TO_INTERACT (error 0x2C9).
[[nodiscard]] float npcInteractRange(const object::Object& target);

// CGUnit_C_CanInteractAsNpc (0x00729530): `target` has an npc flag, not UNIT_FIELD_FLAGS 0x02000000, and is
// `talkable` (both at least neutral) or allows enemies (UNIT_FIELD_FLAGS_2 0x4000).
[[nodiscard]] bool canInteractAsNpc(const object::Object& target, bool talkable);

// What right-clicking `target` (a creature or a player) does, from `self`'s side. `talkable` is the
// client's reaction test in 0x00729530: both units at least neutral to each other (reaction > 2);
// the caller has the faction tables (app::Factions). `questStatus` is Session::questGiverStatus.
//
// The order is the client's (0x00731260): a dead unit not showing the "dead" dynamic flag is looted
// when lootable (CanBeLooted 0x00717B60: health 0 and UNIT_DYNAMIC_FLAGS & 1), else skinned when
// skinnable; a live NPC we can talk to goes through the NPC chooser (0x006DDBB0: gossip first, then a
// quest giver, then the other services in flag order); anything else is an attack. Before all of it: with no
// health ourselves (`self`, UNIT_FIELD_HEALTH below 1; a ghost has 1) the click does nothing. The client lets a
// dead player through while a unit it possesses is its far sight (0x006DD060: player +0x1858 & 1, PLAYER_FARSIGHT,
// 0x004F7250), and then only attacks with that unit; we keep no such state, so dead is always nothing. Also not
// here: the vehicle seat test 0x006D7AA0. CanBeLooted's time test (+0xAC0) is the unit's time of death and always
// holds (docs/re/click-to-move.md). Skin is the flag alone: the spell and skill tests are skinKind and
// skinningSkillNeeded below.
// `targetInGroup` is the caller's Party_IsSelfOrMember answer for `target`: the FLAGS_2 0x1000 spell click
// is refused without it. Loot and skinning never ask.
[[nodiscard]] Interaction unitInteraction(const object::Object& self, const object::Object& target, bool talkable,
                                          std::uint8_t questStatus, bool targetInGroup = false);

// Which gathering skill "skins" a creature, from its cache record's type flags (orig: 0x00715E50): 0x100 herbs
// (1), 0x200 a mining pick (2), 0x8000 engineering (3), else 0, plain skinning. It is the EffectMiscValue of the
// SKINNING (0x5F) spell the client casts (g_skinSpells 0x00BE5D6C[kind], filled by SpellBook_AddSpell).
[[nodiscard]] std::uint32_t skinKind(std::uint32_t creatureTypeFlags);
// The skill a creature of `level` needs to be skinned, as the client tests it before casting (orig: 0x00731260):
// below 11: 1; below 20: (level * 5 - 50) * 2; else level * 5. A lower value of the spell's SKINNING effect is
// error 0xEF ERR_USE_LOCKED_WITH_SPELL_KNOWN_SI ("Requires <spell> <skill>").
[[nodiscard]] int skinningSkillNeeded(int level);

} // namespace ow::client
