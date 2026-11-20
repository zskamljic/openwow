#include "ow/net/chat.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/strings.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <initializer_list>

namespace ow::net {

namespace {

// Reads a length-prefixed string into `out` (core::ByteReader::sizedString); the returned text is
// the error, empty when it worked.
// The callers propagate this as the owning error type of std::expected.
// NOLINTNEXTLINE(modernize-use-string-view) the error is returned to callers
std::string readInto(core::ByteReader& r, std::string& out) {
    auto s = r.sizedString();
    if (!s) {
        return "truncated chat string";
    }
    out = std::move(*s);
    return {};
}

// Does this receiver bring a name with it? Only the two kinds that have no name of their own - a
// player and a pet - leave the slot out, and an empty guid means there is no receiver at all. This
// is the client's own test (FUN_0050BE70): a non-empty guid whose high dword has a type nibble and
// is not of the kind that comes with no name, which is how a player (a plain number, high dword 0)
// and a pet (0xF1400000) both fall out. AzerothCore writes it as
// `receiverGUID && !IsPlayer() && !IsPet()`.
constexpr std::uint32_t kGuidTypeMask = 0xF0000000u;   // the type nibble in the high dword; players are type 0
constexpr std::uint32_t kNoNameTypeMask = 0xF0F00000u; // narrows the one type that brings no name along
constexpr std::uint32_t kNoNameType = 0xF0400000u;     // that type: pets (high guid 0xF140...)

bool wantsReceiverName(std::uint64_t guid) {
    const auto high = static_cast<std::uint32_t>(guid >> 32);
    if (guid == 0 || high == 0) {
        return false; // nobody, or a player
    }
    return (high & kGuidTypeMask) != 0 && (high & kNoNameTypeMask) != kNoNameType;
}

// --- the layouts that precede the text ---------------------------------------------------------------
//
// The client's reader (FUN_0050BE70's switch) gives the four "speaker" layouts of SMSG_MESSAGECHAT
// their own reads. Each of these returns the error, empty when it worked.

// A receiver guid, plus the name a non-player non-pet receiver brings along.
std::string receiverNameIfAny(core::ByteReader& r, ChatMessage& out) {
    out.receiver = r.getOr<std::uint64_t>(0);
    if (wantsReceiverName(out.receiver)) {
        return readInto(r, out.receiverName);
    }
    return {};
}

// A creature (or Battle.net speaker) that names its sender, then a receiver that may name itself.
std::string namedSenderThenReceiver(core::ByteReader& r, ChatMessage& out) {
    if (auto e = readInto(r, out.senderName); !e.empty()) {
        return e;
    }
    return receiverNameIfAny(r, out);
}

// A whisper from another realm: its sender, then the receiver guid.
std::string foreignWhisperSender(core::ByteReader& r, ChatMessage& out) {
    if (auto e = readInto(r, out.senderName); !e.empty()) {
        return e;
    }
    out.receiver = r.getOr<std::uint64_t>(0);
    return {};
}

// A battleground system line: only the receiver (aware of who is being told) and its name.
std::string bgReceiver(core::ByteReader& r, ChatMessage& out) { return receiverNameIfAny(r, out); }

// The remaining types name no one - except a GM's own chat, which names its sender here, and a
// channel message, which names the channel (a plain null-terminated string, not a sized one: the
// client reads it into a 0x80-byte stack buffer).
std::string gmSenderOrChannelName(core::ByteReader& r, ChatMessage& out, bool gmMessage) {
    if (gmMessage) {
        if (auto e = readInto(r, out.senderName); !e.empty()) {
            return e;
        }
    }
    if (out.type == ChatType::Channel) {
        const auto name = r.cstring();
        if (!name) {
            return "truncated chat channel name";
        }
        out.channelName = *name;
    }
    out.receiver = r.getOr<std::uint64_t>(0);
    return {};
}

} // namespace

std::expected<ChatMessage, std::string> parseChatMessage(std::span<const std::uint8_t> payload, bool gmMessage) {
    core::ByteReader r(payload);
    ChatMessage out;
    const auto type = r.get<std::uint8_t>();
    if (!type) {
        return std::unexpected("truncated chat message");
    }
    out.type = static_cast<ChatType>(*type);
    out.languageId = r.getOr<std::uint32_t>(language::kUniversal);
    out.sender = r.getOr<std::uint64_t>(0);
    out.flags = r.getOr<std::uint32_t>(0);

    // The type decides what comes before the text. Four groups, then the message itself.
    std::string error;
    switch (out.type) {
    case ChatType::MonsterSay:
    case ChatType::MonsterParty:
    case ChatType::MonsterYell:
    case ChatType::MonsterWhisper:
    case ChatType::MonsterEmote:
    case ChatType::RaidBossEmote:
    case ChatType::RaidBossWhisper:
    case ChatType::Battlenet: error = namedSenderThenReceiver(r, out); break;
    case ChatType::WhisperForeign: error = foreignWhisperSender(r, out); break;
    case ChatType::BgSystemNeutral:
    case ChatType::BgSystemAlliance:
    case ChatType::BgSystemHorde: error = bgReceiver(r, out); break;
    case ChatType::Achievement:
    case ChatType::GuildAchievement: out.receiver = r.getOr<std::uint64_t>(0); break;
    default: error = gmSenderOrChannelName(r, out, gmMessage); break;
    }
    if (!error.empty()) {
        return std::unexpected(error);
    }

    if (auto const e = readInto(r, out.text); !e.empty()) {
        return std::unexpected(e);
    }
    out.chatTag = r.getOr<std::uint8_t>(0);
    if (out.type == ChatType::Achievement || out.type == ChatType::GuildAchievement) {
        out.achievementId = r.getOr<std::uint32_t>(0);
    }
    if (!r.ok()) {
        return std::unexpected("truncated chat message");
    }
    return out;
}

std::expected<TextEmote, std::string> parseTextEmote(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    TextEmote out{
        .sender = r.getOr<std::uint64_t>(0),
        .emoteId = r.getOr<std::uint32_t>(0),
        .emoteNum = r.getOr<std::uint32_t>(0),
        .targetName = {},
    };
    if (const auto e = readInto(r, out.targetName); !e.empty()) {
        return std::unexpected("truncated text emote name");
    }
    if (!r.ok()) {
        return std::unexpected("truncated text emote");
    }
    return out;
}

std::vector<std::uint8_t> buildTextEmote(std::uint32_t emoteId, std::uint32_t language, std::uint64_t target) {
    core::ByteWriter w;
    w.put(emoteId).put(language).put(target);
    return std::move(w).data();
}

std::expected<std::string, std::string> parseNotification(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto text = r.cstring();
    if (!text) {
        return std::unexpected("truncated notification");
    }
    return *text;
}

std::string_view chatTypeName(ChatType type) {
    switch (type) {
    case ChatType::System: return "System";
    case ChatType::Say: return "Say";
    case ChatType::Party: return "Party";
    case ChatType::Raid: return "Raid";
    case ChatType::Guild: return "Guild";
    case ChatType::Officer: return "Officer";
    case ChatType::Yell: return "Yell";
    case ChatType::Whisper: return "Whisper";
    case ChatType::WhisperForeign: return "Whisper (other realm)";
    case ChatType::WhisperInform: return "Whisper inform";
    case ChatType::Emote: return "Emote";
    case ChatType::TextEmote: return "Text emote";
    case ChatType::MonsterSay: return "Monster say";
    case ChatType::MonsterParty: return "Monster party";
    case ChatType::MonsterYell: return "Monster yell";
    case ChatType::MonsterWhisper: return "Monster whisper";
    case ChatType::MonsterEmote: return "Monster emote";
    case ChatType::Channel: return "Channel";
    case ChatType::ChannelJoin: return "Joined channel";
    case ChatType::ChannelLeave: return "Left channel";
    case ChatType::ChannelList: return "Channel list";
    case ChatType::ChannelNotice:
    case ChatType::ChannelNoticeUser: return "Channel notice";
    case ChatType::Afk: return "AFK";
    case ChatType::Dnd: return "DND";
    case ChatType::Ignored: return "Ignored";
    case ChatType::Skill: return "Skill";
    case ChatType::Loot: return "Loot";
    case ChatType::Money: return "Money";
    case ChatType::Opening: return "Opening";
    case ChatType::TradeSkills: return "Trade skills";
    case ChatType::PetInfo: return "Pet info";
    case ChatType::CombatMiscInfo: return "Combat";
    case ChatType::CombatXpGain: return "Experience";
    case ChatType::CombatHonorGain: return "Honor";
    case ChatType::CombatFactionChange: return "Faction";
    case ChatType::BgSystemNeutral: return "Battleground";
    case ChatType::BgSystemAlliance: return "Battleground (Alliance)";
    case ChatType::BgSystemHorde: return "Battleground (Horde)";
    case ChatType::RaidLeader: return "Raid leader";
    case ChatType::RaidWarning: return "Raid warning";
    case ChatType::RaidBossEmote: return "Raid boss emote";
    case ChatType::RaidBossWhisper: return "Raid boss whisper";
    case ChatType::Filtered: return "Filtered";
    case ChatType::Battleground: return "Battleground";
    case ChatType::BattlegroundLeader: return "Battleground leader";
    case ChatType::Restricted: return "Restricted";
    case ChatType::Battlenet: return "Battle.net";
    case ChatType::Achievement: return "Achievement";
    case ChatType::GuildAchievement: return "Guild achievement";
    case ChatType::ArenaPoints: return "Arena points";
    case ChatType::PartyLeader: return "Party leader";
    case ChatType::Notification: return "Notification";
    }
    return "Chat";
}

std::expected<std::string, std::string> parseChatNotice(std::uint32_t opcode, std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    switch (opcode) {
    case opcode::SMSG_CHAT_PLAYER_NOT_FOUND:
    case opcode::SMSG_CHAT_PLAYER_AMBIGUOUS: {
        const auto name = r.cstring();
        if (!name) {
            return std::unexpected("truncated chat notice");
        }
        // The client shows its own ERR_PLAYER_NOT_FOUND (0x100) / ERR_PLAYER_AMBIGUOUS (0x101)
        // boxes with the name in them; a line of text is the same thing for us.
        return opcode == opcode::SMSG_CHAT_PLAYER_NOT_FOUND ? "Player " + *name + " not found."
                                                            : "Player name " + *name + " is ambiguous.";
    }
    case opcode::SMSG_CHAT_WRONG_FACTION: return std::string{"You cannot whisper across factions."};
    case opcode::SMSG_CHAT_RESTRICTED: {
        const auto kind = r.get<std::uint8_t>();
        if (!kind) {
            return std::unexpected("truncated chat restriction");
        }
        switch (*kind) {
        case 0: return std::string{"You cannot chat while in combat."};
        case 1: return std::string{"You cannot use that while silenced."};
        case 2: return std::string{"Your message was blocked by the profanity filter."};
        case 3: return std::string{"You are sending messages too quickly."};
        case 4: return std::string{"You cannot chat in a dungeon."};
        default: return std::format("Chat is restricted ({}).", *kind);
        }
    }
    default: return std::unexpected(std::format("not a chat notice: {:#x}", opcode));
    }
}

std::optional<ChatNoticeError> chatNoticeError(std::uint32_t opcode, std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    switch (opcode) {
    case opcode::SMSG_CHAT_PLAYER_NOT_FOUND: {
        auto name = r.cstring();
        if (!name) {
            return std::nullopt;
        }
        return ChatNoticeError{.key = "ERR_CHAT_PLAYER_NOT_FOUND_S", .arg = std::move(*name), .chatLine = true};
    }
    case opcode::SMSG_CHAT_WRONG_FACTION:
        return ChatNoticeError{.key = "ERR_CHAT_WRONG_FACTION", .arg = {}, .chatLine = true};
    case opcode::SMSG_CHAT_RESTRICTED: {
        // Error 0x1EF + kind, whatever errors follow ERR_CHAT_RESTRICTED in the table (dumped from 0x00AC8AF0).
        struct Entry {
            std::string_view key;
            bool chatLine;
        };
        static constexpr auto kErrors = std::to_array<Entry>({
            {.key = "ERR_CHAT_RESTRICTED", .chatLine = true},
            {.key = "ERR_CHAT_THROTTLED", .chatLine = true},
            {.key = "ERR_MAIL_REACHED_CAP", .chatLine = false},
            {.key = "ERR_INVALID_RAID_TARGET", .chatLine = false},
            {.key = "ERR_RAID_LEADER_READY_CHECK_START_S", .chatLine = true},
        });
        const auto kind = r.get<std::uint8_t>();
        if (!kind || *kind >= kErrors.size()) {
            return std::nullopt;
        }
        const auto& error = kErrors[*kind];
        return ChatNoticeError{.key = error.key, .arg = {}, .chatLine = error.chatLine};
    }
    default: return std::nullopt;
    }
}

std::vector<std::uint8_t> buildChatMessage(const ChatRequest& request) {
    core::ByteWriter w;
    w.put(std::uint32_t{request.type});
    w.put(request.languageId);
    if (chatHasTarget(request.type)) {
        w.cstring(request.target);
    }
    w.cstring(request.text);
    return std::move(w).data();
}

namespace {

// ChatChannels.dbc, 3.3.5a: (id, name). Only the six constant channels are in the client's DBC.
constexpr std::array kChannels = std::to_array<ChannelInfo>({
    {.id = 1, .name = "General"},
    {.id = 2, .name = "Trade"},
    {.id = 22, .name = "LocalDefense"},
    {.id = 23, .name = "WorldDefense"},
    {.id = 25, .name = "GuildRecruitment"},
    {.id = 26, .name = "LookingForGroup"},
});

// The channel a name means, matched the way the client's own lookup does: the whole name against the
// DBC's shortcut ("General"), ignoring case (0x0076EA40 with no length limit, in ClientServices_SendJoinChannel
// and ClientServices_SendLeaveChannel). Anything else - a prefix, an empty name - is no constant channel
// (T-0267); the client would take it for a custom channel, which we do not join.
std::optional<std::uint32_t> findChannelId(std::string_view name) {
    for (const auto& channel : kChannels) {
        if (core::iequals(channel.name, name)) {
            return channel.id;
        }
    }
    return std::nullopt;
}

} // namespace

std::span<const ChannelInfo> channels() noexcept { return kChannels; }

std::optional<std::uint32_t> channelId(std::string_view name) { return findChannelId(name); }

std::expected<std::vector<std::uint8_t>, std::string> buildJoinChannel(std::string_view name,
                                                                       std::string_view password) {
    // A ChatChannels.dbc channel goes with its id, any other name (a custom channel) with 0: the client's writer
    // starts the id at 0 and only fills it from the row whose name matches (0x00507A80, T-0329).
    if (name.empty()) {
        return std::unexpected(std::string("no channel name"));
    }
    core::ByteWriter w;
    w.put(findChannelId(name).value_or(0));
    w.put(std::uint8_t{0}); // the client writes two zero bytes here (FUN_0047AFE0 twice)
    w.put(std::uint8_t{0});
    w.cstring(name);
    w.cstring(password);
    return std::move(w).data();
}

std::expected<std::vector<std::uint8_t>, std::string> buildLeaveChannel(std::string_view name) {
    // The id is the slot's (+0x94: the ChatChannels id it was joined with, 0 for a custom channel; 0x005093F0).
    if (name.empty()) {
        return std::unexpected(std::string("no channel name"));
    }
    core::ByteWriter w;
    w.put(findChannelId(name).value_or(0));
    w.cstring(name);
    return std::move(w).data();
}

std::vector<std::uint8_t> buildChannelListQuery(std::string_view name) {
    core::ByteWriter w;
    w.cstring(name);
    return std::move(w).data();
}

std::expected<ChannelList, std::string> parseChannelList(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    ChannelList out;
    const auto type = r.get<std::uint8_t>();
    if (!type) {
        return std::unexpected("truncated channel list");
    }
    out.type = *type;
    const auto name = r.cstring();
    if (!name) {
        return std::unexpected("truncated channel list");
    }
    out.name = *name;
    const auto flags = r.get<std::uint8_t>();
    const auto count = r.get<std::uint32_t>();
    if (!flags || !count) {
        return std::unexpected("truncated channel list");
    }
    out.flags = *flags;
    // Bound by what is left, not by the count: a count that does not fit is a broken packet, and
    // the members are only names anyway (the AGENTS lesson about loop counts).
    const auto available = r.remaining() / 9;
    const auto n = std::min<std::size_t>(*count, available);
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto guid = r.get<std::uint64_t>();
        const auto memberFlags = r.get<std::uint8_t>();
        if (!guid || !memberFlags) {
            return std::unexpected("truncated channel member");
        }
        out.members.push_back({.guid = *guid, .flags = *memberFlags});
    }
    return out;
}

