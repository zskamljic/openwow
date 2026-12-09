#pragma once
/// @file game_world.hpp
/// What the in-game Lua API asks of the world (T-0327): the objects, whom the player targets and points at,
/// names and how units react to each other. The app implements GameWorld over its session and targeting
/// (app/game_ui.cpp) and hands it to FrameScript::Environment::world; without one the unit functions answer
/// as the client does with no objects (docs/re/ui.md "The in-game API").
///
/// Also here, because both the Lua functions and the app's event pump use them: the client's unit tokens
/// ("player", "target", "party1pet", "targettarget", a name; orig 0x0060ABF0) and the field events it fires
/// for the units it watches (orig 0x00614190; docs/re/ui.md "Units").

#include "ow/net/achievement.hpp"
#include "ow/net/equipment_set.hpp"
#include "ow/net/gm_ticket.hpp"
#include "ow/net/gossip.hpp"
#include "ow/net/group.hpp"
#include "ow/net/logs.hpp"
#include "ow/net/loot.hpp"
#include "ow/net/merchant.hpp"
#include "ow/net/query.hpp"
#include "ow/net/quest.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/item_state.hpp"
#include "ow/ui/spell_text.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ow::db {
class Database;
}

namespace ow::ui {

struct CombatLogEntry; // combat_log.hpp

/// UnitVehicleSkin's answers: the two strings at 0x00AD8660, else the empty string at 0x009E14FF.
[[nodiscard]] inline const char* vehicleSkinName(std::uint32_t skin) {
    if (skin == 0) {
        return "Natural";
    }
    return skin == 1 ? "Mechanical" : "";
}

/// SMSG_ENCHANTMENTLOG with the client clock at arrival, as the app's combat-log pump sees it (T-0363).
struct EnchantmentLogView {
    std::uint64_t target = 0, caster = 0;
    std::uint32_t itemEntry = 0, enchantSpell = 0;
    std::uint32_t at = 0; ///< milliseconds on the client clock, as Session::now reports
};

/// One visible row of the reputation frame (GetFactionInfo's 13 answers, 0x005D0DA0). The client's boolean
/// answers are the number 1 or nil, so the Lua layer pushes them as flags; `standingID` is the rank plus one.
struct FactionInfo {
    std::string name, description;
    int standingID = 0;
    int barMin = 0, barMax = 0, barValue = 0;
    bool atWarWith = false, canToggleAtWar = false;
    bool isHeader = false, isCollapsed = false, hasRep = false, isWatched = false, isChild = false;
};

/// One of a quest's five reward reputations as its record keeps them (+0x28A4 faction, +0x28B8 value id,
/// +0x28CC override).
struct QuestRewardReputation {
    std::uint32_t faction = 0;
    std::int32_t valueId = 0;
    std::int32_t override = 0;
};

/// The rows QuestFrame_SetReputationRows (0x0058D050) builds: Faction.dbc id and amount (hundredths of a point),
/// at most ten (ids 0x00C01840, amounts 0x00C01818, count 0x00C0173C).
struct ReputationRewardRow {
    std::uint32_t faction = 0;
    std::int32_t amount = 0;
};
inline constexpr std::size_t kReputationRewardRows = 10;
struct ReputationRewardRows {
    std::array<ReputationRewardRow, kReputationRewardRows> rows{};
    std::size_t count = 0;
};

/// GetWatchedFactionInfo's five answers (0x005D1240).
struct WatchedFactionInfo {
    std::string name;
    int standingID = 0;
    int barMin = 0, barMax = 0, barValue = 0;
};

/// One entry of SMSG_SET_FACTION_STANDING (0x124) as the chat lines need it (0x005D20A0).
struct FactionStandingChangeView {
    std::uint32_t reputationIndex = 0;
    std::uint32_t factionId = 0; ///< Faction.dbc id, for the name in the client's lines
    std::int32_t delta = 0;
    int oldRank = 0, newRank = 0;
    bool message = false;     ///< whether 0x0050B8C0 printed a delta line at all
    bool generic = false;     ///< 0x0050B8C0's "without the number" form
    bool rankMessage = false; ///< the "You are now ..." line was allowed by the flags
    bool rankUp = false;      ///< the rank increased, for the rank-up effect
};

/// The whole standing packet, taken once and posted as chat/events by GameUi::fireWorldEvents.
struct FactionStandingEventView {
    float referBonus = 0.0f;
    bool showIncrease = false;
    bool questLogUpdate = false;
    bool rankEffect = false;      ///< 0x006F9260's effect kind 9, only with showIncrease and a rank increase
    bool tutorialTrigger = false; ///< a newly set tutorial bit 0xF (0x00530840)
    std::vector<FactionStandingChangeView> changes;
};

/// A rank-up visual's key (0x006F9260's effect kind 9, model "HARDCODED Reputation").
struct FactionRankEffectView {
    std::uint64_t unit = 0;
};

/// A group loot roll's chat line (client::LootRollNotice), once its item and player are cached.
struct LootRollNoticeView {
    enum class Kind : std::uint8_t { Roll, Won, AllPassed };
    Kind kind = Kind::Roll;
    std::uint32_t itemId = 0, randomPropertyId = 0, randomSuffix = 0;
    std::uint64_t player = 0; ///< the roller or winner; 0 for AllPassed
    std::int8_t number = 0;   ///< negative for a choice without a roll
    std::uint8_t type = 0;
    bool autoPass = false;
};

/// The companion list a companion spell is kept in (orig: 0x0053B410: Effect[0] SUMMON a critter, else
/// EffectApplyAuraName[0] MOUNTED a mount, else neither). The Lua names are "CRITTER" and "MOUNT" (0x00ACCCC4); the
/// action and cursor functions say "UNKNOWN" for the third.
enum class CompanionType : std::uint8_t { Critter, Mount, Unknown };

/// A spell as GetSpellInfo and the spellbook functions answer it (orig: 0x00540A30 and friends).
struct SpellView {
    std::uint32_t id = 0;
    std::string name, rank;
    std::string icon;       ///< "Interface\\Icons\\Spell_Fire_FlameBolt"; empty without one
    std::string activeIcon; ///< a toggled spell's icon while it is on (activeIconID); empty without one
    std::uint32_t cost = 0;
    std::int32_t powerType = 0;
    std::uint32_t castTime = 0; ///< ms
    float minRange = 0.0f, maxRange = 0.0f;
    std::uint32_t attributes = 0; ///< Spell.dbc's Attributes (the first word)
    bool passive = false;         ///< Attributes 0x40 (orig: IsPassiveSpell 0x00541340)
    bool attack = false;          ///< Effect[0] is ATTACK (78): Auto Attack (orig: 0x005A96D0)
    bool autoShot = false;        ///< Attributes 0x2 and AttributesEx2 0x20: a ranged auto-repeat (Auto Shot, Shoot)
    bool tradeSkill = false;      ///< Attributes 0x20
    bool channelNamed = false;    ///< AttributesEx 0x20000000: the player's channel bar shows its name too
    bool reagents = false;        ///< a Reagent with a ReagentCount above 0 (IsConsumableAction, orig: 0x005A9360)
    /// A companion (Spell_IsCompanion 0x008009B0) and its list; nothing for any other spell.
    std::optional<CompanionType> companion;
    std::int32_t creature = 0;      ///< EffectMiscValue[0]: a companion's creature (GetCompanionInfo's first value)
    std::uint32_t activeIconId = 0; ///< activeIconID: GetCompanionInfo shows activeIcon only with one
};

/// The spellbook (orig: built by 0x00542030): every known spell in book order (0x00BE6D88, count 0x00BE8D98), the
/// same with only each spell's highest rank (0x00BE5D88, count 0x00BE8D9C; the book without ShowAllSpellRanks), and
/// the tabs (0x00BE8DD0), each a run of both lists. Tab 0 is General (GENERAL_SPELLS, Ability_Kick); the others are
/// skill lines (SkillLine.dbc's name and icon). GetSpellTabInfo sums the counts of the tabs before for the offsets.
struct SpellBook {
    struct Tab {
        std::string name, icon;
        std::size_t count = 0, highestCount = 0;
    };
    std::vector<std::uint32_t> spells, highest;
    std::vector<Tab> tabs;
    /// The forms bar's spells in its order (orig: 0x00BE8E2C, count 0x00BE8E28; docs/re/action-bar.md "The forms bar").
    std::vector<std::uint32_t> forms;
};

/// A form's state as the forms functions read it: the client's entry flags +4 (Spell_C_CanCast's answer, no target)
/// and +5 (Spell_C_HasPower failed), kept by 0x0053CF10 and 0x0053D1B0, and whether it is on (0x00802CB0).
struct ShapeshiftFormState {
    bool usable = false;     ///< +4
    bool noPower = false;    ///< +5
    bool active = false;     ///< its aura is on the player
    bool shapeshift = false; ///< an effect applies MOD_SHAPESHIFT (36): the form byte says when it changes
};

/// What the action functions read of a slot (orig: the per-slot caches usable 0x00C1DED8, no-mana 0x00C1DC98,
/// count 0x00C1E118, filled by 0x005A9F50 each time the bar is updated).
struct ActionState {
    bool usable = false, noMana = false;
    std::optional<bool> inRange;                        ///< nothing when the action has no target to be in range of
    std::uint32_t count = 0;                            ///< an item slot's carried count; a spell's reagent count
    double cooldownStart = 0.0, cooldownDuration = 0.0; ///< GetTime seconds; 0, 0 for none
    bool current = false; ///< IsCurrentAction: the spell being cast, or the swing that is on
    bool attack = false;  ///< IsAttackAction: an attack spell (Auto Attack)
};

struct SpellCooldown {
    double start = 0.0, duration = 0.0; ///< GetTime seconds
    bool enabled = true;                ///< false while a cooldown waits on the spell's aura to end (flag 1)
};

/// What GetPetActionInfo answers (0x005D4EC0); nullopt while the bar is empty. The names and textures of
/// commands and modes are global-string keys ("PET_ACTION_ATTACK", "PET_AGGRESSIVE_TEXTURE", ...).
struct PetActionView {
    std::string name, subtext, texture;
    bool token = false, active = false;
    bool autoCastAllowed = false, autoCastEnabled = false;
    bool attack = false; ///< IsPetAttackAction: the raw slot is the attack command
};

/// A unit's cast as UnitCastingInfo answers it (orig: CGUnit_C+0xA6C spell, +0xA78/+0xA7C start and end ms), or its
/// channel as UnitChannelInfo does (+0xA80 spell, +0xA84/+0xA88 start and end).
struct UnitCastView {
    std::uint32_t spellId = 0;
    double start = 0.0, end = 0.0; ///< GetTime seconds
    std::uint8_t castId = 0;       ///< the cast's counter, as UNIT_SPELLCAST_* carry it; a channel has none
};

/// A cast event for the UNIT_SPELLCAST_* events (client::SpellEvent in the world's words).
/// The follow events (orig: 0x0072B4A0 fires AUTOFOLLOW_BEGIN, event 0x165, with the leader's name;
/// 0x007272C0 AUTOFOLLOW_END, 0x166, with nothing).
struct FollowEvent {
    bool begin = false;
    std::string name; // the leader's, for AUTOFOLLOW_BEGIN
};

struct CastEvent {
    enum class Kind : std::uint8_t {
        Start,         ///< SMSG_SPELL_START
        Go,            ///< SMSG_SPELL_GO: the client's result 0xBB
        Ended,         ///< refused or interrupted with `result` (SMSG_CAST_FAILED, SMSG_SPELL_FAILURE)
        ChannelStart,  ///< MSG_CHANNEL_START
        ChannelUpdate, ///< MSG_CHANNEL_UPDATE with time left
        ChannelStop,   ///< MSG_CHANNEL_UPDATE with 0
        Delayed,       ///< SMSG_SPELL_DELAYED
    };
    Kind kind = Kind::Start;
    std::uint64_t caster = 0;
    std::uint32_t spellId = 0;
    std::uint8_t castId = 0;    ///< the cast's counter (CGUnit_C+0xA5C)
    std::uint8_t result = 0;    ///< Ended: the SpellCastResult
    bool endedCast = false;     ///< Go/Ended: it ended the unit's cast in progress (then UNIT_SPELLCAST_STOP)
    std::uint32_t castTime = 0; ///< Start: ms (0: an instant, which fires no START)
};

/// What UnitAura asks for (orig: the arguments 0x00608390 parses into +8 index, +0xC name, +0x10 rank, +0x14 the
/// filter byte): the `index`th aura the filter lets through (from 0), or the first with `name` (and `rank`, when
/// given).
struct AuraQuery {
    // NOLINTBEGIN(readability-identifier-naming) the filter words' bits, as the client's byte has them
    static constexpr std::uint8_t Helpful = 0x01, Harmful = 0x02, Player = 0x04, Raid = 0x08;
    static constexpr std::uint8_t Cancelable = 0x10, NotCancelable = 0x20;
    // NOLINTEND(readability-identifier-naming)
    int index = -1; ///< below 0: by name
    std::optional<std::string_view> name, rank;
    std::uint8_t filter = Helpful;
};

/// An aura as UnitAura answers it (orig: 0x006147C0).
struct AuraView {
    std::uint32_t spellId = 0;
    std::uint8_t slot = 0;   ///< the aura's slot, for the cancel request (orig: CGUnit_C's +0xC50 array index)
    bool cancelable = false; ///< slot flag 0x10 (orig: the flags byte at +0xC)
    std::string name, rank;
    std::string icon; ///< empty without one
    std::uint32_t count = 0;
    /// "Magic", "Curse", "Disease", "Poison"; nothing for a spell without a dispel type an immunity can cover -
    /// and the empty string for Enrage, which is such a type without a name.
    std::optional<std::string> debuffType;
    double duration = 0.0, expiration = 0.0; ///< seconds, GetTime seconds; 0, 0 for an aura without a duration
    std::uint64_t caster = 0;
    bool stealable = false, consolidate = false;
};

/// A slot of the client's channel table (orig: 0x00BCF094, 0xA8 each; client::Session::ChatChannel).
struct ChatChannelView {
    int number = 0;           ///< 1..10
    std::string name;         ///< "General - Elwynn Forest"
    std::uint32_t zoneId = 0; ///< ChatChannels.dbc's id, 0 for a custom channel
    std::uint32_t instance = 0;
    bool active = false; ///< joined (not only asked for)
};

/// A line of chat as the chat events read it (T-0329; client::Session::ChatLine in the world's words). `type` is
/// the packet's net::ChatType.
struct ChatLineView {
    enum class Origin : std::uint8_t {
        Chat,          ///< SMSG_MESSAGECHAT and friends: CHAT_MSG_<type>
        Motd,          ///< a line of the message of the day: CHAT_MSG_SYSTEM with "MOTD" for the flags
        Notification,  ///< SMSG_NOTIFICATION: UI_ERROR_MESSAGE
        ChatError,     ///< a refused chat: the game error `notice` (a GlobalStrings key) with `noticeArg`
        ChannelNotice, ///< our channel's notice: CHAT_MSG_CHANNEL_NOTICE with the word `notice`
        Formatted,     ///< a line of `type` whose text is GlobalStrings `notice` filled with `noticeArgs`
                       ///< (orig: Chat_AddLine with a text from FUN_00819d40; docs/protocol/logs.md)
    };
    Origin origin = Origin::Chat;
    std::uint8_t type = 0;
    std::uint32_t language = 0;
    std::uint64_t sender = 0, receiver = 0;
    std::string senderName, receiverName, channelName, text;
    std::uint8_t chatTag = 0;
    std::uint32_t achievementId = 0;
    std::string notice, noticeArg;
    std::vector<std::string> noticeArgs; ///< ChatError: the arguments in order (%s, %d) when more than noticeArg
    bool errorInChat = true;             ///< ChatError: a SYSTEM line (the error table's kind 0), else UI_ERROR_MESSAGE
    bool infoMessage = false; ///< ChatError, not in chat: UI_INFO_MESSAGE (kind 1) instead of UI_ERROR_MESSAGE
    std::optional<ChatChannelView> channel; ///< ChannelNotice: our slot as the notice found it
};

/// A game error of the error table 0x00AC8AF0's kind 2 (orig: GameError_Show 0x005216F0 -> UI_ERROR_MESSAGE): the
/// GlobalStrings text `key`, or with `key` empty `text` as it is (a text the caller has filled in already).
[[nodiscard]] inline ChatLineView uiErrorLine(std::string key, std::string text = {}) {
    ChatLineView line;
    line.origin = ChatLineView::Origin::ChatError;
    line.notice = std::move(key);
    line.text = std::move(text);
    line.noticeArgs.emplace_back();
    line.errorInChat = false;
    return line;
}

/// The non-chat effects of an item received (orig: GameUI_ItemPushResult 0x00523900): ITEM_PUSH's bag
/// number and icon, the tutorial indices it asks to flag, and the display id whose item sound the client
/// plays (0x004D0090) even when showInChat is off. openwow has no audio backend, so the sound is only
/// recorded here; the rest is what GameUi fires once the item's cache record is in.
struct ItemPushEffects {
    net::ItemPushResult push;            ///< the packet, for the quest objective path (0x006E2E90 case 0x166)
    bool self = false;                   ///< the pushed-to player is ours (the client's self branch)
    std::int32_t bag = 0;                ///< ITEM_PUSH arg 1: bag + 1; backpack 0, keyring -2
    std::string icon;                    ///< ITEM_PUSH arg 2: "<icon directory>\\<ItemDisplayInfo icon>"
    std::uint32_t soundDisplayId = 0;    ///< ItemDisplayInfo id for the sound, not played
    std::vector<std::uint8_t> tutorials; ///< 0x00530840 indices, in the order the client calls them
};

/// A macro as the action functions see it (orig: the macro record 0x006F6020: +0x20 name, +0x60 icon) and its place in
/// the client's list (0x00BEAE20, built by 0x00566240): the account's macros at 0..35 and the character's at 36..71,
/// each set sorted by name, ignoring case (0x00564A80).
struct MacroView {
    std::string name;
    std::string icon; ///< a texture name in Interface\Icons ("INV_Misc_QuestionMark": the macro's spell or item's)
    std::size_t index = 0;
    std::string body; ///< its lines, joined with '\n' (orig: record +0x160)
};

/// What saving an equipment set did (client::Session::EquipmentSetSave): sent, kept back (the set waits for the
/// server's SMSG_EQUIPMENT_SET_SAVED: the client sends and fires nothing), or refused (no room for a new one).
enum class EquipmentSetSave : std::uint8_t { Sent, Held, Refused };
/// An SMSG_EQUIPMENT_SET_USE_RESULT: the result (0 success, 4 the bags are full) and the set's name, if it is still
/// kept.
struct EquipmentSwapResult {
    std::uint8_t result = 0;
    std::optional<std::string> name;
};

/// A companion list's news (docs/re/companions.md), in the client's order. Announce is the chat line a learned
/// companion gets once its creature's name is known (orig: 0x00542030 / 0x0053EBC0: GameError_Show 0x3E,
/// ERR_LEARN_COMPANION_S with `learnedName`), followed by the sort's UPDATE and COMPANION_LEARNED; UNLEARNED after one
/// was removed (0x0053FAD0); COMPANION_UPDATE after the lists were sorted (0x0053CEC0, no type), when a MOUNTED aura
/// came or went on the player (type Mount) and when the player's critter changed (type Critter; 0x0053B440).
struct CompanionEvent {
    enum class Kind : std::uint8_t { Announce, Learned, Unlearned, Update };
    Kind kind = Kind::Update;
    std::optional<CompanionType> type;
    std::string learnedName;
};

/// A spell's numbers for the player as its tooltip shows them (T-0333; orig: the tooltip builder 0x006238A0 asks
/// Spell_C_GetPowerCost 0x008012F0, Spell_C_GetRange 0x007FF480, Spell_C_GetCastTime 0x007FF180 and the recovery
/// with the player's modifiers): cost in display units (rage and runic power already divided by ten).
struct SpellNumbers {
    std::int32_t powerType = 0;
    std::int32_t cost = 0, costPerSecond = 0; ///< both divided by powerDivisor (0x007FDE00), as shown
    float minRange = 0.0f, maxRange = 0.0f;   ///< the hostile ranges
    std::int32_t castMs = 0, cooldownMs = 0;
    /// What GetSpellInfo (orig: 0x00540A30) shows instead: the cast time as Spell_C_GetCastTime gives it with
    /// allowNegative (0x007FF180; Auto Shot's is far below 0), and the range of the spell's own kind (0x007FE1B0
    /// picks the friendly or hostile half), 0 and 0 for a melee range (SpellRange flag 1).
    std::int32_t infoCastMs = 0;
    float infoMinRange = 0.0f, infoMaxRange = 0.0f;
};

/// What a power type's values are divided by for showing (orig: 0x007FDE00 over the table 0x00AF5220): rage and runic
/// power are kept in tenths, happiness in thousandths; 1 for a negative type (health) or one past the table.
[[nodiscard]] inline std::uint32_t powerDivisor(int type) {
    constexpr std::array<std::uint32_t, 7> kDivisor{1, 10, 1, 1, 1000, 1, 10};
    return type >= 0 && static_cast<std::size_t>(type) < kDivisor.size() ? kDivisor[static_cast<std::size_t>(type)] : 1;
}

/// The four strings Script_GetZoneText, GetRealZoneText, GetSubZoneText and GetMinimapZoneText answer
/// (orig: the globals 0x00BD0788, 0x00BD0780, 0x00BD0784 and 0x00BD077C). Empty before the ids are known.
struct ZoneTexts {
    std::string_view zone;
    std::string_view real;
    std::string_view sub;
    std::string_view minimap;
};
/// Names for a zone/area id pair (orig: FUN_0078F020 @ 0x0078f020, which reads row[0xB]). `areaId` is the area
/// under the player now (T-0542): its name is sub/minimap and its parent's name is zone/real, with `zoneId` only
/// a fallback for an unknown area. Indoors, `wmoKey` (MOGP group id, nameSet of the WMO under the player) selects
/// a WMOAreaTable row: its own name overrides sub/minimap and its AreaTable id names the zone. The views point
/// into the DBC block and stay valid for its lifetime.
[[nodiscard]] ZoneTexts resolveZoneTexts(const db::Database& db, std::uint32_t zoneId, std::uint32_t areaId,
                                         std::optional<std::pair<std::uint32_t, std::uint32_t>> wmoKey = std::nullopt);

class GameWorld {
public:
    GameWorld() = default;
    virtual ~GameWorld() = default;
    GameWorld(const GameWorld&) = delete;
    GameWorld& operator=(const GameWorld&) = delete;
    GameWorld(GameWorld&&) = delete;
    GameWorld& operator=(GameWorld&&) = delete;

