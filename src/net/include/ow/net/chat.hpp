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
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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
inline constexpr std::uint32_t kCommon = 7;    // the Alliance races' own (ChrRaces.dbc BaseLanguage)
inline constexpr std::uint32_t kOrcish = 1;    // the Horde races' own
inline constexpr std::uint32_t kDwarvish = 6, kDarnassian = 2, kTaurahe = 3;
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
    std::string receiverName;        // only when the receiver is neither a player nor a pet
    std::string text;                // the message
    std::uint8_t chatTag = 0;        // bits: 1 AFK, 2 DND, 4 GM, 0x10 DEV (the events' flags; 0x0050BE70)
    std::uint32_t achievementId = 0; // ChatType::Achievement / GuildAchievement only
};

// `gmMessage` is what tells the parser whose packet this is: SMSG_GM_MESSAGECHAT carries the sender's
// name in front of the receiver guid (the client passes that flag to the same reader).
[[nodiscard]] std::expected<ChatMessage, std::string> parseChatMessage(std::span<const std::uint8_t> payload,
                                                                       bool gmMessage = false);

// SMSG_TEXT_EMOTE (0x105), read by FUN_00504070: sender guid, EmotesText.dbc id, the language/emote
// number the sender chose, then a length-prefixed target name. The chat line is built by the client
// out of these fields and EmotesTextData.dbc (ui::formatTextEmote), not sent as text by the server.
struct TextEmote {
    std::uint64_t sender = 0;
    std::uint32_t emoteId = 0;
    std::uint32_t emoteNum = 0; // the second u32; the client calls it the language, the server echoes it
    std::string targetName;
};
[[nodiscard]] std::expected<TextEmote, std::string> parseTextEmote(std::span<const std::uint8_t> payload);

// CMSG_TEXT_EMOTE (0x104), written by CGPlayer_C_DoTextEmote 0x006DD9E0: EmotesText.dbc id, emoteNum (0x004CEB70:
// the file index SoundInterface2_PickKitFile drew from the emote's EmotesTextSound kit for our race and sex, -1
// without one), full target guid (0 when there is no target or it is the player). The server echoes emoteNum in
// SMSG_TEXT_EMOTE.
[[nodiscard]] std::vector<std::uint8_t> buildTextEmote(std::uint32_t emoteId, std::uint32_t emoteNum,
                                                       std::uint64_t target);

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

// The game error the client shows for a chat notice (orig: 0x006E2E90 -> GameError_Show 0x005216F0, its table
// 0x00AC8AF0): 0x2A9 ERR_CHAT_PLAYER_NOT_FOUND_S (0x100) with the name, 0x219 ERR_CHAT_WRONG_FACTION (0xFF),
// 0x2FD error 0x1EF + kind for kinds 0..4; nullopt for 0x32D (the client ignores it) and anything else. `chatLine`
// is the table's display kind: true for a SYSTEM chat line (kind 0), false for UI_ERROR_MESSAGE (kind 2).
struct ChatNoticeError {
    std::string_view key; // the GlobalStrings name
    std::string arg;      // what %s takes; empty for none
    bool chatLine = true;
};
[[nodiscard]] std::optional<ChatNoticeError> chatNoticeError(std::uint32_t opcode,
                                                             std::span<const std::uint8_t> payload);
// What we send, as the *payload* of CMSG_MESSAGECHAT (the opcode is the caller's, as everywhere else -
// putting it in here too made the server read the type as 149).
// `target` is the whisper's recipient **name** and, for ChatType::Channel, the channel name - both as
// a null-terminated string in front of the text, and the client refuses to send a whisper or a
// channel message without one (Script_SendChatMessage).
struct ChatRequest {
    std::uint8_t type = std::to_underlying(ChatType::Say);
    std::uint32_t languageId = language::kCommon;
    std::string target;
    std::string text;
};
[[nodiscard]] std::vector<std::uint8_t> buildChatMessage(const ChatRequest& request);

// True for the types that carry a target/channel name in front of the text.
[[nodiscard]] constexpr bool chatHasTarget(std::uint8_t type) noexcept {
    return type == std::to_underlying(ChatType::Whisper) || type == std::to_underlying(ChatType::Channel);
}

// What a line typed into the chat box asks for. The client's own command table lives in FrameXML;
// ours covers the chat commands, and a slash command it does not know (a `/dance`, `/cast`, ...) is
// refused here - the client sends none of those as chat, its Lua calls DoEmote or CastSpellByName.
struct ChatCommand {
    enum class Kind : std::uint8_t {
        Say,
        Yell,    // "/y text"
        Whisper, // "/w name text" -> target
        Channel, // "/1 text" -> channelIndex, the channel's name filled in by the caller
        Join,    // "/join General" -> target
        Leave,   // "/leave General" -> target
    };
    Kind kind = Kind::Say;
    std::string target;
    std::string text;
    int channelIndex = -1; // Kind::Channel only: which of the channels we joined, 0-based
};
// nullopt for an empty line (nothing to send); `line` may start with a space, as the client's does.
[[nodiscard]] std::optional<ChatCommand> parseChatCommand(std::string_view line);

