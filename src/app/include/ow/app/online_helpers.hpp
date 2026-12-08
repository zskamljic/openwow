#pragma once

#include "ow/app/passenger.hpp"
#include "ow/client/movement_sender.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/net/quest.hpp"
#include "ow/world/character.hpp"
#include "ow/world/player.hpp"

#include "ow/core/function_ref.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ow::db {
class Database;
}

namespace ow::app {

// Map.dbc: the directory under World\Maps for a map id.
std::optional<std::string> mapDirectory(const db::Database& db, std::uint32_t mapId);
// ChrRaces.dbc: a race's own language (BaseLanguage, a Languages.dbc id), the client's default chat language
// (orig 0x006D5E70); nullopt for a race the table lacks, or without the table.
std::optional<std::uint32_t> raceLanguage(const db::Database& db, std::uint8_t race);
// Emotes.dbc: an emote's animation (AnimId, an AnimationData.dbc id); nullopt for an emote the table lacks.
std::optional<std::uint32_t> emoteAnimationId(const db::Database& db, std::uint32_t emote);

// What the client looks at on a unit before it plays an emote's animation (SMSG_EMOTE).
struct EmoteUnit {
    std::uint8_t standState = 0;    // UNIT_FIELD_BYTES_1 byte 0
    bool swimming = false;          // movement flag Swimming
    std::uint32_t channelSpell = 0; // UNIT_CHANNEL_SPELL
    std::uint32_t unitFlags = 0;    // UNIT_FIELD_FLAGS
    bool attacking = false;         // it has an attack target
    std::uint16_t current = 0xFFFF; // the animation it plays now
};
// The animation a unit plays once for SMSG_EMOTE, or nullopt where the client plays none: asleep, swimming, the
// emote's animation out of AnimationData's range or already playing, channelling, or fighting (UNIT_FIELD_FLAGS
// 0x800 or an attack target) unless the animation is LiftOff or Land (192, 200).
std::optional<std::uint16_t> emoteAnimation(std::uint32_t animationId, const EmoteUnit& unit);

// An Emotes.dbc row as CGPlayer_C_DoTextEmote 0x006DD9E0 reads it.
struct EmoteRow {
    std::uint32_t animation = 0;     // +8 AnimId
    std::uint32_t flags = 0;         // +0xC
    std::uint32_t specProc = 0;      // +0x10 EmoteType
    std::uint32_t specProcParam = 0; // +0x14: the stand state EmoteType 1 asks for
};
// Our unit as 0x006DD9E0 and its flag check 0x004F5410 read it.
struct TextEmoteSelf {
    std::uint32_t unitFlags = 0;              // UNIT_FIELD_FLAGS
    std::uint8_t standState = 0;              // UNIT_FIELD_BYTES_1 byte 0
    std::uint32_t moveFlags = 0;              // CMovement +0x44
    std::optional<std::uint32_t> splineFlags; // CMovement +0xBC (a server spline moving us): its flags +0x20
    bool locallyControlled = true;            // CGUnit_C_IsLocallyControlled
};
// What 0x006DD9E0 does for one text emote. `send` also puts the weapons away first (SetSheathState(0, 1, 0)).
struct TextEmotePlan {
    bool send = false;
    bool runningError = false;              // GameError_Show(0x14C) ERR_NOEMOTEWHILERUNNING, and nothing else
    std::optional<std::uint8_t> standState; // CGPlayer_C_RequestStandState (EmoteType 1, a state in mask 0x10B)
    bool playAnimation = false;             // the row's animation, if 0x00724410 lets the unit play it
};
// `row`: the EmotesText row's Emotes row (+8), nullopt when the table lacks it (then nothing happens).
[[nodiscard]] TextEmotePlan planTextEmote(const std::optional<EmoteRow>& row, const TextEmoteSelf& self);
// orig: 0x00724410, which CGPlayer_C_DoTextEmote 0x006DD9E0 asks before it plays the emote's animation on our unit:
// only while it moves (the server's SMSG_EMOTE plays it otherwise), alive, standing, not falling, not channeling,
// precasting, attacking or turning in place, and not with the ranged weapon drawn for an auto-repeat spell.
struct SelfEmoteGate {
    bool deathLike = false; // 0x0071F560: dead, feigning, stand state 7 or a death-like animation playing
    std::uint8_t standState = 0;
    std::uint32_t moveFlags = 0; // CMovement +0x44
    bool fallingFast = false;    // FUN_005FEE10: falling with speed
    bool lootingObject = false;  // looting something that is neither a fishing node nor a living unit (0x007222A0)
    bool channeling = false;     // UNIT_CHANNEL_SPELL
    bool precast = false;        // +0xA38 0x400
    bool attackTarget = false;   // +0xA20
    bool turningInPlace = false; // the model's catch-up turn
    std::uint8_t stored = 0;     // +0xB5C
    bool autoRepeat = false;     // +0xA38 0x200
    bool emoteChain = false;     // +0x9F8
};
[[nodiscard]] bool selfEmotePlays(const SelfEmoteGate& self);

// Emotes.dbc's row; nullopt without the table or the row.
[[nodiscard]] std::optional<EmoteRow> emoteRow(const db::Database& db, std::uint32_t emote);

// A unit's emote chain: CGUnit_C +0x9FC, 4 x (u32 due time, u32 emote) with +0xA00 = -1 when idle, and +0xA38 0x8000
// (restore the sheath state at the next whole-model animation end). docs/re/character.md "Emote chains".
class EmoteChain {
public:
    using RowOf = core::FunctionRef<std::optional<EmoteRow>(std::uint32_t emote)>;
    using DurationOf = core::FunctionRef<std::uint32_t(std::uint32_t animation)>;