std::expected<ChannelNotice, std::string> parseChannelNotice(std::span<const std::uint8_t> payload) {
    core::ByteReader r(payload);
    const auto kind = r.get<std::uint8_t>();
    if (!kind) {
        return std::unexpected("truncated channel notice");
    }
    const auto name = r.cstring();
    if (!name) {
        return std::unexpected("truncated channel notice");
    }
    ChannelNotice out;
    out.name = *name;
    switch (*kind) {
    case 0x00:
    case 0x01: {
        out.kind = *kind == 0x00 ? ChannelNotice::Kind::Joined : ChannelNotice::Kind::Left;
        // The notice is about a member: the reader (FUN_0050E120) takes the guid, so a packet
        // without one is a broken packet, not "we joined a channel nobody joined".
        const auto guid = r.get<std::uint64_t>();
        if (!guid) {
            return std::unexpected("truncated channel notice");
        }
        out.guid = *guid;
        break;
    }
    case 0x02: {
        out.kind = ChannelNotice::Kind::YouJoined;
        const auto flags = r.get<std::uint8_t>();
        const auto channelId = r.get<std::uint32_t>();
        if (!flags || !channelId) {
            return std::unexpected("truncated channel notice");
        }
        out.flags = *flags;
        out.channelId = *channelId;
        break;
    }
    case 0x03: {
        out.kind = ChannelNotice::Kind::YouLeft;
        const auto channelId = r.get<std::uint32_t>();
        if (!channelId) {
            return std::unexpected("truncated channel notice");
        }
        out.channelId = *channelId;
        break;
    }
    case 0x04: out.kind = ChannelNotice::Kind::WrongPassword; break;
    case 0x05: out.kind = ChannelNotice::Kind::NotMember; break;
    case 0x06: out.kind = ChannelNotice::Kind::NotModerator; break;
    default:
        out.kind = ChannelNotice::Kind::Other; // moderation, ownership, bans
        break;
    }
    return out;
}