    [[nodiscard]] virtual const object::ObjectManager& objects() const = 0;
    /// The active player's GUID; 0 before its object exists.
    [[nodiscard]] virtual std::uint64_t player() const = 0;
    /// The player's target (g_targetGuid 0x00BD07B0), focus (0x00BD07D0) and the unit under the mouse
    /// (0x00BD07A0); 0 for none.
    [[nodiscard]] virtual std::uint64_t target() const = 0;
    [[nodiscard]] virtual std::uint64_t focus() const = 0;
    [[nodiscard]] virtual std::uint64_t mouseover() const = 0;
    /// The minimap's four zone strings; empty until the zone/area ids and their DBCs are known.
    [[nodiscard]] virtual ZoneTexts zoneTexts() const { return {}; }
    /// The server's hour and minute (SMSG_LOGIN_SETTIMESPEED); null before that packet arrives.
    [[nodiscard]] virtual std::optional<std::pair<int, int>> gameTime() const { return std::nullopt; }

    // --- minimap tracking (T-0531; docs/re/minimap.md "Tracking") -----------------------------------------
    struct TrackingInfoView {
        std::string name;
        std::string texture; ///< "Interface\\Minimap\\Tracking\\<name>"
        bool active = false;
        std::string category; ///< "spell" or "other"
    };
    struct TrackingSelection {
        std::uint8_t type = 0;   ///< 0 none, 1 npc flag, 2 game object type, 3 trivial quests
        std::uint32_t value = 0; ///< npc flag or game object type; 0 for type 3
    };
    /// GetNumTrackingTypes (orig: 0x0057F170): visible static types plus known tracking spells.
    [[nodiscard]] virtual int numTrackingTypes() const { return 0; }
    /// GetTrackingInfo(1-based index) (orig: 0x0057F1B0): name, texture, active, category.
    [[nodiscard]] virtual std::optional<TrackingInfoView> trackingInfo(int /*index*/) const { return std::nullopt; }
    /// SetTracking(1-based index, 0/nil clears) (orig: 0x0057F380).
    virtual void setTracking(int /*index*/) {}
    /// GetTrackingTexture (orig: 0x0057F4F0).
    [[nodiscard]] virtual std::string trackingTexture() const { return R"(Interface\Minimap\Tracking\None)"; }
    /// The active static tracking selection (orig: DAT_00BEBA64 record); empty when none.
    [[nodiscard]] virtual std::optional<TrackingSelection> trackingSelection() const { return std::nullopt; }
    /// Rebuilds the known-spells tracking list when the known spells changed, once a frame before any query
    /// (T-0571, as syncAuraLists).
    virtual void syncTracking() {}
    /// MINIMAP_UPDATE_TRACKING (event 0xAA) since the last call, clearing it.
    [[nodiscard]] virtual bool takeTrackingUpdate() { return false; }
    /// The unit's name as UnitName answers it (the name caches; asking the server the first time); empty
    /// while the answer is out.
    [[nodiscard]] virtual std::string_view name(const object::Object& unit) const = 0;
    /// The pet name cache's answer for UnitName("pet") (0x0067EA30); empty while it is not known.
    [[nodiscard]] virtual std::string_view petName() const { return {}; }
    /// How `unit` reacts to `other`, 0 (hated) to 7 (exalted); Lua's UnitReaction adds one
    /// (orig: CGUnit_C::UnitReaction 0x007251C0).
    [[nodiscard]] virtual int reaction(const object::Object& unit, const object::Object& other) const = 0;
    /// Whether `unit` may attack `other` (orig: CGUnit_C::CanAttack 0x00729740).
    [[nodiscard]] virtual bool canAttack(const object::Object& unit, const object::Object& other) const = 0;
    /// A creature's cache record (orig: CGUnit_C+0x964; its rank at +0x18, its type flags at +0xC): null for
    /// a player, or while the server has not answered the query yet.
    [[nodiscard]] virtual const net::CreatureName* creature(const object::Object& unit) const = 0;
    /// A guild's cache record (orig: the guild cache 0x0067D930 that 0x006DB6A0 reads for a player's
    /// PLAYER_GUILDID); the first call asks the server. Null for 0, or until the server answered.
    [[nodiscard]] virtual const net::GuildInfo* guild(std::uint32_t /*id*/) const { return nullptr; }

