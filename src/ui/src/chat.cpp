/// @file chat.cpp
/// The chat state and the events of a chat line (T-0329; docs/re/chat-frame.md). The tables are the client's,
/// dumped from Wow.exe 12340 at the addresses named.

#include "ow/ui/chat.hpp"

#include "ow/core/strings.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <format>
#include <string>

namespace ow::ui {

namespace {

struct TypeDefault {
    std::string_view name;
    std::uint8_t r, g, b;
};
// orig: 0x009FA558, 62 entries of 0x4C (the name inline, then r, g, b; the colour /255, 0x00A45564).
constexpr auto kTypeDefaults = std::to_array<TypeDefault>({
    {.name = "SYSTEM", .r = 255, .g = 255, .b = 0},
    {.name = "SAY", .r = 255, .g = 255, .b = 255},
    {.name = "PARTY", .r = 170, .g = 170, .b = 255},
    {.name = "RAID", .r = 255, .g = 127, .b = 0},
    {.name = "GUILD", .r = 64, .g = 255, .b = 64},
    {.name = "OFFICER", .r = 64, .g = 192, .b = 64},
    {.name = "YELL", .r = 255, .g = 64, .b = 64},
    {.name = "WHISPER", .r = 255, .g = 128, .b = 255},
    {.name = "WHISPER_FOREIGN", .r = 255, .g = 128, .b = 255},
    {.name = "WHISPER_INFORM", .r = 255, .g = 128, .b = 255},
    {.name = "EMOTE", .r = 255, .g = 128, .b = 64},
    {.name = "TEXT_EMOTE", .r = 255, .g = 128, .b = 64},
    {.name = "MONSTER_SAY", .r = 255, .g = 255, .b = 159},
    {.name = "MONSTER_PARTY", .r = 170, .g = 170, .b = 255},
    {.name = "MONSTER_YELL", .r = 255, .g = 64, .b = 64},
    {.name = "MONSTER_WHISPER", .r = 255, .g = 181, .b = 235},
    {.name = "MONSTER_EMOTE", .r = 255, .g = 128, .b = 64},
    {.name = "CHANNEL", .r = 255, .g = 192, .b = 192},
    {.name = "CHANNEL_JOIN", .r = 192, .g = 128, .b = 128},
    {.name = "CHANNEL_LEAVE", .r = 192, .g = 128, .b = 128},
    {.name = "CHANNEL_LIST", .r = 192, .g = 128, .b = 128},
    {.name = "CHANNEL_NOTICE", .r = 192, .g = 192, .b = 192},
    {.name = "CHANNEL_NOTICE_USER", .r = 192, .g = 192, .b = 192},
    {.name = "AFK", .r = 255, .g = 128, .b = 255},
    {.name = "DND", .r = 255, .g = 128, .b = 255},
    {.name = "IGNORED", .r = 255, .g = 0, .b = 0},
    {.name = "SKILL", .r = 85, .g = 85, .b = 255},
    {.name = "LOOT", .r = 0, .g = 170, .b = 0},
    {.name = "MONEY", .r = 255, .g = 255, .b = 0},
    {.name = "OPENING", .r = 128, .g = 128, .b = 255},
    {.name = "TRADESKILLS", .r = 255, .g = 255, .b = 255},
    {.name = "PET_INFO", .r = 128, .g = 128, .b = 255},
    {.name = "COMBAT_MISC_INFO", .r = 128, .g = 128, .b = 255},
    {.name = "COMBAT_XP_GAIN", .r = 111, .g = 111, .b = 255},
    {.name = "COMBAT_HONOR_GAIN", .r = 224, .g = 202, .b = 10},
    {.name = "COMBAT_FACTION_CHANGE", .r = 128, .g = 128, .b = 255},
    {.name = "BG_SYSTEM_NEUTRAL", .r = 255, .g = 120, .b = 10},
    {.name = "BG_SYSTEM_ALLIANCE", .r = 0, .g = 174, .b = 239},
    {.name = "BG_SYSTEM_HORDE", .r = 255, .g = 0, .b = 0},
    {.name = "RAID_LEADER", .r = 255, .g = 72, .b = 9},
    {.name = "RAID_WARNING", .r = 255, .g = 72, .b = 0},
    {.name = "RAID_BOSS_EMOTE", .r = 255, .g = 221, .b = 0},
    {.name = "RAID_BOSS_WHISPER", .r = 255, .g = 221, .b = 0},
    {.name = "FILTERED", .r = 255, .g = 0, .b = 0},
    {.name = "BATTLEGROUND", .r = 255, .g = 127, .b = 0},
    {.name = "BATTLEGROUND_LEADER", .r = 255, .g = 219, .b = 183},
    {.name = "RESTRICTED", .r = 255, .g = 0, .b = 0},
    {.name = "BATTLENET", .r = 255, .g = 255, .b = 255},
    {.name = "ACHIEVEMENT", .r = 255, .g = 255, .b = 0},
    {.name = "GUILD_ACHIEVEMENT", .r = 64, .g = 255, .b = 64},
    {.name = "ARENA_POINTS", .r = 255, .g = 255, .b = 255},
    {.name = "PARTY_LEADER", .r = 118, .g = 200, .b = 255},
    {.name = "TARGETICONS", .r = 255, .g = 255, .b = 0},
    {.name = "BN_WHISPER", .r = 0, .g = 255, .b = 246},
    {.name = "BN_WHISPER_INFORM", .r = 0, .g = 255, .b = 246},
    {.name = "BN_CONVERSATION", .r = 0, .g = 177, .b = 240},
    {.name = "BN_CONVERSATION_NOTICE", .r = 0, .g = 177, .b = 240},
    {.name = "BN_CONVERSATION_LIST", .r = 0, .g = 177, .b = 240},
    {.name = "BN_INLINE_TOAST_ALERT", .r = 130, .g = 197, .b = 255},
    {.name = "BN_INLINE_TOAST_BROADCAST", .r = 130, .g = 197, .b = 255},
    {.name = "BN_INLINE_TOAST_BROADCAST_INFORM", .r = 130, .g = 197, .b = 255},
    {.name = "BN_INLINE_TOAST_CONVERSATION", .r = 130, .g = 197, .b = 255},
});
constexpr std::size_t kChannelType = 17; // CHANNEL: CHANNEL1..10 start with its colour (0x00B74C34)

// orig: 0x009FB7C0, 0xC each: the name, then 1 when window 1 shows it once reset (ResetChatWindows 0x00501F00).
constexpr std::array<std::string_view, kChatMessageGroups> kMessageGroups{
    "SYSTEM",
    "SYSTEM_NOMENU",
    "SAY",
    "EMOTE",
    "YELL",
    "WHISPER",
    "PARTY",
    "PARTY_LEADER",
    "RAID",
    "RAID_LEADER",
    "RAID_WARNING",
    "BATTLEGROUND",
    "BATTLEGROUND_LEADER",
    "GUILD",
    "OFFICER",
    "MONSTER_SAY",
    "MONSTER_YELL",
    "MONSTER_EMOTE",
    "MONSTER_WHISPER",
    "MONSTER_BOSS_EMOTE",
    "MONSTER_BOSS_WHISPER",
    "ERRORS",
    "AFK",
    "DND",
    "IGNORED",
    "BG_HORDE",
    "BG_ALLIANCE",
    "BG_NEUTRAL",
    "COMBAT_FACTION_CHANGE",
    "SKILL",
    "LOOT",
    "MONEY",
    "CHANNEL",
    "ACHIEVEMENT",
    "GUILD_ACHIEVEMENT",
    "TARGETICONS",
    "BN_WHISPER",
    "BN_WHISPER_INFORM",
    "BN_CONVERSATION",
    "BN_INLINE_TOAST_ALERT",
    "OPENING",
    "TRADESKILLS",
    "PET_INFO",
    "COMBAT_XP_GAIN",
    "COMBAT_HONOR_GAIN",
    "COMBAT_MISC_INFO",
};

// orig: the event ids 0x009FBE80[type] through the name table 0x00C24EB0; "" where the client's id has no name.
constexpr std::array<std::string_view, 62> kEventTypes{
    "SYSTEM",
    "SAY",
    "PARTY",
    "RAID",
    "GUILD",
    "OFFICER",
    "YELL",
    "WHISPER",
    "WHISPER", // WHISPER_FOREIGN fires WHISPER (and its reader makes it one)
    "WHISPER_INFORM",
    "EMOTE",
    "TEXT_EMOTE",
    "MONSTER_SAY",
    "MONSTER_PARTY",
    "MONSTER_YELL",
    "MONSTER_WHISPER",
    "MONSTER_EMOTE",
    "CHANNEL",
    "CHANNEL_JOIN",
    "CHANNEL_LEAVE",
    "CHANNEL_LIST",
    "CHANNEL_NOTICE",
    "CHANNEL_NOTICE_USER",
    "AFK",
    "DND",
    "IGNORED",
    "SKILL",
    "LOOT",
    "MONEY",
    "OPENING",
    "TRADESKILLS",
    "PET_INFO",
    "COMBAT_MISC_INFO",
    "COMBAT_XP_GAIN",
    "COMBAT_HONOR_GAIN",
    "COMBAT_FACTION_CHANGE",
    "BG_SYSTEM_NEUTRAL",
    "BG_SYSTEM_ALLIANCE",
    "BG_SYSTEM_HORDE",
    "RAID_LEADER",
    "RAID_WARNING",
    "RAID_BOSS_EMOTE",
    "RAID_BOSS_WHISPER",
    "FILTERED",
    "BATTLEGROUND",
    "BATTLEGROUND_LEADER",
    "RESTRICTED",
    "", // BATTLENET: the client's id 0xED has no name
    "ACHIEVEMENT",
    "GUILD_ACHIEVEMENT",
    "", // ARENA_POINTS: id 0x292, no name
    "PARTY_LEADER",
    "TARGETICONS",
    "BN_WHISPER",
    "BN_WHISPER_INFORM",
    "BN_CONVERSATION",
    "BN_CONVERSATION_NOTICE",
    "BN_CONVERSATION_LIST",
    "BN_INLINE_TOAST_ALERT",
    "BN_INLINE_TOAST_BROADCAST",
    "BN_INLINE_TOAST_BROADCAST_INFORM",
    "BN_INLINE_TOAST_CONVERSATION",
};

// The chat types (net::ChatType values) this code names.
constexpr std::uint8_t kSystem = 0x00, kSay = 0x01, kYell = 0x06, kWhisper = 0x07, kWhisperForeign = 0x08,
                       kEmote = 0x0A, kMonsterEmote = 0x10, kChannelNotice = 0x15, kRaidBossEmote = 0x29;

// A player's guid as the client tells one apart (orig: (hi & 0xF0000000) == 0 and not empty).
bool isPlayerGuid(std::uint64_t guid) { return guid != 0 && (guid >> 60) == 0; }

} // namespace

// The client's formatter (0x0076F0A0) over arguments already made text: %s, %d, %i and %u take the next one (or the
// n-th for %n$s), %% is a percent sign. A missing argument is empty.
// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per client format specifier, in its order
std::string fillFormat(std::string_view format, std::span<const std::string> args) {
    std::string out;
    out.reserve(format.size());
    std::size_t next = 0;
    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%' || i + 1 >= format.size()) {
            out += format[i];
            continue;
        }
        std::size_t j = i + 1;
        if (format[j] == '%') {
            out += '%';
            i = j;
            continue;
        }
        // A position: digits and '$' (%0$s, or one past the arguments, gives nothing).
        std::size_t position = 0;
        std::size_t k = j;
        while (k < format.size() && format[k] >= '0' && format[k] <= '9' && position <= args.size()) {
            position = (position * 10) + static_cast<std::size_t>(format[k] - '0');
            ++k;
        }
        const bool positional = k > j && k < format.size() && format[k] == '$';
        std::size_t which = next;
        if (positional) {
            which = position == 0 ? args.size() : position - 1;
            j = k + 1;
        }
        // A float's precision ("%.1f" in the Refer-A-Friend line) is part of the format, not an argument;
        // the argument is already the text the client's vsnprintf would have produced.
        std::size_t spec = j;
        if (spec < format.size() && format[spec] == '.') {
            ++spec;
            while (spec < format.size() && std::isdigit(static_cast<unsigned char>(format[spec])) != 0) {
                ++spec;
            }
        }
        if (spec < format.size() && (spec != j || format[spec] == 'f' || format[spec] == 'F') &&
            (format[spec] == 'f' || format[spec] == 'F')) {
            if (which < args.size()) {
                out += args[which];
            }
            if (!positional) {
                ++next;
            }
            i = spec;
            continue;
        }
        if (j < format.size() && (format[j] == 's' || format[j] == 'd' || format[j] == 'i' || format[j] == 'u')) {
            if (which < args.size()) {
                out += args[which];
            }
            if (!positional) {
                ++next;
            }
            i = j;
            continue;
        }
        out += format[i];
    }
    return out;
}
// NOLINTEND(readability-function-cognitive-complexity)

