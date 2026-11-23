#pragma once

// Quest givers: the "!" or "?" the client draws over an NPC whose quests we can take, are doing, or
// can hand in. The packet carries only a status number per NPC; the client keeps it on the unit and
// the UI turns it into a marker (a later task - this module and Session only keep the data).
//
// Both packets are registered on the quest-giver dispatcher NetClient_HandleQuestGiver @ 0x006D7F10
// (build 12340), which handles 0x183 itself (0x006D11C0) and 0x418 (0x006D1230); both read a guid and
// a status byte per entry and store the byte with CGUnit_C's setter 0x00744400. See
// docs/protocol/quests.md.

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace ow::net {

// One NPC and the status the server gave it. The status is kept raw: it is a server-side enum (0
// none, 1 unavailable, ... 9; AzerothCore's QuestGiverStatus) whose meaning is the marker's, and the
// original client only maps it through a table (0x00A34F5C) when it draws.
struct QuestGiverStatus {
    std::uint64_t guid = 0;
    std::uint8_t status = 0;
};

// CMSG_QUESTGIVER_STATUS_QUERY (0x182): guid npc. The server answers with SMSG_QUESTGIVER_STATUS.
[[nodiscard]] std::vector<std::uint8_t> buildQuestGiverStatusQuery(std::uint64_t npc);

// A flight master's taxi-node status (SMSG_TAXINODE_STATUS): whether we know its node. The client keeps it on the
// unit beside the quest-giver status (+0x94) and draws marker 7 for an unknown node when no quest status wins
// (0x00745DA0).
struct TaxiNodeStatus {
    std::uint64_t guid = 0;
    std::uint8_t known = 0; // the server's byte: 0 the node is not known to us yet
};

// CMSG_TAXINODE_STATUS_QUERY (0x1AA): guid npc (0x006D5130). The server answers with SMSG_TAXINODE_STATUS.
[[nodiscard]] std::vector<std::uint8_t> buildTaxiNodeStatusQuery(std::uint64_t npc);

// SMSG_TAXINODE_STATUS (0x1AB): guid npc, u8 known - 9 bytes. Read as the client's 0x006D5FC0 does: past the end
// gives zeros, so a short packet is still taken (`truncated` says so, for the log).
struct TaxiNodeStatusRead {
    TaxiNodeStatus status;
    bool truncated = false;
};
[[nodiscard]] TaxiNodeStatusRead parseTaxiNodeStatus(std::span<const std::uint8_t> payload);

// SMSG_QUESTGIVER_STATUS (0x183): guid npc, u8 status - 9 bytes.
[[nodiscard]] std::expected<QuestGiverStatus, std::string> parseQuestGiverStatus(std::span<const std::uint8_t> payload);

// SMSG_QUESTGIVER_STATUS_MULTIPLE (0x418): u32 count, then count x (guid npc, u8 status). The count
// is bounded by the bytes left (9 per entry), as the original's reader is by its size check.
[[nodiscard]] std::expected<std::vector<QuestGiverStatus>, std::string>
parseQuestGiverStatusMultiple(std::span<const std::uint8_t> payload);

// --- The quest dialog (QuestFrame.cpp; docs/protocol/quests.md "The dialog") ------------------------------------
// The client's buffers: titles 0x200, the greeting 0x800, the other texts 3000; 32 quests in a list (rows of 0x214
// at 0x00C05AE8 / 0x00C01868, titles read on the stack, 32 x 0x200); six item rows (0x00C01740, 0x24 each).
inline constexpr std::size_t kQuestTitleCap = 0x200;
inline constexpr std::size_t kQuestGreetingCap = 0x800;
inline constexpr std::size_t kQuestTextCap = 3000;
inline constexpr std::size_t kMaxQuestListEntries = 32;
inline constexpr std::size_t kMaxQuestChoices = 6;       // the handlers' stack arrays
inline constexpr std::size_t kMaxQuestRewards = 4;       // ditto (the rows hold six)
inline constexpr std::size_t kMaxQuestRequiredItems = 6; // SMSG_QUESTGIVER_REQUEST_ITEMS' stack array
inline constexpr std::size_t kQuestReputations = 5;

// An emote the giver plays (the pairs go to 0x007207C0 / 0x0071A260 on the NPC).
struct QuestEmote {
    std::uint32_t emote = 0;
    std::uint32_t delay = 0; // ms
};

// An item row: the item, how many, its display id (for the icon before the item cache has it).
struct QuestItem {
    std::uint32_t item = 0;
    std::uint32_t count = 0;
    std::uint32_t displayId = 0;
};

// SMSG_QUESTGIVER_QUEST_LIST (0x185, 0x006D0240): guid, greeting (0x800), u32 emote delay, u32 emote, u8 count,
// count x (u32 id, u32 icon, i32 level, u32 flags, u8 repeatable, title 0x200). The count is a byte the client
// does not bound (its arrays hold 32): we read them all and keep 32.
struct QuestListEntry {
    std::uint32_t id = 0;
    std::uint32_t icon = 0; // 3 and 4: active (0x0058BA00), else available (0x0058B990; icon 0 hands it in)
    std::int32_t level = 0;
    std::uint32_t flags = 0;
    bool repeatable = false;
    std::string title;
};
struct QuestList {
    std::uint64_t npc = 0;
    std::string greeting;
    QuestEmote emote;
    std::vector<QuestListEntry> quests;
};
[[nodiscard]] std::expected<QuestList, std::string> parseQuestList(std::span<const std::uint8_t> payload);

// The rewards SMSG_QUESTGIVER_QUEST_DETAILS and SMSG_QUESTGIVER_OFFER_REWARD both carry (0x0058DD50 stores them):
// choice rows, reward rows, then the numbers. Counts past the client's arrays (6 choices, 4 rewards) are read
// and dropped. `money` below 0 is money the quest takes (GetQuestMoneyToGet), else money it gives.
struct QuestRewards {
    std::vector<QuestItem> choices, rewards;
    std::int32_t money = 0;
    std::uint32_t xp = 0;
    std::uint32_t honor = 0; // GetRewardHonor shows a tenth
    float honorMultiplier = 0;
    std::uint32_t spell = 0;    // GetRewardSpell's spell (0x00C0D680)
    std::int32_t spellCast = 0; // the spell cast on us; a learn-spell effect makes the reward "learned"
    std::uint32_t title = 0;    // CharTitles.dbc
    std::uint32_t talents = 0;
    std::uint32_t arenaPoints = 0;
    std::uint32_t reputationMask = 0; // 0x00C0D698: which rows are "override" values (0x0058D050)
    std::array<std::uint32_t, kQuestReputations> reputationFactions{};
    std::array<std::int32_t, kQuestReputations> reputationValues{};
    std::array<std::int32_t, kQuestReputations> reputationOverrides{};
};

// SMSG_QUESTGIVER_QUEST_DETAILS (0x188, 0x006D0460): guid npc, guid informer (the player who shared it; 0 for an
// NPC), u32 quest, title, details, objectives, u8 activateAccept, u32 flags, u32 suggested players, u8 autoAccept
// (sent back with the accept), u32 choice count + (item, count, display), u32 reward count + rows, i32 money, u32
// xp, u32 honor, f32 honor multiplier, u32 spell, i32 spell cast, u32 title, u32 talents, u32 arena points, u32
// reputation mask, 5 factions, 5 values, 5 overrides, u32 emote count + (emote, delay).
struct QuestDetails {
    std::uint64_t npc = 0, informer = 0;
    std::uint32_t quest = 0;
    std::string title, details, objectives;
    bool activateAccept = false; // 0x00C0D664
    std::uint32_t flags = 0;     // 0x00C0D6B4: QuestIsDaily 0x1000, QuestIsWeekly 0x8000, QuestFlagsPVP 0x2000, ...
    std::uint32_t suggestedPlayers = 0;
    std::uint8_t autoAccept = 0; // 0x00C0D668
    QuestRewards rewards;
    std::vector<QuestEmote> emotes;
};
[[nodiscard]] std::expected<QuestDetails, std::string> parseQuestDetails(std::span<const std::uint8_t> payload);

// SMSG_QUESTGIVER_REQUEST_ITEMS (0x18B, 0x006D08F0): guid, u32 quest, title, text, u32 emote delay, u32 emote,
// u32 close on cancel, u32 flags, u32 suggested players, i32 money, u32 count + (item, count, display), then four
// u32 that are all non-zero when the quest can be handed in. Items past six are read and dropped.
struct QuestRequestItems {
    std::uint64_t npc = 0;
    std::uint32_t quest = 0;
    std::string title, text;
    QuestEmote emote;
    bool closeOnCancel = false;
    std::uint32_t flags = 0;
    std::uint32_t suggestedPlayers = 0;
    std::int32_t money = 0;
    std::vector<QuestItem> items;
    bool completable = false;
};
[[nodiscard]] std::expected<QuestRequestItems, std::string>
parseQuestRequestItems(std::span<const std::uint8_t> payload);

// SMSG_QUESTGIVER_OFFER_REWARD (0x18D, 0x006D0AB0): guid, u32 quest, title, text, u8 enable next, u32 flags, u32
// suggested players, u32 emote count + (delay, emote), the reward rows, i32 money, u32 xp, u32 honor, f32 honor
// multiplier, u32 (unused; 8 from AzerothCore), then spell .. reputations as in the details.
struct QuestOfferReward {
    std::uint64_t npc = 0;
    std::uint32_t quest = 0;
    std::string title, text;
    bool enableNext = false;
    std::uint32_t flags = 0;
    std::uint32_t suggestedPlayers = 0;
    std::vector<QuestEmote> emotes;
    QuestRewards rewards;
};
[[nodiscard]] std::expected<QuestOfferReward, std::string> parseQuestOfferReward(std::span<const std::uint8_t> payload);

// SMSG_QUESTGIVER_QUEST_COMPLETE (0x191, 0x006D1110): u32 quest, u32 xp, u32 money, u32 honor, u32 talents, u32
// arena points.
struct QuestComplete {
    std::uint32_t quest = 0;
    std::uint32_t xp = 0, money = 0, honor = 0, talents = 0, arenaPoints = 0;
};
[[nodiscard]] std::expected<QuestComplete, std::string> parseQuestComplete(std::span<const std::uint8_t> payload);

// SMSG_QUESTGIVER_QUEST_INVALID (0x18F): u32 reason. SMSG_QUESTGIVER_QUEST_FAILED (0x192): u32 quest, u32 reason.
// SMSG_QUESTLOG_FULL (0x195): nothing.
struct QuestInvalid {
    std::uint32_t reason = 0;
};
struct QuestFailed {
    std::uint32_t quest = 0;
    std::uint32_t reason = 0;
};
struct QuestLogFull {};
[[nodiscard]] std::expected<QuestInvalid, std::string> parseQuestInvalid(std::span<const std::uint8_t> payload);
[[nodiscard]] std::expected<QuestFailed, std::string> parseQuestFailed(std::span<const std::uint8_t> payload);

// What the quest-giver dispatcher (0x006D7F10) hands the dialog, in arrival order.
using QuestGiverPacket = std::variant<QuestList, QuestDetails, QuestRequestItems, QuestOfferReward, QuestComplete,
                                      QuestInvalid, QuestFailed, QuestLogFull>;

// The game error the client shows for QUEST_INVALID's reason (0x006CD7C0): ERR_QUEST_FAILED_* and friends; 0x1A is
// 0x22E (ERR_QUEST_FAILED_TOO_MANY_DAILY_QUESTS_I with 25).
[[nodiscard]] std::uint32_t questInvalidError(std::uint32_t reason);

// --- Quest progress (0x006D8030; docs/protocol/quests.md "Progress") -------------------------------------------
// SMSG_QUESTUPDATE_FAILED / FAILEDTIMER / COMPLETE: u32 quest. ADD_KILL: u32 quest, i32 entry (negative: a game
// object), u32 count, u32 needed, guid. ADD_PVP_KILL: u32 quest, u32 count.
struct QuestUpdate {
    std::uint32_t opcode = 0;
    std::uint32_t quest = 0;
    std::int32_t entry = 0;
    std::uint32_t count = 0, needed = 0;
    std::uint64_t guid = 0;
};
[[nodiscard]] std::expected<QuestUpdate, std::string> parseQuestUpdate(std::uint32_t opcode,
                                                                       std::span<const std::uint8_t> payload);

// --- The questcache (DBCache<QuestCache>; SMSG_QUEST_QUERY_RESPONSE 0x00635230, record reader 0x007F70E0) --------
// The record by its offsets in the client's (they are what the quest log functions read).
struct QuestRecord {
    std::uint32_t id = 0;                   // +0x00
    std::uint32_t method = 0;               // +0x04
    std::int32_t level = 0;                 // +0x08; -1: the player's level
    std::uint32_t minLevel = 0;             // +0x0C
    std::int32_t zoneOrSort = 0;            // +0x10: AreaTable id, or minus a QuestSort id (the log's headers)
    std::uint32_t type = 0;                 // +0x14: QuestInfo.dbc (the tag: "Elite", "Group", ...)
    std::uint32_t suggestedPlayers = 0;     // +0x18
    std::uint32_t repObjectiveFaction = 0;  // +0x1C
    std::int32_t repObjectiveValue = 0;     // +0x20
    std::uint32_t repObjectiveFaction2 = 0; // +0x24
    std::int32_t repObjectiveValue2 = 0;    // +0x28
    std::uint32_t nextQuestInChain = 0;     // +0x2C
    std::uint32_t xpId = 0;                 // +0x30
    std::int32_t money = 0;                 // +0x34: negative is money the quest needs
    std::uint32_t moneyMaxLevel = 0;        // +0x38
    std::uint32_t rewardSpell = 0;          // +0x3C
    std::int32_t rewardSpellCast = 0;       // +0x40
    std::uint32_t rewardHonor = 0;          // +0x44
    float rewardHonorMultiplier = 0;        // +0x48
    std::uint32_t sourceItem = 0;           // +0x4C
    std::uint32_t flags = 0;                // +0x50
    std::uint32_t charTitle = 0;            // +0x2094
    std::uint32_t playersSlain = 0;         // +0x2098
    std::uint32_t bonusTalents = 0;         // +0x209C
    std::uint32_t arenaPoints = 0;          // +0x20A0
    std::uint32_t reputationMask = 0;       // +0x28E0: rows with no spillover (0x005DF8A0)
    std::array<std::uint32_t, 4> rewardItems{}, rewardItemCounts{};    // +0x54, +0x64
    std::array<std::uint32_t, 6> choiceItems{}, choiceItemCounts{};    // +0x74, +0x8C
    std::array<std::uint32_t, kQuestReputations> reputationFactions{}; // +0x28A4
    std::array<std::int32_t, kQuestReputations> reputationValues{};    // +0x28B8
    std::array<std::int32_t, kQuestReputations> reputationOverrides{}; // +0x28CC
    std::uint32_t poiMap = 0;                                          // +0xA4
    float poiX = 0, poiY = 0;                                          // +0xA8, +0xAC
    std::uint32_t poiOpt = 0;                                          // +0xB0
    std::string title;                                                 // +0xB4 (0x200)
    std::string objectives;                                            // +0x2B4 (3000)
    std::string details;                                               // +0xE6C (3000)
    std::string endText;                                 // +0x1A24 (0x200): an "event" objective when not empty
    std::string completedText;                           // +0x20A4 (0x800, read unbounded)
    std::array<std::int32_t, 4> requiredNpcOrGo{};       // +0x1C24: negative is a game object
    std::array<std::uint32_t, 4> requiredNpcOrGoCount{}; // +0x1C34
    std::array<std::uint32_t, 4> requiredSourceItems{};  // +0x1C74
    std::array<std::uint32_t, 4> requiredSourceCounts{}; // +0x1C84
    std::array<std::uint32_t, 6> requiredItems{};        // +0x1C44
    std::array<std::uint32_t, 6> requiredItemCounts{};   // +0x1C5C
    std::array<std::string, 4> objectiveTexts;           // +0x1C94 (0x100 each, read unbounded)
};
// The response: the record; one with an empty title is "no such quest" (the client drops the entry, 0x0067A660).
struct QuestQueryResponse {
    std::uint32_t id = 0;
    std::optional<QuestRecord> record;
};
[[nodiscard]] std::expected<QuestQueryResponse, std::string>
parseQuestQueryResponse(std::span<const std::uint8_t> payload);

// Client -> server.
// CMSG_QUEST_QUERY: u32 quest.
[[nodiscard]] std::vector<std::uint8_t> buildQuestQuery(std::uint32_t quest);
// CMSG_QUESTGIVER_ACCEPT_QUEST (0x006D4CA0): guid (the informer if any, else the giver), u32 quest, u32 the
// details' autoAccept byte.
[[nodiscard]] std::vector<std::uint8_t> buildQuestGiverAcceptQuest(std::uint64_t guid, std::uint32_t quest,
                                                                   std::uint32_t autoAccept);
// CMSG_QUESTGIVER_REQUEST_REWARD (0x006D4DD0): guid, u32 quest.
[[nodiscard]] std::vector<std::uint8_t> buildQuestGiverRequestReward(std::uint64_t guid, std::uint32_t quest);
// CMSG_QUESTGIVER_CHOOSE_REWARD (0x006D4E60): guid, u32 quest, u32 choice (0-based; 0 without choices).
[[nodiscard]] std::vector<std::uint8_t> buildQuestGiverChooseReward(std::uint64_t guid, std::uint32_t quest,
                                                                    std::uint32_t choice);
// CMSG_QUESTLOG_REMOVE_QUEST (0x006D4F80): u8 log slot.
[[nodiscard]] std::vector<std::uint8_t> buildQuestLogRemoveQuest(std::uint8_t slot);

} // namespace ow::net
