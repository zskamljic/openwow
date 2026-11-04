#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/chat.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace ow::net;

namespace {

// A u32-prefixed string the way both ends write it: the length counts the terminator, and the
// terminator is really on the wire (AzerothCore's operator<<(std::string_view) appends it).
void sized(ow::core::ByteWriter& w, std::string_view s) {
    w.put(static_cast<std::uint32_t>(s.size() + 1));
    w.cstring(s);
}

// A player guid (high bits are 0 in 3.3.5a) and a creature guid, as the high bits look on the wire.
constexpr std::uint64_t kPlayer = 0x00000000000003EB;
constexpr std::uint64_t kCreature = 0xF130000000000002;

} // namespace

TEST_CASE("net: CMSG_MESSAGECHAT is type, language, the text") {
    // Script_SendChatMessage (0x0050D170): PutUInt32(0x95), type, language, and only for a whisper
    // or a channel a CString in front of the message.
    const auto payload = buildChatMessage(
        {.type = std::to_underlying(ChatType::Say), .languageId = language::kCommon, .target = {}, .text = "hi there"});
    ow::core::ByteReader r(payload);
    CHECK(r.get<std::uint32_t>() == std::to_underlying(ChatType::Say));
    CHECK(r.get<std::uint32_t>() == language::kCommon);
    CHECK(r.cstring() == "hi there");
    CHECK(r.remaining() == 0);
}

TEST_CASE("net: a whisper carries the target's name in front of the text") {
    // The target is a *name*, not a guid (the client writes the string the caller gave it and the
    // server reads a CString).
    const auto payload = buildChatMessage({
        .type = std::to_underlying(ChatType::Whisper),
        .languageId = language::kCommon,
        .target = "Owtwo",
        .text = "psst",
    });
    ow::core::ByteReader r(payload);
    CHECK(r.get<std::uint32_t>() == std::to_underlying(ChatType::Whisper));
    CHECK(r.get<std::uint32_t>() == language::kCommon);
    CHECK(r.cstring() == "Owtwo");
    CHECK(r.cstring() == "psst");
    CHECK(r.remaining() == 0);
    // A channel message carries the channel *name* the same way.
    CHECK(chatHasTarget(std::to_underlying(ChatType::Channel)));
    CHECK(chatHasTarget(std::to_underlying(ChatType::Whisper)));
    CHECK_FALSE(chatHasTarget(std::to_underlying(ChatType::Yell)));
}

TEST_CASE("net: SMSG_MESSAGECHAT, a plain say") {
    // The common shape: type, language, sender, the flags word, the receiver guid, the text, the tag.
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(ChatType::Say)});
    w.put(language::kCommon);
    w.put(kPlayer);
    w.put(std::uint32_t{0}); // "some flags"
    w.put(kPlayer);          // receiver
    sized(w, "hello");
    w.put(std::uint8_t{0}); // chat tag
    const auto parsed = parseChatMessage(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->type == ChatType::Say);
    CHECK(parsed->languageId == language::kCommon);
    CHECK(parsed->sender == kPlayer);
    CHECK(parsed->receiver == kPlayer);
    CHECK(parsed->text == "hello");
    CHECK(parsed->chatTag == 0);
    CHECK(parsed->senderName.empty());
}

TEST_CASE("net: SMSG_MESSAGECHAT, a whisper into and out of us") {
    for (const auto type : {ChatType::Whisper, ChatType::WhisperInform}) {
        ow::core::ByteWriter w;
        w.put(std::uint8_t{static_cast<std::uint8_t>(type)});
        w.put(language::kCommon);
        w.put(kPlayer);
        w.put(std::uint32_t{0});
        w.put(kPlayer);
        sized(w, "meet me in northshire");
        w.put(std::uint8_t{0});
        const auto parsed = parseChatMessage(std::move(w).data());
        REQUIRE(parsed);
        CHECK(parsed->type == type);
        CHECK(parsed->sender == kPlayer);
        CHECK(parsed->text == "meet me in northshire");
    }
}