namespace {

// The flags string from the chat tag (orig: the reader 0x0050BE70, for the ordinary types only: not the monster,
// boss, battleground, Battle.net and achievement types).
std::string_view tagFlags(std::uint8_t type, std::uint8_t chatTag) {
    const bool special = (type >= 0x0C && type <= 0x10) || type == 0x29 || type == 0x2A || type == 0x2F ||
                         (type >= 0x24 && type <= 0x26) || type == 0x30 || type == 0x31;
    if (special) {
        return {};
    }
    if ((chatTag & 0x10) != 0) {
        return "DEV";
    }
    if ((chatTag & 0x04) != 0) {
        return "GM";
    }
    if ((chatTag & 0x02) != 0) {
        return "DND";
    }
    return (chatTag & 0x01) != 0 ? "AFK" : "";
}

// A name the packet carried, else a player's from the name cache.
std::string nameOf(const GameWorld& world, const std::string& carried, std::uint64_t guid) {
    if (carried.empty() && isPlayerGuid(guid)) {
        return std::string(world.playerName(guid));
    }
    return carried;
}

// The channel's four arguments and its string: "N. name" from the channel table when it has the name (or the
// slot the notice carried), else the name alone.
struct ChannelArgs {
    std::string text, name;
    double zoneId = 0.0;
    double number = 0.0;
    double instance = 0.0;
};
ChannelArgs channelArgs(const GameWorld& world, const ChatLineView& line) {
    ChannelArgs out;
    if (line.channelName.empty()) {
        return out;
    }
    out.text = line.channelName;
    std::optional<ChatChannelView> slot = line.channel;
    if (!slot) {
        for (const auto& c : world.chatChannels()) {
            if (c.number != 0 && core::iequals(c.name, line.channelName)) {
                slot = c;
                break;
            }
        }
    }
    if (slot && slot->number != 0) {
        out.text = std::format("{}. {}", slot->number, slot->name);
        out.zoneId = slot->zoneId;
        out.number = slot->number;
        out.name = slot->name;
        out.instance = slot->instance;
    }
    return out;
}

} // namespace