// The client's colour markup, as the server writes it (Chat.cpp's ChatHandler::SendSysMessage and
// friends). A code is '|' plus one character, and '|c' is the only one with eight hex digits after
// it. A hyperlink is "|H<url>|h<text>|h": the url is dropped and the text kept, the way the client
// shows it, and "|T<text>|t<url>" (the server's item links) the other way round.
namespace {

// The chat box's command words (ChatFrame.lua's SLASH_SAY1.., SLASH_YELL1.., ...).
constexpr std::initializer_list<std::string_view> kSay{"/s", "/say"};
constexpr std::initializer_list<std::string_view> kYell{"/y", "/yell", "/sh", "/shout"};
constexpr std::initializer_list<std::string_view> kWhisper{"/w", "/whisper", "/t", "/tell", "/send"};
constexpr std::initializer_list<std::string_view> kJoin{"/join", "/channel", "/chan"};
constexpr std::initializer_list<std::string_view> kLeave{"/leave", "/chatleave"};

// "/1".."/9": a message to the channel joined in that place.
bool isChannelNumber(std::string_view word) { return word.size() == 2 && word[1] >= '1' && word[1] <= '9'; }

} // namespace

SlashLine splitSlash(std::string_view line) noexcept {
    const auto space = line.find(' ');
    const auto word = line.starts_with('/') ? line.substr(0, space) : std::string_view{};
    const auto rest = space == std::string_view::npos ? std::string_view{} : line.substr(space + 1);
    return {.word = word, .rest = rest};
}