    // orig: 0x0071A260 (the quest-giver handlers, and 0x007207C0 from GossipInfo_Show / QUEST_DETAILS /
    // OFFER_REWARD). Keeps the pairs whose emote has a row with EmoteType 0, the first's delay counted from `nowMs`.
    // True when the unit saves its sheath state (+0xB58 = +0xB5C) to restore at the chain's end. The client reads
    // the saving test at the input pair's index of the kept slots (not the kept slot's), as here; it keeps more
    // than 4 pairs past the array, which openwow refuses (no packet gives it more than the 4 OFFER_REWARD caps).
    bool set(std::span<const net::QuestEmote> pairs, std::uint32_t nowMs, RowOf row);
    // orig: 0x0073ADC0 (each frame, from 0x0073DAB0). The emote animation to play now (CGUnit_C_PlayAnimation(anim,
    // 0)); the next one is due 500 ms after this one's length (0x0082CED0) from `nowMs`.
    std::optional<std::uint32_t> step(std::uint32_t nowMs, RowOf row, DurationOf durationOf);
    // +0xA38 0x8000: set at the chain's end; CGUnit_C_OnModelAnimationEnd 0x0073BBD0 restores the saved state
    // (SetSheathState(+0xB58, 1, 0)) at the next whole-model end and clears it.
    [[nodiscard]] bool restorePending() const { return m_restore; }
    void restored() { m_restore = false; }
    [[nodiscard]] bool active() const { return m_slots[0].emote != kIdle; }

private:
    static constexpr std::uint32_t kIdle = 0xFFFFFFFF;
    struct Slot {
        std::uint32_t time = 0;
        std::uint32_t emote = 0;
    };
    // The unit's constructor sets +0xA00 to -1; the rest starts zeroed.
    static constexpr std::array<Slot, 4> initialSlots() {
        std::array<Slot, 4> slots{};
        slots[0].emote = kIdle;
        return slots;
    }
    std::array<Slot, 4> m_slots = initialSlots();
    bool m_restore = false;
};

// --map's value as that directory: a directory ("Azeroth", any case), a map id ("0") or a map's English name
// ("Eastern Kingdoms", any case). Unknown: an error that lists every directory. Without Map.dbc the value as given.
std::expected<std::string, std::string> resolveMap(const db::Database& db, std::string_view value);

// The race, gender and customisation a character from SMSG_CHAR_ENUM is drawn with.
world::CharacterAppearance appearanceOf(const net::CharacterInfo& c);

// AnimationData.dbc ids of a game object's state animations (names/fallbacks verified against the DBC).
namespace goAnim {
constexpr std::uint16_t kClose = 146, kClosed = 147, kOpen = 148, kOpened = 149, kDestroy = 150, kDestroyed = 151;

// The type handler's animation state (its +0x10), not GAMEOBJECT_BYTES_1 byte 0. The table at 0x00ADA938
// maps handler states 0..7 to Spawn, Closed, Open, Opened, Close, Destroy, Destroyed, Rebuild.
constexpr std::uint8_t kSpawned = 0, kClosedHandler = 1, kOpening = 2, kOpenedHandler = 3, kClosing = 4,
                       kDestroying = 5, kDestroyedHandler = 6, kRebuilding = 7;

constexpr std::uint16_t animationId(std::uint8_t handler) {
    switch (handler) {
    case kSpawned: return 145; // Spawn
    case kClosedHandler: return kClosed;
    case kOpening: return kOpen;
    case kOpenedHandler: return kOpened;
    case kClosing: return kClose;
    case kDestroying: return kDestroy;
    case kDestroyedHandler: return kDestroyed;
    case kRebuilding: return 152; // Rebuild
    default: return kClosed;
    }
}

// GAMEOBJECT_BYTES_1 byte 0: the one-shot played on a change, and the sequence held afterwards. Verified
// in the original client: a door played handler 4 (Close) then held 1 (Closed), and handler 2 (Open) for
// its 3000 ms sequence before holding 3 (Opened); a chest's 667 ms sequences had finished by the next
// frame sample. An object that spawns in its final state goes straight to the held animation.
constexpr std::uint8_t oneShot(std::uint8_t state) {
    if (state == 0) {
        return kOpening;
    }
    if (state == 2) {
        return kDestroying;
    }
    return kClosing;
}
constexpr std::uint8_t held(std::uint8_t state) {
    if (state == 0) {
        return kOpenedHandler;
    }
    if (state == 2) {
        return kDestroyedHandler;
    }
    return kClosedHandler;
}

} // namespace goAnim

// What a character from SMSG_CHAR_ENUM wears.
world::Equipment equipmentOf(const net::CharacterInfo& c);

// What the character screen shows a character from SMSG_CHAR_ENUM wearing (orig: 0x004E3CD0's item loop): no helm
// with the "hide helm" flag (0x400), no cloak with "hide cloak" (0x800); a hunter (class 3) holds the ranged weapon
// and no hand weapons, anyone else no ranged weapon. The client hangs the ranged item on hand point 2 from the
// Weapon directory (CCharacterComponent_WeaponAttachment 0x004EACD0, slot 17 unsheathed), as it does a non-shield
// off hand, so it is given here as the off hand. The bags (slots 19..22) go along for the quiver.
world::Equipment characterSelectEquipment(const net::CharacterInfo& c);

// The scale of the character screen's pet (orig: 0x004E3CD0): CreatureModelData's model scale times
// CreatureDisplayInfo's for its display; with a CreatureFamily row for its family, instead that family's scale at
// its level: min + (max - min) * (level - minLevel) / (maxLevel - minLevel), the level held to that range. nullopt
// without a display or model row (the client draws no pet then).
std::optional<float> characterSelectPetScale(const db::Database& db, const net::CharacterInfo& c);

// The player controller's state in network terms.
// `passenger`: the transport we ride, whose block (Passenger::transportInfo) every packet then carries.
client::MoverState moverState(const world::PlayerController& player, const Passenger* passenger = nullptr);

} // namespace ow::app