std::string_view chatMessageGroup(std::size_t index) {
    return index < kMessageGroups.size() ? kMessageGroups[index] : std::string_view{};
}

std::optional<std::size_t> chatMessageGroupIndex(std::string_view name) {
    for (std::size_t i = 0; i < kMessageGroups.size(); ++i) {
        if (core::iequals(kMessageGroups[i], name)) {
            return i;
        }
    }
    return std::nullopt;
}

std::string chatEventName(std::uint8_t type) {
    if (type >= kEventTypes.size() || kEventTypes[type].empty()) {
        return {};
    }
    return std::format("CHAT_MSG_{}", kEventTypes[type]);
}

// orig: 0x004FBB20.
std::optional<std::uint8_t> sendableChatType(std::string_view name) {
    struct Named {
        std::string_view name;
        std::uint8_t type;
    };
    static constexpr auto kTypes = std::to_array<Named>({
        {.name = "SAY", .type = 0x01},
        {.name = "PARTY", .type = 0x02},
        {.name = "RAID", .type = 0x03},
        {.name = "GUILD", .type = 0x04},
        {.name = "OFFICER", .type = 0x05},
        {.name = "YELL", .type = 0x06},
        {.name = "WHISPER", .type = 0x07},
        {.name = "EMOTE", .type = 0x0A},
        {.name = "CHANNEL", .type = 0x11},
        {.name = "AFK", .type = 0x17},
        {.name = "DND", .type = 0x18},
        {.name = "RAID_WARNING", .type = 0x28},
        {.name = "BATTLEGROUND", .type = 0x2C},
        {.name = "BN", .type = 0x2F},
        {.name = "BN_WHISPER", .type = 0x35},
        {.name = "BN_WHISPER_INFORM", .type = 0x36},
        {.name = "BN_CONVERSATION", .type = 0x37},
    });
    for (const auto& t : kTypes) {
        if (core::iequals(t.name, name)) {
            return t.type;
        }
    }
    return std::nullopt;
}