bool SlashLine::is(std::initializer_list<std::string_view> names) const noexcept {
    return std::ranges::any_of(names, [&](std::string_view name) { return core::iequals(word, name); });
}

bool isChatCommand(std::string_view word) noexcept {
    const SlashLine line{.word = word, .rest = {}};
    return line.is(kSay) || line.is(kYell) || line.is(kWhisper) || line.is(kJoin) || line.is(kLeave) ||
           isChannelNumber(word);
}

// What a typed line means. The client's own command table (its slash commands live in Lua) maps
// "/y", "/w", "/1".."/4" and "/join" the same way; everything else is a say, so a server command
// like ".tele" and an emote like "/dance" need nothing here.
std::optional<ChatCommand> parseChatCommand(std::string_view line) {
    if (!line.empty() && line.front() == ' ') {
        line.remove_prefix(1); // the client's own leading space
    }
    if (line.empty()) {
        return std::nullopt;
    }

    ChatCommand out;
    // A line without a command word is said.
    const auto slash = splitSlash(line);
    const auto [word, rest] = slash;
    const auto is = [&](std::initializer_list<std::string_view> names) { return slash.is(names); };
    if (is(kYell)) {
        out.kind = ChatCommand::Kind::Yell;
        out.text = std::string(rest);
    } else if (is(kWhisper)) {
        const auto nameEnd = rest.find(' ');
        if (nameEnd == std::string_view::npos || nameEnd == 0) {
            return std::nullopt; // no name or no text
        }
        out.kind = ChatCommand::Kind::Whisper;
        out.target = std::string(rest.substr(0, nameEnd));
        out.text = std::string(rest.substr(nameEnd + 1));
    } else if (isChannelNumber(word)) {
        out.kind = ChatCommand::Kind::Channel;
        out.channelIndex = word[1] - '1';
        out.text = std::string(rest);
    } else if (is(kJoin)) {
        out.kind = ChatCommand::Kind::Join;
        out.target = std::string(rest);
    } else if (is(kLeave)) {
        out.kind = ChatCommand::Kind::Leave;
        out.target = std::string(rest);
    } else if (is(kSay)) {
        out.kind = ChatCommand::Kind::Say;
        out.text = std::string(rest);
    } else if (!word.empty()) {
        return std::nullopt; // a slash command that is not chat (/dance, /cast, ...): never said as text
    } else {
        out.kind = ChatCommand::Kind::Say;
        out.text = std::string(line);
    }
    if (out.text.empty() && (out.kind == ChatCommand::Kind::Say || out.kind == ChatCommand::Kind::Yell ||
                             out.kind == ChatCommand::Kind::Channel)) {
        return std::nullopt; // the client refuses to send an empty message
    }
    if (out.target.empty() && (out.kind == ChatCommand::Kind::Whisper || out.kind == ChatCommand::Kind::Join ||
                               out.kind == ChatCommand::Kind::Leave)) {
        return std::nullopt;
    }
    return out;
}