    // --- predicted power (T-0587, docs/re/power-prediction.md) ------------------------------------------
    /// UnitPower reads predicted power for player/pet when the predictedPower CVar is on (orig 0x0071C2E0).
    [[nodiscard]] virtual std::optional<std::int32_t> predictedPower(std::uint64_t /*unit*/, int /*type*/) const {
        return std::nullopt;
    }
    [[nodiscard]] virtual bool predictedPowerEnabled() const { return false; }
    /// FactionTemplate.dbc's faction group of template `id` (the record's +0xC); nullopt without such a row.
    [[nodiscard]] virtual std::optional<std::uint32_t> factionGroup(std::uint32_t /*id*/) const { return std::nullopt; }

    // --- reputation (T-0466): the visible faction list and what its Lua functions send ---------------------
    /// Rebuild the reputation cache from the session once, before this frame's events (T-0498). A standing
    /// packet updates UPDATE_FACTION through the rebuild, so the flag must be observed after this call.
    virtual void syncReputation() {}
    /// GetNumFactions (0x005CFF20): the number of visible rows.
    [[nodiscard]] virtual int numFactions() const { return 0; }
    /// GetFactionInfo(index) / GetFactionInfoByID(id) (0x005D1150, 0x005D11E0).
    [[nodiscard]] virtual std::optional<FactionInfo> factionInfo(int /*index*/) const { return std::nullopt; }
    [[nodiscard]] virtual std::optional<FactionInfo> factionInfoById(std::uint32_t /*id*/) const {
        return std::nullopt;
    }
    /// GetWatchedFactionInfo (0x005D1240): the player's watched reputation, if one is set.
    [[nodiscard]] virtual std::optional<WatchedFactionInfo> watchedFactionInfo() const { return std::nullopt; }
    /// IsFactionInactive(index) (0x005D0740) and GetSelectedFaction (0x005D0820), both one-based.
    [[nodiscard]] virtual bool factionInactive(int /*index*/) const { return false; }
    [[nodiscard]] virtual int selectedFaction() const { return 0; }
    /// QuestFrame_SetReputationRows (0x0058D050) over a quest's reward reputations (T-0481): none without
    /// Faction.dbc and the player's standings.
    [[nodiscard]] virtual ReputationRewardRows reputationRewardRows(std::span<const QuestRewardReputation> /*rewards*/,
                                                                    std::uint32_t /*mask*/) const {
        return {};
    }
    /// The visible index's actions. All take the client's one-based visible index, except SetSelectedFaction,
    /// which takes the selected index directly (0x005D07B0), and the header collapse-all functions.
    virtual void selectFaction(int /*index*/) {}
    virtual void setWatchedFactionIndex(int /*index*/) {}
    virtual void toggleFactionAtWar(int /*index*/) {}
    virtual void setFactionInactive(int /*index*/, bool /*inactive*/) {}
    virtual void collapseFactionHeader(int /*index*/) {}
    virtual void expandFactionHeader(int /*index*/) {}
    virtual void collapseAllFactionHeaders() {}
    virtual void expandAllFactionHeaders() {}
    /// UPDATE_FACTION (event 0x16A) since the last call, fired once per rebuild or standing packet.
    [[nodiscard]] virtual bool takeFactionUpdate() { return false; }
    /// Standing packets since the last call, with the Faction.dbc ids needed for their chat lines
    /// (NetClient_HandleSetFactionStanding 0x005D20A0).
    [[nodiscard]] virtual std::vector<FactionStandingEventView> takeFactionStandingEvents() { return {}; }

    // --- loot (T-0331): the server's window, the item cache, and what LootSlot/CloseLoot send ---------------
    /// The open loot window by the server's table slot (client::Session::lootWindow); nullopt for none.
    struct Loot {
        std::uint64_t guid = 0;
        std::uint8_t type = 0;
        std::uint32_t money = 0; ///< copper; 0 once taken or cleared
        std::array<std::optional<net::LootItem>, net::kMaxLootSlots> slots{};
    };
    [[nodiscard]] virtual std::optional<Loot> loot() const { return std::nullopt; }
    /// The auto-loot flag the right-click set (player +0x18E8: autoLootDefault XOR AUTOLOOTTOGGLE, 0x00513700).
    [[nodiscard]] virtual bool autoLoot() const { return false; }
    /// An item's cache record; the first call asks the server. Null until it answered.
    [[nodiscard]] virtual const net::ItemStats* item(std::uint32_t /*entry*/) const { return nullptr; }
    /// The item cache's record without asking the server for a missing one (GetItemInfo).
    [[nodiscard]] virtual const net::ItemStats* cachedItem(std::uint32_t /*entry*/) const { return nullptr; }
    /// ItemClass.dbc / ItemSubClass.dbc's localized names (0x00517740, the [equipped]/[worn] conditions).
    [[nodiscard]] virtual std::string_view itemClassName(std::uint32_t /*itemClass*/) const { return {}; }
    [[nodiscard]] virtual std::string_view itemSubClassName(std::uint32_t /*itemClass*/,
                                                            std::uint32_t /*subClass*/) const {
        return {};
    }
    /// ItemDisplayInfo's inventory icon for `displayId` ("INV_Misc_Pelt_Wolf_01"); empty for none.
    [[nodiscard]] virtual std::string itemIcon(std::uint32_t /*displayId*/) const { return {}; }
    /// The localised random-property or random-suffix text an item's name carries (0x00706D70): empty when the
    /// DBC row is missing. The Lua side joins it to the cached name with ITEM_SUFFIX_TEMPLATE.
    [[nodiscard]] virtual std::string_view itemRandomSuffix(std::uint32_t /*propertyId*/,
                                                            std::uint32_t /*suffixId*/) const {
        return {};
    }
    /// CMSG_LOOT_MONEY / CMSG_AUTOSTORE_LOOT_ITEM (the server's table slot) / CMSG_LOOT_RELEASE.
    virtual bool lootMoney() { return false; }
    virtual bool lootItem(std::uint8_t /*slot*/) { return false; }
    virtual void closeLoot() {}