TEST_CASE("net: SMSG_MESSAGECHAT, a monster says something and names itself") {
    // The monster types carry the speaker's name first (AzerothCore's first switch case).
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(ChatType::MonsterYell)});
    w.put(language::kUniversal); // monsters speak in universal
    w.put(kCreature);
    w.put(std::uint32_t{0});
    sized(w, "Timber Wolf");
    w.put(std::uint64_t{0}); // no receiver
    sized(w, "Awooo!");
    w.put(std::uint8_t{0});
    const auto parsed = parseChatMessage(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->type == ChatType::MonsterYell);
    CHECK(parsed->languageId == language::kUniversal);
    CHECK(parsed->senderName == "Timber Wolf");
    CHECK(parsed->receiverName.empty()); // nobody to name
    CHECK(parsed->text == "Awooo!");
}

TEST_CASE("net: SMSG_MESSAGECHAT, a receiver that is not a player brings its name") {
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(ChatType::MonsterWhisper)});
    w.put(language::kUniversal);
    w.put(kCreature);
    w.put(std::uint32_t{0});
    sized(w, "Timber Wolf");
    w.put(kCreature); // the receiver is a creature, so its name follows
    sized(w, "Target");
    sized(w, "grr");
    w.put(std::uint8_t{0});
    const auto parsed = parseChatMessage(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->receiverName == "Target");
    CHECK(parsed->text == "grr");
}

TEST_CASE("net: a pet receiver brings no name, a creature does") {
    // The two kinds that have no name of their own: a player (a plain guid number) and a pet.
    ow::core::ByteWriter pet;
    pet.put(std::uint8_t{std::to_underlying(ChatType::MonsterWhisper)});
    pet.put(language::kUniversal);
    pet.put(kCreature);
    pet.put(std::uint32_t{0});
    sized(pet, "Wolf");
    pet.put(std::uint64_t{0xF140000000000001}); // a pet: no name follows
    sized(pet, "growl");
    pet.put(std::uint8_t{0});
    const auto parsed = parseChatMessage(std::move(pet).data());
    REQUIRE(parsed);
    CHECK(parsed->receiverName.empty());
    CHECK(parsed->text == "growl");
}

TEST_CASE("net: SMSG_MESSAGECHAT, a channel message names the channel as a plain string") {
    // The client's reader pulls the channel name with an inline (null-terminated) read, not the
    // u32-prefixed one the other strings use.
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(ChatType::Channel)});
    w.put(language::kCommon);
    w.put(kPlayer);
    w.put(std::uint32_t{0});
    w.cstring("General");
    w.put(kPlayer);
    sized(w, "anyone selling a role?");
    w.put(std::uint8_t{0});
    const auto parsed = parseChatMessage(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->type == ChatType::Channel);
    CHECK(parsed->channelName == "General");
    CHECK(parsed->text == "anyone selling a role?");
}

TEST_CASE("net: SMSG_MESSAGECHAT, a channel join notice") {
    // How the client learns which channels it is in: the text *is* the channel name.
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(ChatType::ChannelJoin)});
    w.put(language::kUniversal);
    w.put(std::uint64_t{0}); // the server itself
    w.put(std::uint32_t{0});
    w.put(std::uint64_t{0}); // receiver
    sized(w, "Trade");
    w.put(std::uint8_t{0});
    const auto parsed = parseChatMessage(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->type == ChatType::ChannelJoin);
    CHECK(parsed->text == "Trade");
}

TEST_CASE("net: SMSG_GM_MESSAGECHAT names its sender in the default group") {
    // The same reader with the GM flag: a name in front of the receiver guid (FUN_0050BE70's second
    // argument, which the client passes as 1 for 0x3B3).
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(ChatType::Say)});
    w.put(language::kCommon);
    w.put(kPlayer);
    w.put(std::uint32_t{0});
    sized(w, "Chetta");
    w.put(kPlayer);
    sized(w, "the server will be restarted");
    w.put(std::uint8_t{1}); // chat tag: the sender is a GM
    const auto parsed = parseChatMessage(std::move(w).data(), true);
    REQUIRE(parsed);
    CHECK(parsed->senderName == "Chetta");
    CHECK(parsed->text == "the server will be restarted");
    CHECK(parsed->chatTag == 1);
    // Without the flag that name would be read as the receiver guid instead, so the parse has to
    // fail rather than produce nonsense.
    CHECK_FALSE(parseChatMessage(buildChatMessage({std::to_underlying(ChatType::Say), 7, {}, "x"}), true).has_value());
}