ChatState::ChatState() {
    types.reserve(kTypeDefaults.size() + 10);
    for (std::size_t i = 0; i < kTypeDefaults.size(); ++i) {
        types.push_back({.name = std::string(kTypeDefaults[i].name), .color = defaultColor(i)});
    }
    for (int n = 1; n <= 10; ++n) {
        types.push_back({.name = std::format("CHANNEL{}", n), .color = defaultColor(kChannelType)});
    }
    // orig: 0x0050EDD0 without a chat-cache.txt.
    windows[0].shown = true;
    windows[0].docked = 1;
    for (std::size_t g = 0; g < 40; ++g) {
        windows[0].messages.set(g);
    }
    windows[1].shown = true;
    windows[1].docked = 2;
    for (std::size_t g = 40; g < kChatMessageGroups; ++g) {
        windows[1].messages.set(g);
    }
}

glm::vec3 ChatState::defaultColor(std::size_t index) {
    const auto& d = kTypeDefaults[index < kTypeDefaults.size() ? index : kChannelType];
    return glm::vec3(d.r, d.g, d.b) / 255.0f;
}

ChatTypeInfo* ChatState::type(std::string_view name) {
    const auto it = std::ranges::find_if(types, [&](const ChatTypeInfo& t) { return core::iequals(t.name, name); });
    return it != types.end() ? &*it : nullptr;
}