    // --- group loot (T-0338; docs/protocol/loot.md "Group loot") ---------------------------------------------
    /// A pending roll as GetLootRollItemInfo and friends read it (client::PendingLootRoll).
    struct LootRollView {
        std::uint32_t itemId = 0, randomPropertyId = 0, randomSuffix = 0, count = 0;
        std::uint8_t voteMask = 0; ///< bit 1 << type: 2 need, 4 greed, 8 disenchant
        std::int32_t msLeft = 0;   ///< the expiry less the client's clock now; negative once past
    };
    /// The roll with that id (orig: 0x006FB150); nullopt for none.
    [[nodiscard]] virtual std::optional<LootRollView> lootRoll(std::int32_t /*id*/) const { return std::nullopt; }
    /// RollOnLoot / ConfirmLootRoll (orig: 0x006FBC70): what the client did with the answer.
    enum class RollAnswer : std::uint8_t { None, Sent, ConfirmBind, ConfirmDisenchant };
    virtual RollAnswer rollOnLoot(std::int32_t /*id*/, std::int32_t /*type*/, bool /*confirmed*/) {
        return RollAnswer::None;
    }
    /// The master looter's candidate `index` (0-based, 40 entries; orig 0x006FA770): 0 for none.
    [[nodiscard]] virtual std::uint64_t masterLootCandidate(std::size_t /*index*/) const { return 0; }
    /// Its name from the name cache, asking the server the first time; empty until known (UPDATE_MASTER_LOOT_LIST
    /// follows when it arrives).
    virtual std::string_view masterLootCandidateName(std::size_t /*index*/) { return {}; }
    /// CMSG_LOOT_MASTER_GIVE for the server's table slot (orig: 0x005893A0); whether it went out.
    virtual bool giveMasterLoot(std::uint8_t /*slot*/, std::uint64_t /*target*/) { return false; }
    /// START_LOOT_ROLL (rollID, rollTime) or CANCEL_LOOT_ROLL (rollID) since the last call, in order.
    struct LootRollEventView {
        bool start = false;
        std::int32_t id = 0;
        std::uint32_t countdownMs = 0;
    };
    [[nodiscard]] virtual std::vector<LootRollEventView> takeLootRollEvents() { return {}; }
    /// The rolls' chat lines whose item and player are cached since the last call (log_lines.hpp lootRollLines).
    [[nodiscard]] virtual std::vector<LootRollNoticeView> takeLootRollNotices() { return {}; }
    /// Whether a master loot candidate's name arrived since the last call (UPDATE_MASTER_LOOT_LIST).
    [[nodiscard]] virtual bool takeMasterLootListUpdated() { return false; }
    /// CMSG_GROUP_INVITE (orig: 0x006D4300) / CMSG_GROUP_ACCEPT (0x006D4450) with InviteUnit's / AcceptGroup's flags.
    virtual void inviteToGroup(std::string_view /*name*/, std::uint32_t /*flags*/) {}
    virtual void acceptGroup(std::uint32_t /*flags*/) {}
    /// The party table (SMSG_GROUP_LIST) and its settings, as the Lua API reads them.
    [[nodiscard]] virtual std::span<const net::PartyMember> partyMembers() const { return {}; }
    /// Party_IsSelfOrMember (0x0052D310), including our own guid when a group exists. The name colours
    /// (0x00521BF0) and the spell click's FLAGS_2 0x1000 ask this; default: no group state.
    [[nodiscard]] virtual bool isGroupMember(std::uint64_t /*guid*/) const { return false; }
    /// FriendList_FindFriendByNameGuid (0x006B3510, via 0x00521BF0): the friend-list cyan name colour.
    /// openwow keeps no contact list; a world with one can answer here.
    [[nodiscard]] virtual bool isFriend(std::uint64_t /*guid*/) const { return false; }
    [[nodiscard]] virtual std::uint64_t partyLeader() const { return 0; }
    [[nodiscard]] virtual std::uint8_t partyLootMethod() const { return 3; }
    [[nodiscard]] virtual std::uint64_t partyLootMaster() const { return 0; }
    [[nodiscard]] virtual std::uint8_t partyLootThreshold() const { return 2; }
    /// SMSG_GROUP_LIST's raid flag (0x005EEED0's group condition; Session's groupListWasRaid).
    [[nodiscard]] virtual bool partyIsRaid() const { return false; }
    [[nodiscard]] virtual std::vector<net::GroupEvent> takeGroupEvents() { return {}; }
    [[nodiscard]] virtual std::vector<std::uint64_t> takeGroupTargetClears() { return {}; }
    /// SMSG_LOOT_LIST's looters of a unit (unit +0xC40, +0xC48); nullopt when none arrived for it.
    struct LootListView {
        std::uint64_t masterLooter = 0;
        std::uint64_t looter = 0;
    };
    [[nodiscard]] virtual std::optional<LootListView> lootList(std::uint64_t /*unit*/) const { return std::nullopt; }

    // --- logout / quit (T-0476; docs/protocol/logout.md) -------------------------------------------------------
    // What the UI hears of a logout (client::Session::LogoutEvent): PLAYER_CAMPING, PLAYER_QUITING,
    // ERR_LOGOUT_FAILED, LOGOUT_CANCEL.
    enum class LogoutEvent : std::uint8_t { Camping, Quitting, Failed, Cancelled };
    [[nodiscard]] virtual std::vector<LogoutEvent> takeLogoutEvents() { return {}; }
    virtual void requestLogout(bool /*quit*/) {} // Logout(), Quit()

    /// GM tickets and responses (help_api.cpp; docs/re/help.md): what the server's answers make the UI do, oldest
    /// first; the two ids the client keeps (0x00C1E8D0 the open ticket, 0x00C1E8D4 a response waiting); the requests.
    struct GmEvent {
        enum class Kind : std::uint8_t { Error, UpdateTicket, UpdateGmStatus, SurveyDisplay, ResponseReceived };
        Kind kind = Kind::UpdateTicket;
        std::string error;                       ///< Error: the GlobalStrings key of a UI error
        std::optional<net::GmTicketInfo> ticket; ///< UpdateTicket's arguments; none fires it without any
        std::uint32_t status = 0;                ///< UpdateGmStatus
        std::string text, response;              ///< ResponseReceived
    };
    [[nodiscard]] virtual std::vector<GmEvent> takeGmEvents() { return {}; }
    [[nodiscard]] virtual std::uint32_t gmTicketId() const { return 0; }
    [[nodiscard]] virtual std::uint32_t gmResponseId() const { return 0; }
    virtual void requestGmTicket() {}
    virtual void createGmTicket(std::string_view /*text*/, bool /*needResponse*/, bool /*needMoreHelp*/,
                                std::span<const net::TicketChatLine> /*lines*/) {}
    virtual void updateGmTicketText(std::string_view /*text*/) {}
    virtual void deleteGmTicket() {}
    virtual void resolveGmResponse() {}
    virtual void requestGmStatus() {}
    virtual void reportGmLag(std::int32_t /*type*/) {}
    /// Stuck()'s spell (g_stuckSpell 0x00BE7D8C): the known spell whose first effect is STUCK; 0 for none.
    [[nodiscard]] virtual std::uint32_t stuckSpell() const { return 0; }
    /// Achievements (achievement_state.hpp; docs/re/achievements.md): the session's achievement packets since the last
    /// call, in arrival order; SetAchievementComparisonUnit's CMSG_QUERY_INSPECT_ACHIEVEMENTS (0x005B1AB0).
    [[nodiscard]] virtual std::vector<net::AchievementPacket> takeAchievementPackets() { return {}; }
    virtual void queryInspectAchievements(std::uint64_t /*guid*/) {}
    virtual void forceLogout() {}  // ForceLogout()
    virtual void cancelLogout() {} // CancelLogout()
    virtual void forceQuit() {}    // ForceQuit(): the client closes now
    [[nodiscard]] virtual bool quitAsked() const { return false; }

    // --- gossip (T-0334): the menus the server sent, the npccache, and what the gossip functions send ----------
    /// The gossip packets since the last call (client::Session::takeGossip): a menu, or nullopt for
    /// SMSG_GOSSIP_COMPLETE.
    [[nodiscard]] virtual std::vector<std::optional<net::GossipMessage>> takeGossip() { return {}; }
    /// The npccache (client::Session::npcText): the first call asks the server for `id` on behalf of `npc`.
    struct NpcTextLookup {
        bool answered = false;              ///< the server answered (or there is nothing to ask)
        const net::NpcText* text = nullptr; ///< null when answered: the server has no such text
    };
    [[nodiscard]] virtual NpcTextLookup npcText(std::uint32_t /*id*/, std::uint64_t /*npc*/) {
        return {.answered = true};
    }
    virtual void selectGossipOption(std::uint64_t /*npc*/, std::uint32_t /*menuId*/, std::uint32_t /*optionId*/,
                                    const std::optional<std::string>& /*code*/) {}
    virtual void questGiverQueryQuest(std::uint64_t /*npc*/, std::uint32_t /*quest*/) {}
    virtual void questGiverCompleteQuest(std::uint64_t /*npc*/, std::uint32_t /*quest*/) {}
    /// CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY (0x006D50C0): the quest log's failed timers ask the givers again.
    virtual void questGiverStatusMultipleQuery() {}
    /// The "npc" unit token (g_npcGuid 0x00BD07A8): the NPC whose window is open, which the window sets
    /// (0x0051FCE0) and clears (0x00512E60); 0 for none. Only the gossip sets it yet.
    [[nodiscard]] virtual std::uint64_t npcUnit() const { return 0; }
    virtual void setNpcUnit(std::uint64_t /*guid*/) {}
    /// The "questnpc" unit token: the quest dialog's giver (0x00C0D648), set by ui::QuestFrame; 0 for none.
    [[nodiscard]] virtual std::uint64_t questNpcUnit() const { return 0; }
    virtual void setQuestNpcUnit(std::uint64_t /*guid*/) {}
    /// Whether the conversation with `npc` holds (orig: 0x0051FDE0, each frame): the object exists and, for a
    /// creature, we may still talk to it (CGUnit_C_CanInteractAsNpc) and it is within its combat reach + 4
    /// yards. The default answers whether the object exists.
    [[nodiscard]] virtual bool npcInteractionHolds(std::uint64_t npc) const { return objects().find(npc) != nullptr; }