// A typed line split the way the chat box splits it: the command word ("/y" ... up to the first space; empty for a
// line that does not start with '/') and the rest after that space. Also what a macro's lines are read with.
struct SlashLine {
    std::string_view word, rest;
    // The word is one of `names`, compared whole and without case (ChatFrame.lua's SLASH_YELL1 "/y", SLASH_YELL2 ...).
    [[nodiscard]] bool is(std::initializer_list<std::string_view> names) const noexcept;
};
[[nodiscard]] SlashLine splitSlash(std::string_view line) noexcept;
// Whether `word` is one of the chat box's own commands parseChatCommand reads: say, yell, whisper, a channel number,
// join and leave.
[[nodiscard]] bool isChatCommand(std::string_view word) noexcept;

// The channels of ChatChannels.dbc (3.3.5a), by name and by the id the server looks them up with.
// `owtool dbc dump ChatChannels --csv` is where the ids come from; the client keeps its own copy in
// a channel table and sends the id with the name, so both have to be right.
struct ChannelInfo {
    std::uint32_t id;
    std::string_view name;
};
[[nodiscard]] std::span<const ChannelInfo> channels() noexcept;
[[nodiscard]] std::optional<std::uint32_t> channelId(std::string_view name);

// CMSG_JOIN_CHANNEL (0x097): the id, two zero bytes, the name and the password. The client writes it
// that way (FUN_00507A80) and AzerothCore reads it that way (HandleJoinChannel). The client's writers
// start with PutUInt32(opcode), which becomes the header: it is not part of these payloads.
[[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string> buildJoinChannel(std::string_view name,
                                                                                     std::string_view password = {});
// CMSG_LEAVE_CHANNEL (0x098): the id and the name (FUN_005093F0, HandleLeaveChannel).
[[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string> buildLeaveChannel(std::string_view name);
// CMSG_CHANNEL_LIST (0x09A): just the name. The server answers with SMSG_CHANNEL_LIST if we are on
// the channel and with SMSG_CHANNEL_NOTIFY/NOT_MEMBER if we are not - which is the only way to find
// out, because the server puts every player into the "initial" channels (the ChatChannels.dbc flag
// of that name) without telling anybody.
[[nodiscard]] std::vector<std::uint8_t> buildChannelListQuery(std::string_view name);

// SMSG_CHANNEL_LIST (0x09B): one channel with who is on it (FUN_00505DC0, Channel::List).
struct ChannelMember {
    std::uint64_t guid = 0;
    std::uint8_t flags = 0;
};
struct ChannelList {
    std::uint8_t type = 0;
    std::string name;
    std::uint8_t flags = 0;
    std::vector<ChannelMember> members;
};
[[nodiscard]] std::expected<ChannelList, std::string> parseChannelList(std::span<const std::uint8_t> payload);

// SMSG_CHANNEL_NOTIFY (0x099): a notice about a channel (FUN_0050E120, Channel::MakeNotifyPacket).
struct ChannelNotice {
    enum class Kind : std::uint8_t {
        Joined,        // 0x00 somebody joined: a guid follows
        Left,          // 0x01 somebody left: a guid follows
        YouJoined,     // 0x02 we joined: flags, the channel id and a zero
        YouLeft,       // 0x03 we left: the channel id and whether it is constant
        WrongPassword, // 0x04
        NotMember,     // 0x05 the answer to a list query for a channel we are not on
        NotModerator,  // 0x06
        Other,         // the rest (0x07..0x17): moderation and ownership, not chat
    };
    Kind kind = Kind::Other;
    std::string name;
    std::uint64_t guid = 0;
    std::uint32_t channelId = 0;
    std::uint8_t flags = 0;
};
[[nodiscard]] std::expected<ChannelNotice, std::string> parseChannelNotice(std::span<const std::uint8_t> payload);

// The server writes its chat with the client's own colour markup - "|cff4CFF00AccountAchievements
// |rmodule." - which the client renders and nothing else does. `stripChatCodes` gives back the plain
// text: it drops the escape sequences themselves and everything they hide (a hyperlink's tail or
// its url). That is for the interim chat box; ChatFrame1 renders the colours (T-0329).
[[nodiscard]] std::string stripChatCodes(std::string_view text);

// The type as a name for the log and the HUD's channel labels ("Whisper", "Yell", ...). Unknown
// values come back as "Chat 0x..", never as a guess.
[[nodiscard]] std::string_view chatTypeName(ChatType type);
[[nodiscard]] constexpr std::string_view chatTypeName(std::uint8_t type) noexcept {
    return chatTypeName(static_cast<ChatType>(type));
}

} // namespace ow::net