void ChatState::colorEvents(const ChatTypeInfo& type, std::vector<Event>& out) {
    out.push_back({
        .name = "UPDATE_CHAT_COLOR",
        .args =
            {
                type.name,
                double{type.color.r},
                double{type.color.g},
                double{type.color.b},
            },
    });
    // "%s%b": the client's boolean argument, which the original's handlers see as false/true.
    out.push_back({.name = "UPDATE_CHAT_COLOR_NAME_BY_CLASS", .args = {type.name, type.colorNameByClass}});
}

std::vector<ChatState::Event> ChatState::settingsEvents() const {
    std::vector<Event> out;
    out.push_back({.name = "UPDATE_CHAT_WINDOWS", .args = {}});
    for (const auto& t : types) {
        colorEvents(t, out);
    }
    return out;
}

namespace {

// An empty say, yell or emote is the client's "says something unintelligible" emote (orig: 0x00509DD0).
void unintelligible(std::uint8_t& type, std::string& text,
                    core::FunctionRef<std::string(std::string_view)> globalText) {
    if (type == kSay || type == kYell) {
        text = globalText(type == kSay ? "CHAT_SAY_UNKNOWN" : "CHAT_YELL_UNKNOWN");
        type = kEmote;
    } else if (type == kEmote) {
        text = globalText("CHAT_EMOTE_UNKNOWN");
    }
}

} // namespace