    // --- quests (T-0335; docs/re/quests.md): the dialog's packets, the questcache and what the quest functions send
    [[nodiscard]] virtual std::vector<net::QuestGiverPacket> takeQuestGiver() { return {}; }
    [[nodiscard]] virtual std::vector<net::QuestUpdate> takeQuestUpdates() { return {}; }
    /// The questcache (client::Session::quest): the first call asks the server for `id`.
    struct QuestLookup {
        bool answered = false;                    ///< the server answered (or there is nothing to ask)
        const net::QuestRecord* record = nullptr; ///< null when answered: no such quest
    };
    [[nodiscard]] virtual QuestLookup quest(std::uint32_t /*id*/) { return {.answered = true}; }
    virtual void questGiverAcceptQuest(std::uint64_t /*guid*/, std::uint32_t /*quest*/, std::uint32_t /*autoAccept*/) {}
    virtual void questGiverRequestReward(std::uint64_t /*npc*/, std::uint32_t /*quest*/) {}
    virtual void questGiverChooseReward(std::uint64_t /*npc*/, std::uint32_t /*quest*/, std::uint32_t /*choice*/) {}
    virtual void questLogRemoveQuest(std::uint8_t /*slot*/) {}
    virtual void questGiverHello(std::uint64_t /*npc*/) {}
    virtual void gossipHello(std::uint64_t /*npc*/) {}
    /// The vendor packets since the last call (client::Session::takeMerchant) and the vendor's requests: the goods
    /// (CMSG_LIST_INVENTORY), buying a row's item, selling (count 0: the stack), buying back (inventory slot
    /// 74..85) and repairing (item 0: everything).
    [[nodiscard]] virtual std::vector<net::MerchantPacket> takeMerchant() { return {}; }
    virtual void listInventory(std::uint64_t /*vendor*/) {}
    virtual void buyItem(std::uint64_t /*vendor*/, std::uint32_t /*item*/, std::uint32_t /*slot*/,
                         std::uint32_t /*count*/) {}
    virtual void sellItem(std::uint64_t /*vendor*/, std::uint64_t /*item*/, std::uint32_t /*count*/) {}
    virtual void buybackItem(std::uint64_t /*vendor*/, std::uint32_t /*slot*/) {}
    virtual void repairItem(std::uint64_t /*vendor*/, std::uint64_t /*item*/, bool /*guildBank*/) {}
    /// The trainer packets since the last call (client::Session::takeTrainer); asking a trainer for its list
    /// (CMSG_TRAINER_LIST: the one asked and how many asks so far, client::Session::trainerAsked); learning a
    /// service (CMSG_TRAINER_BUY_SPELL).
    [[nodiscard]] virtual std::vector<net::TrainerPacket> takeTrainer() { return {}; }
    virtual void trainerList(std::uint64_t /*trainer*/) {}
    [[nodiscard]] virtual std::uint64_t trainerAsked() const { return 0; }
    [[nodiscard]] virtual std::uint32_t trainerAsks() const { return 0; }
    virtual void trainerBuySpell(std::uint64_t /*trainer*/, std::uint32_t /*spell*/) {}
    /// Whether the player knows `spell` (Player_KnowsSpell 0x007260E0) or, with `orHigherRank`, a rank above it
    /// (Player_KnowsHigherRank 0x00726160).
    [[nodiscard]] virtual bool knowsSpell(std::uint32_t /*spell*/, bool /*orHigherRank*/) const { return false; }
    /// The skill line SkillLineAbility.dbc gives `spell` for the player's race and class (0x0071A700); 0 for none.
    [[nodiscard]] virtual std::uint32_t spellSkillLine(std::uint32_t /*spell*/) const { return 0; }
    /// A profession spell's trade link, GetSpellLink's second value (orig: 0x005DB060): "|cffffd000|Htrade:spell:
    /// rank:max:GUID:bits|h[name]|h|r", the bits saying which of the profession's recipes the player knows. Empty
    /// for a spell that has none.
    [[nodiscard]] virtual std::string tradeLink(std::uint32_t /*spell*/) const { return {}; }
    /// How many of item `entry` the player carries (orig: 0x00754D00; the client's flag 8 also counts the bank).
    [[nodiscard]] virtual std::uint32_t itemCount(std::uint32_t /*entry*/) const { return 0; }
    /// A creature's or a game object's name by its entry from the caches (asking the first time); empty until known.
    [[nodiscard]] virtual std::string_view creatureName(std::uint32_t /*entry*/) const { return {}; }
    [[nodiscard]] virtual std::string_view gameObjectName(std::uint32_t /*entry*/) const { return {}; }
    /// A line for the chat events the client makes itself (a game error: GameError_Show 0x005216F0); it comes back
    /// out of takeChatLines.
    virtual void postChatLine(const ChatLineView& /*line*/) {}
    /// The non-chat effects of the item pushes since the last call, in packet order. A call takes them and resolves
    /// their chat lines, which come out of takeChatLines.
    [[nodiscard]] virtual std::vector<ItemPushEffects> takeItemPushEffects() { return {}; }
    /// Whether a resolved self push coalesced the original's second BAG_UPDATE round (T-0519); a call takes it.
    [[nodiscard]] virtual bool takeItemPushBagRefresh() { return false; }
    /// orig: 0x00530840. Flags one tutorial: true when TUTORIAL_TRIGGER(index + 1) should be fired,
    /// false when it was already set or CMSG_TUTORIAL went out instead (showTutorials off). The caller
    /// must call confirmTutorial after the event: the client sets the bit only then.
    virtual bool triggerTutorial(std::uint8_t /*index*/, bool /*showTutorials*/) { return false; }
    virtual void confirmTutorial(std::uint8_t /*index*/) {}
    /// Whether a tutorial bit is already set (0x005222B0, used by the tutorial 0x17 condition).
    [[nodiscard]] virtual bool tutorialSet(std::uint8_t /*index*/) const { return false; }
    /// The server's time of day as the quest timers count it (the client's time(), seconds).
    [[nodiscard]] virtual std::int64_t unixTime() const { return 0; }

    // --- items (T-0332): what PickupContainerItem and friends send (Session::swapInvItem, swapItem, autoEquipItem)
    virtual void swapInvItem(std::uint8_t /*dstSlot*/, std::uint8_t /*srcSlot*/) {}
    virtual void swapItem(std::uint8_t /*dstBag*/, std::uint8_t /*dstSlot*/, std::uint8_t /*srcBag*/,
                          std::uint8_t /*srcSlot*/) {}
    virtual void autoEquipItem(std::uint8_t /*bag*/, std::uint8_t /*slot*/) {}
    virtual void autoStoreBagItem(std::uint8_t /*srcBag*/, std::uint8_t /*srcSlot*/, std::uint8_t /*dstBag*/) {}
    /// CMSG_SET_AMMO: the ammunition to shoot with, by item entry (Session::setAmmo).
    virtual void setAmmo(std::uint32_t /*entry*/) {}
    /// The skill frame's packets (T-0617, docs/re/skills.md): CMSG_UNLEARN_SKILL (AbandonSkill, 0x005CE2C0),
    /// CMSG_SKILL_BUY_STEP (BuySkillTier, 0x005CE6F0) and CMSG_SKILL_BUY_RANK (AcceptSkillUps, 0x005CE5D0: the
    /// (skill, points) pairs).
    virtual void unlearnSkill(std::uint32_t /*skill*/) {}
    virtual void buySkillStep(std::uint32_t /*skill*/) {}
    virtual void buySkillRanks(std::span<const std::pair<std::uint32_t, std::uint32_t>> /*ups*/) {}
    /// Uses the item `item` lying at (`bag`, `slot`) (orig: Item_Use 0x00708C20, from UseContainerItem and
    /// UseInventoryItem): opens it, offers its quest, casts its use spell, with the client's refusals.
    virtual void useItem(std::uint64_t /*item*/, std::uint8_t /*bag*/, std::uint8_t /*slot*/) {}
    /// An item's cooldown by entry as the item cooldown functions answer it (orig: 0x008090C0 -> 0x00807980 with
    /// the item's use spell and entry).
    [[nodiscard]] virtual SpellCooldown itemCooldown(std::uint32_t /*entry*/) const { return {}; }
    /// Milliseconds left of item `item`'s enchantment slot `slot` (orig: 0x00707120); 0 when past or unknown.
    [[nodiscard]] virtual std::uint32_t enchantTimeLeft(std::uint64_t /*item*/, std::uint32_t /*slot*/) const {
        return 0;
    }
    /// The subclass mask the player is proficient in for an item class (SMSG_SET_PROFICIENCY; orig: the table
    /// 0x00C9D4F0); 0 for none told.
    [[nodiscard]] virtual std::uint32_t proficiency(std::uint8_t /*itemClass*/) const { return 0; }

