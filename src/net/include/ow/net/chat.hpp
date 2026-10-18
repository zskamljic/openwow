#pragma once

// Chat: what we say and what the server says back. Two packets do nearly all of it -
// CMSG_MESSAGECHAT (0x095) out, SMSG_MESSAGECHAT (0x096) in - with SMSG_GM_MESSAGECHAT (0x3B3) the
// same thing for a GM's own chat and SMSG_NOTIFICATION (0x1CB) a bare line of text.
//
// All of it read out of Wow.exe (build 12340) and confirmed against AzerothCore's reader and writer;
// see docs/protocol/chat.md. The client's own reader is FUN_0050BE70 (SMSG_MESSAGECHAT, called with
// gmMessage = 0, and SMSG_GM_MESSAGECHAT with 1), and its writer is Script_SendChatMessage
// (0x0050D170).

#include "ow/net/opcodes.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ow::net {

// The message types, in the 3.3.5a numbering (AzerothCore's ChatMsg, SharedDefines.h:3391).
enum class ChatType : std::uint8_t {
    System = 0x00, // the server's own lines (module announcements, and a lot more)
    Say = 0x01,
    Party = 0x02,
    Raid = 0x03,
    Guild = 0x04,
    Officer = 0x05,
    Yell = 0x06,
    Whisper = 0x07,
    WhisperForeign = 0x08,
    WhisperInform = 0x09,
    Emote = 0x0A,
    TextEmote = 0x0B,
    MonsterSay = 0x0C,
    MonsterParty = 0x0D,
    MonsterYell = 0x0E,
    MonsterWhisper = 0x0F,
    MonsterEmote = 0x10,
    Channel = 0x11,
    ChannelJoin = 0x12,
    ChannelLeave = 0x13,
    ChannelList = 0x14,
    ChannelNotice = 0x15,
    ChannelNoticeUser = 0x16,
    Afk = 0x17,
    Dnd = 0x18,
    Ignored = 0x19,
    Skill = 0x1A,
    Loot = 0x1B,
    Money = 0x1C,
    Opening = 0x1D,
    TradeSkills = 0x1E,
    PetInfo = 0x1F,
    CombatMiscInfo = 0x20,
    CombatXpGain = 0x21,
    CombatHonorGain = 0x22,
    CombatFactionChange = 0x23,
    BgSystemNeutral = 0x24,
    BgSystemAlliance = 0x25,
    BgSystemHorde = 0x26,
    RaidLeader = 0x27,
    RaidWarning = 0x28,
    RaidBossEmote = 0x29,
    RaidBossWhisper = 0x2A,
    Filtered = 0x2B,
    Battleground = 0x2C,
    BattlegroundLeader = 0x2D,
    Restricted = 0x2E,
    Battlenet = 0x2F,
    Achievement = 0x30,
    GuildAchievement = 0x31,
    ArenaPoints = 0x32,
    PartyLeader = 0x33,
    // Not on the wire: SMSG_NOTIFICATION (0x1CB) is a bare line of server text with no type at all,
    // and this is what a Session::ChatLine carries for one. 0xFF is the client's "unknown" marker.
    Notification = 0xFF,
};

namespace language {
inline constexpr std::uint32_t kUniversal = 0; // the client refuses to send it (anti-cheat)
inline constexpr std::uint32_t kCommon = 7;    // what /say and /yell use
inline constexpr std::uint32_t kDwarvish = 6, kOrcish = 1, kDarnassian = 2, kTaurahe = 3;
} // namespace language

// One line of chat, as the server sent it. Which of the optional fields are present depends on
// `type` - that is the layout's whole awkwardness, see parseChatMessage().
struct ChatMessage {
    ChatType type = ChatType::Say;
    std::uint32_t languageId = language::kCommon;
    std::uint64_t sender = 0;
    std::uint32_t flags = 0; // always 0 from the server so far ("some flags" in AzerothCore)
    std::string senderName;  // monster say/whisper inform/battleground/achievement/GM messages
    std::string channelName; // ChatType::Channel
    std::uint64_t receiver = 0;
    std::string receiverName;      // only when the receiver is neither a player nor a pet
    std::string text;               // the message
    std::uint8_t chatTag = 0;       // 1 = the sender has GM rights (the client's "[GM]" marker)
    std::uint32_t achievementId = 0; // ChatType::Achievement / GuildAchievement only
};

// `gmMessage` is what tells the parser whose packet this is: SMSG_GM_MESSAGECHAT carries the sender's
// name in front of the receiver guid (the client passes that flag to the same reader).
[[nodiscard]] std::expected<ChatMessage, std::string> parseChatMessage(std::span<const std::uint8_t> payload,
                                                                      bool gmMessage = false);

// SMSG_NOTIFICATION (0x1CB): one line of server text with no sender and no type.
[[nodiscard]] std::expected<std::string, std::string> parseNotification(std::span<const std::uint8_t> payload);

// The three "your chat did not happen" packets the client acts on, and the error it shows for each.
// A whisper to somebody who does not want one comes back as SMSG_CHAT_PLAYER_NOT_FOUND, which is
// why a refused whisper looks like nothing at all until you handle it (0x006E2E90 in the client).
[[nodiscard]] constexpr bool isChatNotice(std::uint32_t opcode) noexcept {
    return opcode == opcode::SMSG_CHAT_WRONG_FACTION || opcode == opcode::SMSG_CHAT_PLAYER_NOT_FOUND ||
           opcode == opcode::SMSG_CHAT_RESTRICTED;
}
// The text to show, from the opcode and its payload: a name (0x2A9, 0x32D), nothing (0x219) or a
// restriction kind (0x2FD, 0..4: combat, spell, profanity, spamming, dungeon).
[[nodiscard]] std::expected<std::string, std::string> parseChatNotice(std::uint32_t opcode,
                                                                      std::span<const std::uint8_t> payload);

// What we send, as the *payload* of CMSG_MESSAGECHAT (the opcode is the caller's, as everywhere else -
// putting it in here too made the server read the type as 149).
// `target` is the whisper's recipient **name** and, for ChatType::Channel, the channel name - both as
// a null-terminated string in front of the text, and the client refuses to send a whisper or a
// channel message without one (Script_SendChatMessage).
struct ChatRequest {
    std::uint8_t type = static_cast<std::uint8_t>(ChatType::Say);
    std::uint32_t languageId = language::kCommon;
    std::string target;
    std::string text;
};
[[nodiscard]] std::vector<std::uint8_t> buildChatMessage(const ChatRequest& request);

// True for the types that carry a target/channel name in front of the text.
[[nodiscard]] constexpr bool chatHasTarget(std::uint8_t type) noexcept {
    return type == static_cast<std::uint8_t>(ChatType::Whisper) ||
           type == static_cast<std::uint8_t>(ChatType::Channel);
}

// The server writes its chat with the client's own colour markup - "|cff4CFF00AccountAchievements
// |rmodule." - which the client renders and nothing else does. `stripChatCodes` gives back the plain
// text: it drops the escape sequences themselves and everything they hide (a hyperlink's tail or
// its url). The real chat frame (T-0114) renders the colours instead of dropping them.
[[nodiscard]] std::string stripChatCodes(std::string_view text);

// The type as a name for the log and the HUD's channel labels ("Whisper", "Yell", ...). Unknown
// values come back as "Chat 0x..", never as a guess.
[[nodiscard]] std::string_view chatTypeName(ChatType type);
[[nodiscard]] constexpr std::string_view chatTypeName(std::uint8_t type) noexcept {
    return chatTypeName(static_cast<ChatType>(type));
}

} // namespace ow::net