std::vector<ChatState::Event> ChatState::lineEvents(const GameWorld& world, const ChatLineView& line,
                                                    core::FunctionRef<std::string(std::string_view)> globalText) {
    std::vector<Event> out;
    using Origin = ChatLineView::Origin;
    if (line.origin == Origin::Notification) {
        out.push_back({.name = "UI_ERROR_MESSAGE", .args = {line.text}}); // orig: 0x00401280 -> 0x00513290
        return out;
    }
    std::uint8_t type = line.type;
    std::string text = line.text;
    std::string flags;
    if (line.origin == Origin::ChatError) {
        // orig: GameError_Show 0x005216F0: the error's GlobalStrings text, as a SYSTEM line or a UI error.
        if (!line.notice.empty()) {
            text = line.noticeArgs.empty() ? fillFormat(globalText(line.notice), std::array{line.noticeArg})
                                           : fillFormat(globalText(line.notice), line.noticeArgs);
        }
        if (!line.errorInChat) {
            // kind 1 is UI_INFO_MESSAGE (0xBC), kind 2 UI_ERROR_MESSAGE (0xBB)
            out.push_back({.name = line.infoMessage ? "UI_INFO_MESSAGE" : "UI_ERROR_MESSAGE", .args = {text}});
            return out;
        }
        type = kSystem;
    } else if (line.origin == Origin::Motd) {
        type = kSystem;
        flags = "MOTD"; // what the original's CHAT_MSG_SYSTEM carried for the MOTD lines (measured, T-0329)
    } else if (line.origin == Origin::ChannelNotice) {
        type = kChannelNotice;
        text = line.notice;
    } else if (line.origin == Origin::Formatted) {
        text = fillFormat(globalText(line.notice), line.noticeArgs);
    }
    const std::uint8_t lineType = type; // Chat_AddLine's type, before the reader's whisper mapping
    if (type == kWhisperForeign) {
        type = kWhisper; // orig: the reader 0x0050BE70
    }
    if (text.empty()) {
        unintelligible(type, text, globalText);
    }
    // An empty text still fires (another player's CHANNEL_JOIN has none; measured, T-0329).
    const std::string event = chatEventName(type);
    if (event.empty()) {
        return out;
    }
    if (line.origin == Origin::Chat) {
        if (const std::string_view tag = tagFlags(type, line.chatTag); !tag.empty()) {
            flags = tag;
        }
    }
    const std::uint32_t language =
        (type == kEmote || type == kMonsterEmote || type == kSystem || type == kRaidBossEmote) ? 0 : line.language;
    const ChannelArgs channel = channelArgs(world, line);
    const std::string guid = isPlayerGuid(line.sender) ? std::format("0x{:016X}", line.sender) : std::string{};
    keepTicketLine(world, line, lineType, text);
    ++m_lineId;
    out.push_back({
        .name = event,
        .args =
            {
                text,
                nameOf(world, line.senderName, line.sender),
                world.languageName(language),
                channel.text,
                nameOf(world, line.receiverName, line.receiver),
                flags,
                channel.zoneId,
                channel.number,
                channel.name,
                channel.instance,
                static_cast<double>(m_lineId),
                guid,
                0.0,
            },
    });
    return out;
}

// orig: 0x004FDD80, called by Chat_AddLine 0x00509DD0 just before the CHAT_MSG event, for the kinds 0x004FB1A0
// keeps. The name and channel are the ones the line came with (Chat_AddLine's sender and channel arguments).
void ChatState::keepTicketLine(const GameWorld& world, const ChatLineView& line, std::uint8_t type,
                               std::string_view text) {
    constexpr auto kKept = std::to_array<std::uint8_t>(
        {1, 2, 3, 4, 5, 6, 7, 9, 0xA, 0xB, 0x11, 0x17, 0x18, 0x27, 0x28, 0x2C, 0x2D, 0x2F, 0x33, 0x35, 0x36, 0x37});
    if (!std::ranges::contains(kKept, type)) {
        return;
    }
    constexpr std::size_t kLineBuffer = 3000; // VsnprintfBuf into 3000 bytes: 2999 characters
    std::string formatted =
        std::format("Type: [{}], Channel: [{}], Player Name: [{}], Sender GUID: [{:016X}], Active player: [{:016X}], "
                    "Text: [{}]",
                    type, line.channelName, line.senderName, line.sender, world.player(), text);
    if (formatted.size() >= kLineBuffer) {
        formatted.resize(kLineBuffer - 1);
    }
    m_ring.at(m_ringNext) = {.text = std::move(formatted), .time = world.unixTime()};
    m_ringNext = (m_ringNext + 1) % kTicketRing;
}

// orig: 0x005AC8F0's two walks over the ring: from the next slot (the oldest), the slots written.
std::vector<net::TicketChatLine> ChatState::ticketChatLines(std::int64_t now) const {
    std::vector<net::TicketChatLine> out;
    for (std::size_t i = 0; i < kTicketRing; ++i) {
        const auto& slot = m_ring.at((m_ringNext + i) % kTicketRing);
        if (!slot.text.empty()) {
            out.push_back({.text = slot.text, .age = static_cast<std::uint32_t>(now - slot.time)});
        }
    }
    return out;
}

} // namespace ow::ui