    // --- spells and action bars (T-0328; docs/re/action-bar.md "The Lua API") ---------------------------------
    /// What the client's clock (Session::now, ms) is in GetTime's seconds; the cooldowns and casts are kept in it.
    [[nodiscard]] virtual double seconds(std::uint32_t clockMs) const { return clockMs / 1000.0; }
    /// A combat-log entry's timestamp for the client's clock `clockMs` (orig: 0x0074E290: time() when the combat log
    /// starts, 0x007538A0, plus the milliseconds since): Unix seconds.
    [[nodiscard]] virtual double combatLogTime(std::uint32_t clockMs) const { return seconds(clockMs); }
    /// A spell as the spell functions answer it (Spell.dbc and the tables it points at); nullopt for no such spell.
    [[nodiscard]] virtual std::optional<SpellView> spell(std::uint32_t /*id*/) const { return std::nullopt; }
    /// The spells the player knows (SMSG_INITIAL_SPELLS and the learns since), in the spellbook's tabs.
    [[nodiscard]] virtual const SpellBook* spellBook() const { return nullptr; }
    /// The state of spellBook()->forms[index] as of the last update.
    [[nodiscard]] virtual ShapeshiftFormState shapeshiftFormState(std::size_t /*index*/) const { return {}; }
    /// Action slot `slot`'s value (0..143; the server's: id in the low 24 bits, the type in the top byte); 0 empty.
    [[nodiscard]] virtual std::uint32_t action(std::size_t /*slot*/) const { return 0; }
    /// What the action functions read of a slot that holds something: usable, in range, count, cooldown.
    [[nodiscard]] virtual ActionState actionState(std::size_t /*slot*/) const { return {}; }
    /// A spell's cooldown (its own, its category's, the global one) as GetSpellCooldown answers it.
    [[nodiscard]] virtual SpellCooldown spellCooldown(std::uint32_t /*spellId*/) const { return {}; }
    /// Pet action slot `index` (0-based)'s cooldown on the client's pet list, as GetPetActionCooldown answers it.
    /// The default is the client's answer with no pet: 0, 0, 0.
    [[nodiscard]] virtual SpellCooldown petActionCooldown(std::size_t /*index*/) const { return {}; }
    /// GetPetActionInfo(index) (0x005D4EC0); 0-based slot, nullopt for the client's seven nils.
    [[nodiscard]] virtual std::optional<PetActionView> petAction(std::size_t /*index*/) const { return std::nullopt; }
    /// The raw pet-action word at `index` (SMSG_PET_SPELLS): GetActionInfo's 0x10 branch reads its spell id
    /// through FUN_005A80E0 0x005A80E0. No pet means 0 for every index.
    [[nodiscard]] virtual std::uint32_t petActionWord(std::size_t /*index*/) const { return 0; }
    /// GetPetActionsUsable (0x005D53C0) and GetPetActionSlotUsable (0x005D5400).
    [[nodiscard]] virtual bool petActionsUsable() const { return false; }
    [[nodiscard]] virtual bool petActionSlotUsable(std::size_t /*index*/) const { return false; }
    /// PetHasActionBar (0x005D3720): the pet info has a pet and the bar is not hidden by possession.
    [[nodiscard]] virtual bool petHasActionBar() const { return false; }
    /// A counter that moves whenever the player's cooldowns change (client::SpellState::cooldownChanges).
    [[nodiscard]] virtual std::uint32_t cooldownChanges() const { return 0; }
    /// The action page (1..6) and the bonus bar offset (the form's, 0 for none); setActionPage takes 1..6.
    [[nodiscard]] virtual int actionPage() const { return 1; }
    [[nodiscard]] virtual int bonusBarOffset() const { return 0; }
    /// The mover's flags (orig: 0x005EFA40 reads +0xA30's Swimming bit, 0x005EFAA0 reads the mover +0x44's
    /// Flying bit); the host's local mover until the other units' movers are modelled.
    [[nodiscard]] virtual std::uint32_t movementFlags() const { return 0; }
    /// The active talent spec's 0-based index (orig: DAT_00C20FF4 in 0x005EF2E0); -1 before talent data
    /// is loaded, so the condition answers 0 and no "[spec:1]" picks until then.
    [[nodiscard]] virtual int talentSpec() const { return -1; }
    /// The macro with this id (an action of type 0x40 names it), nothing for one we don't have.
    [[nodiscard]] virtual std::optional<MacroView> macro(std::uint32_t /*id*/) const { return std::nullopt; }
    /// The auto-repeat spell we are shooting (Auto Shot, Shoot), 0 for none (orig: 0x00D397D0).
    [[nodiscard]] virtual std::uint32_t autoRepeatSpell() const { return 0; }
    /// The ranged auto attack the auto-ranged-combat switch waits to shoot (orig: 0x00D397CC), 0 for none.
    [[nodiscard]] virtual std::uint32_t autoRangedPending() const { return 0; }
    virtual void setActionPage(int /*page*/) {}
    /// Our equipment sets in the client's order (T-0434; client::Session::equipmentSets, docs/re/equipment-sets.md),
    /// whether a list has come (0x00C1E955) and whether a use waits for its answer (0x00C1E956).
    [[nodiscard]] virtual std::span<const net::EquipmentSetRecord> equipmentSets() const { return {}; }
    [[nodiscard]] virtual bool equipmentSetsReceived() const { return false; }
    [[nodiscard]] virtual bool equipmentSetUsePending() const { return false; }
    /// The equipment manager CVar as the UI last read it (equipmentManager): set slots are usable only with it on.
    virtual void setEquipmentManager(bool /*on*/) {}
    /// Save, rename, delete and use (client::Session's); `items` are the 19 guids taken from our equipment.
    virtual EquipmentSetSave saveEquipmentSet(std::string_view /*name*/, std::string_view /*icon*/,
                                              const std::array<std::uint64_t, net::kEquipmentSetSlots>& /*items*/) {
        return EquipmentSetSave::Refused;
    }
    virtual std::optional<EquipmentSetSave>
    renameEquipmentSet(std::string_view /*oldName*/, std::string_view /*newName*/,
                       const std::array<std::uint64_t, net::kEquipmentSetSlots>& /*items*/) {
        return std::nullopt;
    }
    virtual bool deleteEquipmentSet(std::string_view /*name*/) { return false; }
    virtual void useEquipmentSet(std::uint32_t /*index*/,
                                 const std::array<net::EquipmentSetUseSlot, net::kEquipmentSetSlots>& /*slots*/) {}
    [[nodiscard]] virtual std::vector<EquipmentSwapResult> takeEquipmentSwapResults() { return {}; }
    // --- companions (T-0435; docs/re/companions.md) ----------------------------------------------------------
    /// A companion list (orig: 0x00BE8DF8 count, 0x00BE8DFC spells; 0x10 per type), in the client's order.
    [[nodiscard]] virtual std::span<const std::uint32_t> companions(CompanionType /*type*/) const { return {}; }
    /// Whether a spell is on for the player (orig: Spell_C_IsSpellOn 0x00802CB0): a companion's critter is out, its
    /// mount's MOUNTED aura is on, or a toggled spell's positive aura is.
    [[nodiscard]] virtual bool spellOn(std::uint32_t /*spellId*/) const { return false; }
    /// Turns a spell off (orig: 0x00802F80): dismisses a companion's critter, then sends CMSG_CANCEL_AURA.
    /// `slot` is the aura slot or -1 when no slot was named; `tainted` is the client's Script_taintCurrent (a
    /// form on the forms bar is not turned off from tainted code).
    virtual void turnSpellOff(std::uint32_t /*spellId*/, int /*slot*/, bool /*tainted*/) {}
    /// Cancels the player's active shapeshift-form aura (orig: 0x0053DE60 -> 0x00726CE0), if there is one.
    virtual void cancelShapeshiftForm(bool /*tainted*/) {}
    /// Vehicles (docs/re/vehicles.md). A unit's seat as Script_GetUnitVehicleSeatRecord 0x00613600 answers it:
    /// nullopt when the unit has no seat record. Only our player's seat is known; the kit's other seats are read
    /// from Vehicle.dbc. The ids, flags and skin come from Vehicle.dbc and VehicleSeat.dbc; `seated` and
    /// `controlling` come from the session.
    struct VehicleSeatState {
        static constexpr std::size_t kMaxSeats = 8; ///< Vehicle.dbc's eight seat slots