std::string stripChatCodes(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool hidden = false; // inside the hidden half of a hyperlink
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '|') {
            if (!hidden) {
                out += text[i];
            }
            continue;
        }
        if (i + 1 >= text.size()) {
            break; // a trailing '|' is just a '|'
        }
        switch (const char code = text[i + 1]; code) {
        case 'c': {
            // |cAARRGGBB: the bar, the 'c' and eight hex digits. The client's own remover matches
            // "|c%x%x%x%x%x%x%x%x" in Lua, so a bar code without eight hex digits stays literal.
            const auto hex8 = i + 9 < text.size() &&
                              std::all_of(text.substr(i + 2, 8).begin(), text.substr(i + 2, 8).end(),
                                          [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
            if (hex8) {
                i += 9;
            } else {
                out += text[i];
            }
            break;
        }
        case 'T': // |T: the text of an item link, which is shown
            hidden = false;
            i += 1;
            break;
        case 't': // |t: and then its url, which is not
        case 'H': // |H: a hyperlink's url, which is not
            hidden = true;
            i += 1;
            break;
        case 'h': // |h alternates: close the url, show the text, close it again
            hidden = !hidden;
            i += 1;
            break;
        case 'r':
        case 'n':
        case 'm':
        case '1':
        case '2':
        case '3':
        case '4':
        case 'x':
        case 'y':
        case 'u': i += 1; break;
        default:
            out += text[i]; // not a code we know: leave the bar alone
            break;
        }
        if (i >= text.size()) {
            break;
        }
    }
    return out;
}
} // namespace ow::net
