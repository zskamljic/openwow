#pragma once

// Gossip: what an NPC says when we talk to it, the options it offers and the quests it lists, plus the
// NPC text cache those menus name their text by. The layouts are the client's readers (GossipInfo.cpp,
// NPCText.cpp); what the client does with them is ui::GossipFrame's. See docs/protocol/gossip.md.

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ow::net {

// The client's tables: 32 options (0x00C00BF0, 0x18 bytes each) and 32 quests (0x00BFC968, 0x214 each).
inline constexpr std::size_t kMaxGossipOptions = 32;
inline constexpr std::size_t kMaxGossipQuests = 32;
// The client's read buffers: option texts 0x800 bytes, quest titles 0x200, NPC texts 3000.
inline constexpr std::size_t kGossipTextCap = 0x800;
inline constexpr std::size_t kGossipQuestTitleCap = 0x200;
inline constexpr std::size_t kNpcTextCap = 3000;

struct GossipOption {
    std::uint32_t id = 0;       // what CMSG_GOSSIP_SELECT_OPTION sends back (+8)
    std::uint8_t icon = 0;      // the icon name table 0x00ACEF20 ("gossip", "vendor", ...) (+0x14)
    bool coded = false;         // asks for a text first (GOSSIP_ENTER_CODE) (+0xC)
    std::uint32_t boxMoney = 0; // copper the confirmation names (+0x10)
    std::string text;           // (+0)
    std::string boxText;        // a confirmation box when not empty (+4)
};

struct GossipQuest {
    std::uint32_t id = 0;    // 0 ends the client's list (+0)
    std::uint32_t icon = 0;  // 3 and 4 are active quests, the rest available (+0x10)
    std::int32_t level = 0;  // -1: none, never trivial (+4)
    std::uint32_t flags = 0; // 0x1000: daily (+8)
    bool repeatable = false; // (+0xC)
    std::string title;       // (+0x14)
};

// SMSG_GOSSIP_MESSAGE (0x17D, 0x0058B1B0): guid npc, u32 menu, u32 text, u32 option count, the options
// (u32 id, u8 icon, u8 coded, u32 box money, text, box text), u32 quest count, the quests (u32 id, u32
// icon, i32 level, u32 flags, u8 repeatable, title).
//
// As lenient as the client: the option count is clamped to 32 and the reader goes on with the quest count
// right after the 32nd option (a larger count's extra options are read as the quest count and quests); the
// quest count is not bounded there and quests past 32 would be written past the table, so we keep 32. A
// string as long as the client's buffer leaves its reader past the packet's end (0x0047B480): the fields
// after it read as zero and empty, and the packet is still taken.
struct GossipMessage {
    std::uint64_t guid = 0;
    std::uint32_t menuId = 0;
    std::uint32_t textId = 0;
    std::vector<GossipOption> options;
    std::vector<GossipQuest> quests;
};
[[nodiscard]] std::expected<GossipMessage, std::string> parseGossipMessage(std::span<const std::uint8_t> payload);

// SMSG_GOSSIP_POI (0x224, 0x0058A870): u32 flags, f32 x, f32 y, u32 icon, u32 data, name (0x40 buffer). The
// client puts it on the world map (0x007F4870).
struct GossipPoi {
    std::uint32_t flags = 0;
    float x = 0, y = 0;
    std::uint32_t icon = 0, data = 0;
    std::string name;
};
[[nodiscard]] std::expected<GossipPoi, std::string> parseGossipPoi(std::span<const std::uint8_t> payload);

// One NPCText record (the npccache, DBCache<NPCText>; reader 0x0098E2C0): eight texts, each a probability,
// a male and a female text, a language and three (delay, emote) pairs.
struct NpcText {
    struct Entry {
        float probability = 0;                // +0x00 + 4i
        std::array<std::string, 2> text;      // +0x20 + 8i: [0] male, [1] female
        std::uint32_t language = 0;           // +0x60 + 4i
        std::array<std::uint32_t, 3> delay{}; // +0x80 + 12i
        std::array<std::uint32_t, 3> emote{}; // +0xE0 + 12i
    };
    std::array<Entry, 8> entries{};
};

// SMSG_NPC_TEXT_UPDATE (0x180, 0x00635210 -> 0x0067D270): u32 id and the record. An id with the high bit
// set says the server has no such text: the client drops it from its cache (and tells the waiters), the
// record is not read.
struct NpcTextUpdate {
    std::uint32_t id = 0;        // high bit cleared
    std::optional<NpcText> text; // nullopt: "no such text"
};
[[nodiscard]] std::expected<NpcTextUpdate, std::string> parseNpcTextUpdate(std::span<const std::uint8_t> payload);

// Client -> server.
// CMSG_GOSSIP_SELECT_OPTION (0x0058AF10): guid, u32 menu, u32 option id, and the code for a coded option.
[[nodiscard]] std::vector<std::uint8_t> buildGossipSelectOption(std::uint64_t guid, std::uint32_t menuId,
                                                                std::uint32_t optionId,
                                                                const std::optional<std::string>& code);
// CMSG_NPC_TEXT_QUERY (DBCache query 0x00668C30): u32 id, u64 the guid of the first one waiting for it.
[[nodiscard]] std::vector<std::uint8_t> buildNpcTextQuery(std::uint32_t id, std::uint64_t guid);
// CMSG_QUESTGIVER_QUERY_QUEST (0x006D4C10): guid, u32 quest, u8 1.
[[nodiscard]] std::vector<std::uint8_t> buildQuestGiverQueryQuest(std::uint64_t guid, std::uint32_t quest);
// CMSG_QUESTGIVER_COMPLETE_QUEST (0x006D4D40): guid, u32 quest.
[[nodiscard]] std::vector<std::uint8_t> buildQuestGiverCompleteQuest(std::uint64_t guid, std::uint32_t quest);

} // namespace ow::net