        std::uint64_t vehicle = 0;      ///< the vehicle's guid (the unit's transport)
        std::uint32_t vehicleId = 0;    ///< Vehicle.dbc id, 0 when not known
        std::uint32_t vehicleFlags = 0; ///< Vehicle.dbc Flags (byte offset 4): 0x400/0x800 aim bar bits
        std::uint32_t seatId = 0;       ///< VehicleSeat.dbc id of our seat, 0 when not known
        std::uint32_t seatFlags = 0;    ///< VehicleSeat.dbc Flags (byte offset 4): 0x800 control, 0x20000000 vehicle UI
        std::uint32_t seatFlags2 = 0;   ///< VehicleSeat.dbc field at byte offset 0xB4: 0x20 ejectable
        std::uint8_t skin = 0;          ///< VehicleSeat.dbc field at byte offset 0xB0: 0 Natural, 1 Mechanical
        std::uint8_t seatIndex = 0;     ///< our seat's zero-based index in the kit
        std::uint8_t seatCount = 0;     ///< kit +0x18..+0x34: the count of nonzero Vehicle.dbc seat ids
        std::array<std::uint32_t, kMaxSeats> kitSeatFlags{};  ///< each seat's Flags, by zero-based index
        std::array<std::uint32_t, kMaxSeats> kitSeatFlags2{}; ///< each seat's field at byte offset 0xB4
        std::string name;         ///< the occupant's name, as UnitVehicleSeatInfo answers it
        bool seated = false;      ///< passenger state 3, after the enter animation
        bool controlling = false; ///< we drive this vehicle (the unit's +0x34 matches its transport guid)
    };
    [[nodiscard]] virtual std::optional<VehicleSeatState> vehicleSeat(std::uint64_t /*unit*/) const {
        return std::nullopt;
    }
    /// IsPossessBarVisible (orig: 0x005A8820): the player has a possess aura and it is not the vehicle ride aura.
    [[nodiscard]] virtual bool possessBarVisible() const { return false; }
    /// The unit our controls move (Session::activeMover); 0 for none.
    [[nodiscard]] virtual std::uint64_t activeMover() const { return 0; }
    /// VehicleExit's request, the checks done (Session::exitVehicle).
    virtual void exitVehicle(std::uint32_t /*seatFlags*/) {}
    /// A vehicle transition. The client's passenger state also signals VEHICLE_PASSENGERS_CHANGED (0x24F,
    /// FUN_0074AD70) and VEHICLE_UPDATE (0x290, FUN_00747F40); UPDATE_BONUS_ACTIONBAR (0xB4) comes from the
    /// offset change (ActionWatch). `BeforeActions`/`AfterActions` place the event on either side of that one,
    /// matching the captured order: ENTERING, PASSENGERS_CHANGED, BONUS, UPDATE, ..., ENTERED.
    struct VehicleEvent {
        enum class Kind : std::uint8_t {
            Entering,
            Entered,
            Exiting,
            Exited,
            PassengersChanged,
            VehicleUpdate,
        };
        enum class Phase : std::uint8_t { BeforeActions, AfterActions };
        Kind kind = Kind::Entering;
        Phase phase = Phase::BeforeActions;
        std::vector<EventArg> args;
    };
    [[nodiscard]] virtual std::vector<VehicleEvent> takeVehicleEvents() { return {}; }
    /// The events since the last call, in order.
    [[nodiscard]] virtual std::vector<CompanionEvent> takeCompanionEvents() { return {}; }
    /// UseAction: casts, uses or runs what the slot holds (with the client's refusals); CastSpell: a spell by id.
    virtual void useAction(std::size_t /*slot*/) {}
    virtual void castSpell(std::uint32_t /*spellId*/) {}
    /// SpellStopCasting: our cast in progress is cancelled; true when there was one.
    virtual bool stopCasting() { return false; }
    /// SpellStopTargeting: a spell waiting for its target (the targeting cursor) is dropped; true when there was one.
    virtual bool stopTargeting() { return false; }
    /// FlipCameraYaw(degrees) (orig: 0x005FF2C0): the active camera's yaw (+0x12C) turned by `radians`.
    virtual void turnCamera(float /*radians*/) {}
    /// IsMounted (orig: 0x006125A0): our unit is on a mount (Session::mountDisplay).
    [[nodiscard]] virtual bool mounted() const { return false; }
    /// Dismount (orig: 0x0051D170 -> 0x007412E0): off the mount, unless on a taxi.
    virtual void dismount() {}
    /// SpellIsTargeting (orig: 0x007FDCD0): a spell waits for its target.
    [[nodiscard]] virtual bool spellTargeting() const { return false; }
    /// SpellCanTargetItem (orig: 0x007FDD10): the waiting spell takes an item (target bits 0x4010).
    [[nodiscard]] virtual bool spellCanTargetItem() const { return false; }
    /// A click on item `item` while spellCanTargetItem (orig: Spell_C_TargetItem 0x005210D0): the waiting spell is
    /// cast on it after the item checks, or a prompt asks first (takeItemPrompt).
    virtual void spellTargetItem(std::uint64_t /*item*/) {}
    /// ReplaceEnchant (orig: 0x005167A0): the item REPLACE_ENCHANT asked about is given to the waiting spell.
    virtual void replaceEnchant() {}
    /// BindEnchant, EndRefund(1), EndBoundTradeable("itemenchant") (orig: 0x00522F70, 0x00523370, 0x005233D0): the
    /// item the prompt asked about is clicked again with the prompts passed (Spell_C_TargetItem(item, 1)).
    virtual void confirmItemTarget() {}
    /// EndBoundTradeable("spellenchant") (orig: 0x005233D0): the weapon spell that asked is cast again on that item.
    virtual void castSpellEnchant() {}
    /// A prompt an item spell raised since the last call: REPLACE_ENCHANT (the item's enchantment, the new one),
    /// BIND_ENCHANT, END_BOUND_TRADEABLE ("itemenchant" or "spellenchant").
    struct ItemPrompt {
        std::string event;
        std::vector<std::string> args;
    };
    [[nodiscard]] virtual std::optional<ItemPrompt> takeItemPrompt() { return {}; }
    /// ClearTarget: the target is cleared; true when there was one.
    virtual bool clearTarget() { return false; }
    /// GameUI_SetTarget (orig: 0x00524BF0): `guid` becomes the target (TargetUnit).
    virtual void setTarget(std::uint64_t /*guid*/) {}
    /// GameUI_TabTarget (orig: 0x00524FC0): TargetNearest*'s shared cycle. `mode` is GameUI_TabFilter's
    /// (0 any, 1 hostile/Tab, 2 hostile player, 3 friendly, 4 friendly player, 5 party, 6 group), `reverse`
    /// Shift-Tab. The client's Lua entries call it directly, without a key event.
    virtual void targetNearest(int /*mode*/, bool /*reverse*/) {}
    /// TargetLastTarget / TargetLastEnemy / TargetLastFriend (0x00525D70 / 0x00525DF0 / 0x00525E50).
    virtual void targetLastTarget() {}
    virtual void targetLastEnemy() {}
    virtual void targetLastFriend() {}
    /// GameUI_ClearTarget(guid): only clears when that member is the current target (0x005241B0).
    virtual void clearTargetGuid(std::uint64_t /*guid*/) {}
    /// FollowUnit: `text` as given and the unit it resolved to, as a token or by name (0x00520190; 0 for a token
    /// naming no unit, empty when no name matched). Starts following, or posts the client's game error.
    virtual void followUnit(std::string_view /*text*/, std::optional<std::uint64_t> /*token*/) {}
    /// The follow events since the last call, in order.
    [[nodiscard]] virtual std::vector<FollowEvent> takeFollowEvents() { return {}; }
    /// CGPlayer_C_RequestStandState: asks the server for `state` (1 sit, 0 stand), refused as the client refuses it.
    virtual void requestStandState(std::uint8_t /*state*/) {}
    // ToggleSheath(): our unit draws or puts away its weapons as 0x006E23A0 decides at the next frame.
    virtual void toggleSheath() {}
    // 0x007207C0 -> 0x0071A260: `unit` plays the (delay, emote) pairs in turn (a gossip text's emotes).
    virtual void playEmoteChain(std::uint64_t /*unit*/, std::span<const net::QuestEmote> /*pairs*/) {}
    /// PlaceAction/PickupAction: the slot takes `value` (0 clears it), told to the server (CMSG_SET_ACTION_BUTTON).
    virtual void setAction(std::size_t /*slot*/, std::uint32_t /*value*/) {}
    /// A unit's cast in progress (SMSG_SPELL_START with a cast time, until its GO or failure); nullopt for none.
    [[nodiscard]] virtual std::optional<UnitCastView> cast(std::uint64_t /*caster*/) const { return std::nullopt; }
    /// A unit's channel while it runs (MSG_CHANNEL_START until its end or a MSG_CHANNEL_UPDATE of 0).
    [[nodiscard]] virtual std::optional<UnitCastView> channel(std::uint64_t /*caster*/) const { return std::nullopt; }
    /// The cast events since the last frame (Session::spellEvents), for UNIT_SPELLCAST_*.
    [[nodiscard]] virtual std::span<const CastEvent> castEvents() const { return {}; }
    /// Rebuild the lists the aura queries read from the player's known spells (T-0536), before the frame's
    /// events and queries. Those queries are const and no longer write state.
    virtual void syncAuraLists() {}
    /// The aura of `unit` that `query` names, as the client lists and filters them (0x0072C9B0); nullopt for none.
    [[nodiscard]] virtual std::optional<AuraView> aura(const object::Object& /*unit*/,
                                                       const AuraQuery& /*query*/) const {
        return std::nullopt;
    }
    /// The aura a group member's stats name, for a member whose unit is absent or has flag 0x10000 at
    /// UNIT_FIELD_FLAGS (orig: 0x006147C0's fallback to the member records at +0x20/+0x68). The stats carry
    /// only a spell id and flags per slot: count 1, no duration, caster or dispel type.
    [[nodiscard]] virtual std::optional<AuraView> partyAura(std::uint64_t /*guid*/, const AuraQuery& /*query*/) const {
        return std::nullopt;
    }
    /// The status of a group member's stats record (SMSG_PARTY_MEMBER_STATS's u16 at the record's +8; orig:
    /// 0x00513C30's lookup), nullopt when `guid` has none.
    [[nodiscard]] virtual std::optional<std::uint16_t> partyMemberStatus(std::uint64_t /*guid*/) const {
        return std::nullopt;
    }
    /// Whether one of `unit`'s aura slots holds `spellId` with slot flag 0x10 (the player can cancel it), as a
    /// macro's spell icon asks before showing its active icon (orig: 0x00566AC0 over CGUnit_C_AuraSpellAt and
    /// 0x00565510, every slot in order).
    [[nodiscard]] virtual bool hasCancelableAura(std::uint64_t /*unit*/, std::uint32_t /*spellId*/) const {
        return false;
    }
    /// Whether one of `unit`'s aura slots holds `spellId` (orig: 0x007282A0, every slot in order).
    [[nodiscard]] virtual bool hasAuraSpell(std::uint64_t /*unit*/, std::uint32_t /*spellId*/) const { return false; }
    /// The units whose auras the server updated since the last frame, one entry per packet (for UNIT_AURA, which
    /// fires once per unit).
    [[nodiscard]] virtual std::span<const std::uint64_t> auraUpdates() const { return {}; }

    // --- chat (T-0329; docs/re/chat-frame.md) ------------------------------------------------------------------
    /// The chat lines since the last call (Session::takeChatLines): a call takes them.
    [[nodiscard]] virtual std::vector<ChatLineView> takeChatLines() { return {}; }
    /// The enchantment logs since the last call, oldest first, cleared by it (the app's combat-log pump;
    /// T-0363). The client posts one entry per SMSG_ENCHANTMENTLOG (0x00751050).
    [[nodiscard]] virtual std::vector<EnchantmentLogView> takeEnchantmentLogs() { return {}; }
    /// The SPELL_CAST_START/SUCCESS/FAILED entries since the last call, in order (T-0523).
    [[nodiscard]] virtual std::vector<CombatLogEntry> takeCastLogEntries(); // none (combat_log.cpp)
    /// The channel table, by slot.
    [[nodiscard]] virtual std::vector<ChatChannelView> chatChannels() const { return {}; }
    /// A player's name from the name cache (asking the server the first time); empty until known.
    [[nodiscard]] virtual std::string_view playerName(std::uint64_t /*guid*/) const { return {}; }
    /// Languages.dbc's name for `id` ("Common"); empty for none (Universal, 0, has no row).
    [[nodiscard]] virtual std::string languageName(std::uint32_t /*id*/) const { return {}; }
    /// The player's own language (ChrRaces.dbc's BaseLanguage; orig 0x006D5E70) and the ones it speaks.
    [[nodiscard]] virtual std::uint32_t defaultLanguage() const { return 0; }
    [[nodiscard]] virtual std::vector<std::uint32_t> languages() const { return {}; }
    /// CMSG_MESSAGECHAT: `target` is the whisper's name or the channel's name.
    virtual void sendChat(std::uint8_t /*type*/, std::uint32_t /*language*/, std::string_view /*target*/,
                          std::string_view /*text*/) {}
    /// CGPlayer_C_DoTextEmote 0x006DD9E0 for an EmotesText.dbc id: its checks, then CMSG_TEXT_EMOTE (0x104); `target`
    /// is the target unit's guid, or nullopt when the emote has none (DoEmote's empty/unresolved target).
    virtual void doEmote(std::uint32_t /*emoteId*/, std::optional<std::uint64_t> /*target*/) {}
    /// CMSG_JOIN_CHANNEL (with a slot in the channel table) / CMSG_LEAVE_CHANNEL; false when nothing was sent.
    virtual bool joinChannel(std::string_view /*name*/, std::string_view /*password*/) { return false; }
    virtual void leaveChannel(std::string_view /*name*/) {}

    // --- tooltips (T-0333; docs/re/tooltip.md) -------------------------------------------------------------
    /// The client's tables (Spell.dbc and the rest the tooltips read); null without them.
    [[nodiscard]] virtual const db::Database* database() const { return nullptr; }
    /// The player's quest experience rate (orig: 0x007246A0): 1 plus, for each effect of type 291
    /// (MOD_XP_QUEST_PCT) among the player's auras, its Spell.dbc base points + 1 hundredths.
    [[nodiscard]] virtual float questXpRate() const { return 1.0f; }
    /// A spell's cost, reach, cast time and cooldown for the player, its rules applied; nullopt for no such spell.
    [[nodiscard]] virtual std::optional<SpellNumbers> spellNumbers(std::uint32_t /*id*/) const { return std::nullopt; }
    /// Whether the spell reaches `unit` (orig: Spell_C_CheckTargetAndRange 0x00809610): nothing when the unit is not
    /// one the spell takes (or the spell is unknown or passive).
    [[nodiscard]] virtual std::optional<bool> spellInRange(std::uint32_t /*spell*/, std::uint64_t /*unit*/) const {
        return std::nullopt;
    }
    /// What the spell descriptions' formulas read of the player: level, sex, home, attack power, weapon, ...
    [[nodiscard]] virtual SpellTextContext spellTextContext() const { return {}; }
    /// Whether the player wears an item of `itemClass` whose subclass is in `subClassMask` (a spell's
    /// "Requires Melee Weapon"; orig: CGPlayer_C_FindEquippedForSpell).
    [[nodiscard]] virtual bool wearsItemFor(std::int32_t /*itemClass*/, std::uint32_t /*subClassMask*/) const {
        return false;
    }