TEST_CASE("net: SMSG_MESSAGECHAT, an achievement carries its id at the end") {
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(ChatType::Achievement)});
    w.put(language::kUniversal);
    w.put(kPlayer);
    w.put(std::uint32_t{0});
    w.put(kPlayer); // receiver
    sized(w, "Explorer");
    w.put(std::uint8_t{0});
    w.put(std::uint32_t{46});
    const auto parsed = parseChatMessage(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->achievementId == 46);
    CHECK(parsed->text == "Explorer");
}

TEST_CASE("net: a truncated chat message is rejected") {
    CHECK_FALSE(parseChatMessage({}).has_value());
    // A say whose text is missing.
    const std::vector<std::uint8_t> headOnly = {0x01, 0x07, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                0,    0,    0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    CHECK_FALSE(parseChatMessage(headOnly).has_value());
}

TEST_CASE("net: a system line (type 0) is just the text") {
    // What a server sends at login ("This server is running the ... module"): type 0, no sender, no
    // receiver name - AzerothCore's ChatMsg enum has no entry for it, but it is what the client gets.
    ow::core::ByteWriter w;
    w.put(std::uint8_t{0});
    w.put(language::kUniversal);
    w.put(std::uint64_t{0});
    w.put(std::uint32_t{0});
    w.put(std::uint64_t{0});
    sized(w, "Restarting");
    w.put(std::uint8_t{0});
    const auto parsed = parseChatMessage(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->type == ChatType::System);
    CHECK(parsed->text == "Restarting");
}

TEST_CASE("net: SMSG_NOTIFICATION is one line of text") {
    const std::string text = "You cannot speak that language.";
    ow::core::ByteWriter w;
    w.cstring(text);
    const auto parsed = parseNotification(std::move(w).data());
    REQUIRE(parsed);
    CHECK(*parsed == text);
    CHECK_FALSE(parseNotification({}).has_value());
}

TEST_CASE("net: a whisper nobody wants comes back as SMSG_CHAT_PLAYER_NOT_FOUND") {
    // What the server answers when the receiver does not accept whispers from us: not a chat line
    // at all, but this notice with the name in it. Without it a refused whisper looks like a lost
    // packet. The client reads it with an inline read and shows its own ERR_PLAYER_NOT_FOUND box
    // (FUN_006E2E90, error id 0x100).
    ow::core::ByteWriter w;
    w.cstring("Owshield");
    const auto parsed = parseChatNotice(opcode::SMSG_CHAT_PLAYER_NOT_FOUND, std::move(w).data());
    REQUIRE(parsed);
    CHECK(*parsed == "Player Owshield not found.");
    CHECK(isChatNotice(opcode::SMSG_CHAT_PLAYER_NOT_FOUND));
    CHECK(isChatNotice(opcode::SMSG_CHAT_WRONG_FACTION));
    CHECK(isChatNotice(opcode::SMSG_CHAT_RESTRICTED));
    CHECK_FALSE(isChatNotice(opcode::SMSG_MESSAGECHAT));
    // Wrong faction carries no payload at all; a restriction carries one byte.
    const auto faction = parseChatNotice(opcode::SMSG_CHAT_WRONG_FACTION, {});
    REQUIRE(faction);
    CHECK(*faction == "You cannot whisper across factions.");
    ow::core::ByteWriter r;
    r.put(std::uint8_t{2}); // profanity
    const auto filtered = parseChatNotice(opcode::SMSG_CHAT_RESTRICTED, std::move(r).data());
    REQUIRE(filtered);
    CHECK(*filtered == "Your message was blocked by the profanity filter.");
    CHECK_FALSE(parseChatNotice(opcode::SMSG_CHAT_RESTRICTED, {}).has_value()); // needs the byte
    CHECK_FALSE(parseChatNotice(opcode::SMSG_CHAT_PLAYER_NOT_FOUND, {}).has_value());
    CHECK_FALSE(parseChatNotice(opcode::SMSG_MESSAGECHAT, {}).has_value());
}

TEST_CASE("net: the chat box's lines mean what the client means by them") {
    using Kind = ChatCommand::Kind;
    const auto say = parseChatCommand("hello there");
    REQUIRE(say);
    CHECK(say->kind == Kind::Say);     // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 289.
    CHECK(say->text == "hello there"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 289.
    // The client sends what is typed with its leading space, so we ignore one.
    const auto spaced = parseChatCommand(" hello there");
    REQUIRE(spaced);
    CHECK(spaced->text == "hello there"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 294.

    const auto yell = parseChatCommand("/y look out");
    REQUIRE(yell);
    CHECK(yell->kind == Kind::Yell); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 298.
    CHECK(yell->text == "look out"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 298.

    const auto whisper = parseChatCommand("/w Owtwo meet me");
    REQUIRE(whisper);
    CHECK(whisper->kind == Kind::Whisper); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 303.
    CHECK(whisper->target == "Owtwo");     // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 303.
    CHECK(whisper->text == "meet me");     // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 303.

    const auto channel = parseChatCommand("/1 anyone selling a role");
    REQUIRE(channel);
    CHECK(channel->kind == Kind::Channel); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 309.
    CHECK(channel->channelIndex == 0);     // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 309.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 309.
    CHECK(channel->text == "anyone selling a role");
    const auto fourth = parseChatCommand("/4 fourth");
    REQUIRE(fourth);
    CHECK(fourth->channelIndex == 3); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 315.

    const auto join = parseChatCommand("/join General");
    REQUIRE(join);
    CHECK(join->kind == Kind::Join);  // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 319.
    CHECK(join->target == "General"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 319.
    const auto leave = parseChatCommand("/leave Trade");
    REQUIRE(leave);
    CHECK(leave->kind == Kind::Leave); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 323.
    CHECK(leave->target == "Trade");   // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 323.

    // The long forms, and whole words only: "/yell" is not "/y" + "ell".
    const auto yellLong = parseChatCommand("/yell look out");
    REQUIRE(yellLong);
    CHECK(yellLong->kind == Kind::Yell); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 329.
    CHECK(yellLong->text == "look out"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 329.
    const auto tell = parseChatCommand("/tell Owtwo meet me");
    REQUIRE(tell);
    CHECK(tell->kind == Kind::Whisper); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 333.
    CHECK(tell->target == "Owtwo");     // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 333.
    const auto sayLong = parseChatCommand("/s hello");
    REQUIRE(sayLong);
    CHECK(sayLong->kind == Kind::Say); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 337.
    CHECK(sayLong->text == "hello");   // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 337.
    CHECK(ow::test::requireValue(parseChatCommand("/SAY hello")).text == "hello");
    // A slash command that is not chat is never said as text (the client's are Lua: /dance is DoEmote, /cast is
    // CastSpellByName); unknown here until something handles it.
    CHECK_FALSE(parseChatCommand("/dance").has_value());
    CHECK_FALSE(parseChatCommand("/yellow submarine").has_value());

    // A server command is just chat: the server parses the "." ones.
    for (const auto* line : {".tele WestfallLighthouse", ".levelup 1"}) {
        const auto command = parseChatCommand(line);
        REQUIRE(command);
        CHECK(command->kind == Kind::Say); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 349.
        CHECK(command->text == line);      // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 349.
    }
    // Nothing to send: an empty line, a "/y" with no text, and a whisper without both halves.
    CHECK_FALSE(parseChatCommand("").has_value());
    CHECK_FALSE(parseChatCommand(" ").has_value());
    CHECK_FALSE(parseChatCommand("/y ").has_value());
    CHECK_FALSE(parseChatCommand("/w Owtwo").has_value());
    CHECK_FALSE(parseChatCommand("/w  text").has_value());
    CHECK_FALSE(parseChatCommand("/w ").has_value());
}

TEST_CASE("net: the channels of ChatChannels.dbc, by name and id") {
    CHECK(channelId("General") == 1);
    CHECK(channelId("Trade") == 2);
    CHECK_FALSE(channelId("Nonsense").has_value());
    // The whole name, in any case, as the client compares (0x0076EA40); not a prefix, not empty (T-0267).
    CHECK(channelId("general") == 1);
    CHECK(channelId("LOOKINGFORGROUP") == 26);
    CHECK_FALSE(channelId("Gen").has_value());
    CHECK_FALSE(channelId("").has_value());
    CHECK_FALSE(buildJoinChannel("").has_value());
    CHECK_FALSE(buildLeaveChannel("").has_value());
    CHECK(std::ranges::any_of(channels(), [](const ChannelInfo& c) { return c.id == 22; }));
}

TEST_CASE("net: CMSG_JOIN_CHANNEL and CMSG_LEAVE_CHANNEL, as the client writes them") {
    // FUN_00507A80: the id, two zero bytes, the name, the password. Its PutUInt32(0x97) before them
    // is the packet header's opcode (every client writer starts that way), not part of the payload.
    const auto join = buildJoinChannel("General");
    REQUIRE(join);
    ow::core::ByteReader r(*join);
    CHECK(r.get<std::uint32_t>() == 1); // General
    CHECK(r.get<std::uint8_t>() == 0);
    CHECK(r.get<std::uint8_t>() == 0);
    CHECK(r.cstring() == "General");
    CHECK(r.cstring() == "");
    CHECK(r.remaining() == 0);
    // Leaving needs the id and the name only (FUN_005093F0).
    const auto leave = buildLeaveChannel("Trade");
    REQUIRE(leave);
    ow::core::ByteReader l(*leave);
    CHECK(l.get<std::uint32_t>() == 2);
    CHECK(l.cstring() == "Trade");
    CHECK(l.remaining() == 0);
    // A custom channel goes out with id 0 (0x00507A80 starts the id at 0 and fills it only from a matching
    // ChatChannels row; 0x005093F0 sends the slot's id, 0 for such a channel). T-0329 found the refusal wrong.
    const auto custom = buildJoinChannel("OwChatTest", "pw");
    REQUIRE(custom);
    ow::core::ByteReader c(*custom);
    CHECK(c.get<std::uint32_t>() == 0);
    CHECK(c.get<std::uint8_t>() == 0);
    CHECK(c.get<std::uint8_t>() == 0);
    CHECK(c.cstring() == "OwChatTest");
    CHECK(c.cstring() == "pw");
    const auto customLeave = buildLeaveChannel("OwChatTest");
    REQUIRE(customLeave);
    ow::core::ByteReader cl(*customLeave);
    CHECK(cl.get<std::uint32_t>() == 0);
    CHECK(cl.cstring() == "OwChatTest");
}

TEST_CASE("net: CMSG_CHANNEL_LIST asks about one channel, and the answer says who is on it") {
    // FUN_00505DC0 (the reader) and Channel::List (the writer) agree: a type byte, the name as a plain
    // null-terminated string, the flags, and a count of (guid, flags) pairs.
    const auto query = buildChannelListQuery("General");
    ow::core::ByteReader q(query);
    CHECK(q.cstring() == "General");
    CHECK(q.remaining() == 0);

    ow::core::ByteWriter w;
    w.put(std::uint8_t{1});
    w.cstring("General");
    w.put(std::uint8_t{3}); // flags
    w.put(std::uint32_t{2});
    w.put(kPlayer);
    w.put(std::uint8_t{0});
    w.put(std::uint64_t{0x3EC});
    w.put(std::uint8_t{1}); // the moderator
    const auto parsed = parseChannelList(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->type == 1);
    CHECK(parsed->name == "General");
    CHECK(parsed->flags == 3);
    REQUIRE(parsed->members.size() == 2);
    CHECK(parsed->members[0].guid == kPlayer);
    CHECK(parsed->members[1].flags == 1);
    // A count that does not fit is a broken packet: bound it by what is left, not by the count.
    ow::core::ByteWriter lying;
    lying.put(std::uint8_t{1});
    lying.cstring("General");
    lying.put(std::uint8_t{3});
    lying.put(std::uint32_t{5000});
    lying.put(kPlayer);
    lying.put(std::uint8_t{0});
    const auto bounded = parseChannelList(std::move(lying).data());
    REQUIRE(bounded);
    CHECK(bounded->members.size() == 1);
    CHECK_FALSE(parseChannelList({}).has_value());
}

TEST_CASE("net: SMSG_CHANNEL_NOTIFY, the join and leave notices") {
    // FUN_0050E120's reader and Channel::MakeNotifyPacket's writer: a notice byte, the name, and
    // then what that notice carries.
    ow::core::ByteWriter you;
    you.put(std::uint8_t{0x02}); // we joined
    you.cstring("General");
    you.put(std::uint8_t{3});
    you.put(std::uint32_t{1});
    you.put(std::uint32_t{0});
    const auto joined = parseChannelNotice(std::move(you).data());
    REQUIRE(joined);
    CHECK(joined->kind == ChannelNotice::Kind::YouJoined);
    CHECK(joined->name == "General");
    CHECK(joined->channelId == 1);
    CHECK(joined->flags == 3);

    ow::core::ByteWriter left;
    left.put(std::uint8_t{0x03}); // we left
    left.cstring("Trade");
    left.put(std::uint32_t{2});
    left.put(std::uint8_t{1}); // it is a constant channel
    const auto gone = parseChannelNotice(std::move(left).data());
    REQUIRE(gone);
    CHECK(gone->kind == ChannelNotice::Kind::YouLeft);
    CHECK(gone->channelId == 2);

    ow::core::ByteWriter other;
    other.put(std::uint8_t{0x00}); // somebody joined, with their guid
    other.cstring("General");
    other.put(kPlayer);
    const auto them = parseChannelNotice(std::move(other).data());
    REQUIRE(them);
    CHECK(them->kind == ChannelNotice::Kind::Joined);
    CHECK(them->guid == kPlayer);

    // The answer to a query for a channel we are not on.
    ow::core::ByteWriter notMember;
    notMember.put(std::uint8_t{0x05});
    notMember.cstring("General");
    const auto no = parseChannelNotice(std::move(notMember).data());
    REQUIRE(no);
    CHECK(no->kind == ChannelNotice::Kind::NotMember);

    // A moderation notice is not chat, but it must not fail the parse either.
    ow::core::ByteWriter muted;
    muted.put(std::uint8_t{0x11});
    muted.cstring("General");
    const auto ignore = parseChannelNotice(std::move(muted).data());
    REQUIRE(ignore);
    CHECK(ignore->kind == ChannelNotice::Kind::Other);
    CHECK_FALSE(parseChannelNotice({}).has_value());
}

TEST_CASE("net: the client's colour markup is stripped, not shown") {
    // What the server actually sends at login, and what a reader wants instead.
    CHECK(stripChatCodes("This server is running the |cff4CFF00AccountAchievements |rmodule.") ==
          "This server is running the AccountAchievements module.");
    CHECK(stripChatCodes("|cff00ff00Individual Progression: |r|cffccccccenabled|r") ==
          "Individual Progression: enabled");
    CHECK(stripChatCodes("|4Yellow|r and |1red") == "Yellow and red");
    // A hyperlink shows its text and not its url.
    CHECK(stripChatCodes("|cffffffffClick|r |Hspell:12345|h[here]|h") == "Click [here]");
    // An item link is the other way round: |T text, |t url.
    CHECK(stripChatCodes("|T[item 1234]|tsome-url") == "[item 1234]");
    // Nothing to do: plain text, and a bar that is not a code.
    CHECK(stripChatCodes("plain text") == "plain text");
    CHECK(stripChatCodes("a | b") == "a | b");
    CHECK(stripChatCodes("|") == "");
    CHECK(stripChatCodes("") == "");
}

TEST_CASE("net: the chat type names are the client's, and unknown ones are not guessed") {
    CHECK(chatTypeName(ChatType::Whisper) == "Whisper");
    CHECK(chatTypeName(ChatType::Yell) == "Yell");
    CHECK(chatTypeName(ChatType::MonsterSay) == "Monster say");
    CHECK(chatTypeName(static_cast<std::uint8_t>(0x7A)) == "Chat");
}

TEST_CASE("net: a truncated channel notice tail is an error, not a silent default") {
    // T-0140: a packet cut off after the name parsed as "we joined General, id 0" - the guid,
    // flags and channel id were taken with getOr(0) although the reader writes them for their
    // kinds (FUN_0050E120 / Channel::MakeNotifyPacket).
    ow::core::ByteWriter truncated;
    truncated.put(std::uint8_t{0x02}); // we joined: flags and channel id follow
    truncated.cstring("General");
    const auto joined = parseChannelNotice(std::move(truncated).data());
    CHECK_FALSE(joined.has_value());
    CHECK(joined.error() == std::string("truncated channel notice"));

    ow::core::ByteWriter noGuid;
    noGuid.put(std::uint8_t{0x00}); // somebody joined: their guid follows
    noGuid.cstring("General");
    CHECK_FALSE(parseChannelNotice(std::move(noGuid).data()).has_value());

    ow::core::ByteWriter noId;
    noId.put(std::uint8_t{0x03}); // we left: the channel id follows
    noId.cstring("Trade");
    CHECK_FALSE(parseChannelNotice(std::move(noId).data()).has_value());
}

TEST_CASE("net: |c only swallows the eight hex digits of a real colour code") {
    // The client's own remover matches "|c%x%x%x%x%x%x%x%x" in Lua: without eight hex digits the
    // bar code is text, not a colour (T-0140: the parser ate any eight characters).
    CHECK(stripChatCodes("|cNOThex! r") == "|cNOThex! r");
    CHECK(stripChatCodes("|c12") == "|c12");
    CHECK(stripChatCodes("|c deadbeef") == "|c deadbeef");
}

TEST_CASE("net: SMSG_MESSAGECHAT, a whisper from another realm names its sender") {
    // WhisperForeign (0x08) is the cross-realm whisper: unlike a same-realm one it names the
    // sender with a sized string and then carries only the receiver guid
    // (AzerothCore reads senderName + receiver guid for CHAT_MSG_WHISPER_FOREIGN).
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(ChatType::WhisperForeign)});
    w.put(language::kUniversal);
    w.put(kPlayer);
    w.put(std::uint32_t{0});   // no flags
    sized(w, "Goldshire Bob"); // the far-realm sender
    w.put(kPlayer);            // the receiver guid, and no name after it
    sized(w, "psst, over the realms");
    w.put(std::uint8_t{0}); // chat tag
    const auto parsed = parseChatMessage(std::move(w).data());
    REQUIRE(parsed);
    CHECK(parsed->type == ChatType::WhisperForeign);
    CHECK(parsed->senderName == "Goldshire Bob");
    CHECK(parsed->receiver == kPlayer);
    CHECK(parsed->text == "psst, over the realms");
}

// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions
TEST_CASE("net: a slash line's word and rest, and which words are the chat box's own (T-0230)") {
    const auto yell = splitSlash("/Y hello there");
    CHECK(yell.word == "/Y");
    CHECK(yell.rest == "hello there");
    CHECK(yell.is({"/y", "/yell"})); // without case
    CHECK_FALSE(yell.is({"/yell"}));
    const auto plain = splitSlash("just words");
    CHECK(plain.word.empty());
    CHECK(splitSlash("/dance").rest.empty());

    for (const auto* word : {"/s", "/SAY", "/sh", "/whisper", "/send", "/1", "/9", "/chan", "/chatleave"}) {
        CHECK_MESSAGE(isChatCommand(word), word);
    }
    for (const auto* word : {"/0", "/dance", "/cast", "/12", ""}) {
        CHECK_FALSE_MESSAGE(isChatCommand(word), word);
    }
}
// NOLINTEND(readability-function-cognitive-complexity)