    // --- item state (T-0368, T-0535; docs/re/ui.md "Bags") -----------------------------------------------
    // The client's item lock is a bit on the object (+0x394), not a separate table (Item_LockByGuid 0x00513740,
    // Item_UnlockByGuid 0x00513770). We keep the guids in ItemState so the bank, the server and the Lua
    // functions all see the same in-flight items. The events are drained once a frame by FrameScript::update,
    // as the app drains the field events; the Lua handlers then get the client's "%d"/"%d%d" arguments.
    using ItemEvent = ItemState::Event;
    using ItemTextState = ow::ui::ItemTextState;
    [[nodiscard]] bool itemLocked(std::uint64_t guid) const { return m_items.itemLocked(guid); }
    /// The bag and 1-based slot the itemEventArgs would name now (empty when it is nowhere in our bags).
    /// The app implements it with ow::ui::itemEventArgs; the lock remembers it so a bag update releases only
    /// the items that actually moved (Player_OnInventorySlotChanged 0x006DEDD0), not everything in flight.
    [[nodiscard]] virtual std::vector<EventArg> itemLocation(std::uint64_t /*guid*/) const { return {}; }
    void lockItem(std::uint64_t guid) {
        m_items.lockItem(guid, [this](std::uint64_t g) { return itemLocation(g); });
    }
    void unlockItem(std::uint64_t guid) { m_items.unlockItem(guid); }
    [[nodiscard]] std::vector<std::uint64_t> lockedItems() const { return m_items.lockedItems(); }
    void unlockMovedItems() {
        m_items.unlockMovedItems([this](std::uint64_t g) { return itemLocation(g); });
    }
    [[nodiscard]] std::vector<ItemEvent> takeItemEvents() { return m_items.takeItemEvents(); }
    /// No-argument events raised by the app's item code (USE_BIND_CONFIRM), drained with the field events.
    void queueGenericEvent(std::string name) { m_items.queueGenericEvent(std::move(name)); }
    [[nodiscard]] std::vector<std::string> takeGenericEvents() { return m_items.takeGenericEvents(); }
    /// Once a frame, before the UI drains its events: the app moves the session's packet answers here (T-0368).
    virtual void syncPacketState() {}

    /// The banker currently talked to (g_bankerGuid 0x00BEB9A0); 0 when the bank is closed.
    [[nodiscard]] std::uint64_t banker() const { return m_items.banker(); }
    /// CMSG_BANKER_ACTIVATE (0x1B7) for a gossip option with the banker icon (T-0368). The server answers with
    /// SMSG_BANKER_ACTIVATE, which calls setBanker().
    virtual void activateBanker(std::uint64_t /*guid*/) {}
    void setBanker(std::uint64_t guid) { m_items.setBanker(guid); }

    /// ItemTextFrame's item, text and material. The packet's text is all we can answer: there are no page ids
    /// (docs/re/ui.md "Item text pages"), so `page` is always 0 and `hasNext` always false.
    [[nodiscard]] const ItemTextState& itemText() const { return m_items.itemText(); }
    /// Asks for an item's text (ITEM_TEXT_BEGIN, then ITEM_TEXT_READY on the server's answer).
    void queryItemText(std::uint64_t guid) {
        if (guid == 0) {
            return;
        }
        const std::uint32_t entry = itemEntryOf(guid);
        const auto* stats = item(entry);
        m_items.queryItemText(guid, entry, stats != nullptr ? stats->pageMaterial : 0);
        sendItemTextQuery(guid);
    }
    /// CMSG_ITEM_TEXT_QUERY (0xAD: the item's guid), sent by the app over the session.
    virtual void sendItemTextQuery(std::uint64_t /*guid*/) {}
    /// The cache entry of the item with this guid (0 when it is gone), for ItemTextGetItem and its material.
    [[nodiscard]] virtual std::uint32_t itemEntryOf(std::uint64_t /*guid*/) const { return 0; }
    /// The static popup's OK (ConfirmBindOnUse, 0x00510DB0): reuses the item waiting for confirmation.
    virtual void confirmBindOnUse() {}
    /// ClearCursor drops a bind-on-use confirmation that was waiting (0x00519280).
    virtual void cancelBindOnUse() {}
    /// The server's answer: the text is now readable (ITEM_TEXT_READY, 0x00635A40). The third argument is the
    /// packet's no-text flag, not a next-page flag; the client reads page breaks from PageText.dbc instead.
    void receiveItemText(std::uint64_t guid, std::string text, bool /*packetFlag*/) {
        m_items.receiveItemText(guid, std::move(text));
    }
    /// No-ops: the client pages only when PageText.dbc's page-id chain has a next id (0x0058A150, 0x00589E90).
    void nextItemTextPage() { m_items.nextItemTextPage(); }
    void prevItemTextPage() { m_items.prevItemTextPage(); }
    void closeItemText() { m_items.closeItemText(); }

private:
    ItemState m_items;
};

/// The vehicle event names, as FrameScript_InitGameEventNames 0x00608880 names the ids (0x24B..0x24F, 0x290).
[[nodiscard]] inline const char* vehicleEventName(GameWorld::VehicleEvent::Kind kind) {
    using Kind = GameWorld::VehicleEvent::Kind;
    switch (kind) {
    case Kind::Entering: return "UNIT_ENTERING_VEHICLE";
    case Kind::Entered: return "UNIT_ENTERED_VEHICLE";
    case Kind::Exiting: return "UNIT_EXITING_VEHICLE";
    case Kind::Exited: return "UNIT_EXITED_VEHICLE";
    case Kind::PassengersChanged: return "VEHICLE_PASSENGERS_CHANGED";
    case Kind::VehicleUpdate: return "VEHICLE_UPDATE";
    }
    return "";
}

/// The arguments of a vehicle event (orig: FUN_00748810 0x00748810's "%s%b%s%s%b%d" for ENTERING/ENTERED,
/// Script_SignalUnitEvent in FUN_00749650 0x00749650 for EXITING/EXITED). PASSENGERS_CHANGED and VEHICLE_UPDATE
/// are signalled with no arguments. `seat` is the seat at the transition, snapshotted before the session clears
/// it on exit. The seat's +0xA8 name cache was empty in the capture.
[[nodiscard]] inline std::vector<EventArg> vehicleEventArgs(GameWorld::VehicleEvent::Kind kind,
                                                            const GameWorld::VehicleSeatState& seat) {
    using Kind = GameWorld::VehicleEvent::Kind;
    if (kind == Kind::Entering || kind == Kind::Entered) {
        return {
            "player", (seat.seatFlags & 0x20000000) != 0, vehicleSkinName(seat.skin),
            "",       (seat.seatFlags & 0x800) != 0,      0.0,
        };
    }
    if (kind == Kind::Exiting || kind == Kind::Exited) {
        return {"player"};
    }
    return {};
}

/// What a unit token resolves to (orig: 0x0060ABF0). `valid` is false for text that is no token (nor a
/// name); a valid token naming no unit has guid kNoUnit ("none", or "target" without one), as the
/// client's 0xFFFFFFFFFFFFFFFE that no object has.
struct UnitToken {
    bool valid = false;
    std::uint64_t guid = 0;
};
inline constexpr std::uint64_t kNoUnit = 0xFFFFFFFFFFFFFFFEull;

/// Resolves `token` the client's way: a base ("player", "pet", "vehicle", "target", "mouseover", "focus",
/// "npc", "questnpc", "none", "partyN", "partypetN", "raidN", "raidpetN", "bossN", "arenaN", "arenapetN",
/// "commentatorN"), any number of "target"/"pet" suffixes (an optional '-' before each), else the name of
/// the player or its pet (0x0060A630; the group's names once there is a group). There is no group, vehicle,
/// boss frame or arena yet, so their tokens name no unit. Case-insensitive, as 0x0076E780 compares.
[[nodiscard]] UnitToken resolveUnit(const GameWorld& world, std::string_view token);

/// The client's assist test, `self` helping `target` (orig: CGUnit_C__CanAssist @ 0x007293D0 with its flag 0;
/// docs/re/click-to-move.md "Follow"): not unselectable, not immune to our kind, friendly, then the PvP rules for a
/// player-controlled target (duel sides, free-for-all, sanctuary) or our PvP rules for an NPC.
[[nodiscard]] bool canAssist(const GameWorld& world, const object::Object& self, const object::Object& target);

/// The name search of GameUI_ResolveUnitByTokenOrName (orig: 0x00520190 with its visitor 0x0051FFE0): the nearest
/// visible object of `typeMask` (an OBJECT_FIELD_TYPE mask) whose name starts with `text` - the whole name when
/// `exact` - that passes the Tab filter `mode` (0 any, 3 a living unit we can assist). The player matches last
/// and a dead unit after the living ones. 0 for none. Without a group, its out-of-sight members (whom the client
/// also names here) cannot match.
[[nodiscard]] std::uint64_t unitByName(const GameWorld& world, std::string_view text, std::uint32_t typeMask, int mode,
                                       bool exact);

/// The tokens the client fires a unit event with for `guid`, in its order (orig: 0x0060BB70): "player",
/// "pet", "target", "focus" (and the group's, once there is one). Mouseover is not one of them.
[[nodiscard]] std::vector<std::string> unitTokens(const GameWorld& world, std::uint64_t guid);

/// The one token the client names `guid` by (orig: 0x0060B420; UnitAura's caster): "player", "pet", "target",
/// "focus", "npc", "mouseover" (and "vehicle" and the group's, once there are any), else the same for the unit that
/// controls it or that it controls - a totem's caster answers "player". Empty for none.
[[nodiscard]] std::string unitTokenOf(const GameWorld& world, std::uint64_t guid);

/// The unit-field events (orig: the name table 0x00C24EB0, filled by 0x00608880): an id below 0x8E is the
/// field's index counted from the unit fields (UNIT_FIELD_HEALTH 0x18 - 6 = 18 = UNIT_HEALTH). Null for a
/// field the client fires nothing for.
[[nodiscard]] const char* unitFieldEvent(std::size_t unitField);

/// The field watchers the client keeps on the units it shows (orig: 0x00614190, CMirrorHandler): every
/// unit field with an event, compared with its last value; a change fires the event once for each of the
/// unit's tokens. The client watches a unit while it has a role (CGUnit_C+0xA90, orig 0x00720960): the
/// player, its pet, the target, the focus (and the group). It compares each SMSG_UPDATE_OBJECT values block
/// (0x004D5150); we compare once a frame, so two changes in one frame fire one event - the handlers read
/// the values then, which are the same.
class UnitEventWatch {
public:
    struct Event {
        std::string name; ///< UNIT_HEALTH, ...
        std::string unit; ///< the token, arg1
    };
    /// The events since the last call, in field order per unit, the player first. A unit that just got a
    /// role (or came into range) starts from its values now and fires nothing for them. UNIT_NAME_UPDATE
    /// comes when a watched unit's name turns up in the caches.
    std::vector<Event> poll(const GameWorld& world);

private:
    struct Watched {
        std::uint64_t guid = 0;
        std::uint32_t version = 0;                 ///< Object::valuesVersion when last compared
        bool named = false;                        ///< its name was known (UNIT_NAME_UPDATE when it becomes so)
        std::vector<std::uint32_t> old;            ///< the unit fields as last seen
        std::array<std::uint32_t, 38> visible{};   ///< a player's PLAYER_VISIBLE_ITEM fields as last seen
        std::array<std::uint32_t, 125> questLog{}; ///< a player's PLAYER_QUEST_LOG fields as last seen
    };
    /// One watched unit against its last values: UNIT_NAME_UPDATE, then a field event per changed range.
    static void compare(const GameWorld& world, const object::Object& unit, Watched& was,
                        std::span<const std::uint32_t> watched, std::vector<Event>& events);
    std::vector<Watched> m_units;
};

} // namespace ow::ui
