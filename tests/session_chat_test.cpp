// client::Session's chat and channel handlers through SessionFixture (T-0169), the paths T-0173
// names: say/whisper/channel and join/leave send CMSG_MESSAGECHAT and the channel packets, the
// server's answers land in takeChatLines() and joinedChannels(). The wire layouts here are the
// ones chat_test.cpp confirmed (docs/protocol/chat.md); the parsers themselves are tested there.

#include "session_fixture.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/strings.hpp"
#include "ow/net/chat.hpp"
#include "ow/net/opcodes.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using ow::test::SessionFixture;
namespace opcode = ow::net::opcode;
namespace net = ow::net;

namespace {

constexpr std::uint64_t kOther = 0x11; // a player guid (high bits are 0 in 3.3.5a)

// A u32-prefixed string, as both ends write it: the length counts its terminator (chat_test.cpp).
void sized(ow::core::ByteWriter& w, std::string_view s) {
    w.put(static_cast<std::uint32_t>(s.size() + 1));
    w.cstring(s);
}

// SMSG_MESSAGECHAT, a say from `sender` (the common shape: type, language, sender, the flags word,
// the receiver guid, the text, the chat tag).
std::vector<std::uint8_t> sayFrom(std::uint64_t sender, std::string_view text) {
    ow::core::ByteWriter w;
    w.put(std::uint8_t{std::to_underlying(net::ChatType::Say)});
    w.put(net::language::kCommon);
    w.put(sender).put(std::uint32_t{0}).put(sender);
    sized(w, text);
    w.put(std::uint8_t{0});
    return std::move(w).data();
}

// SMSG_CHANNEL_NOTIFY: the notice byte, then the name. `tail` is what that kind carries after the name.
std::vector<std::uint8_t> channelNotice(std::uint8_t kind, std::string_view name,
                                        const std::vector<std::uint8_t>& tail = {}) {
    ow::core::ByteWriter w;
    w.put(kind).cstring(name);
    for (const auto b : tail) {
        w.put(b);
    }
    return std::move(w).data();
}

// SMSG_CHANNEL_NOTIFY as Channel::MakeNotifyPacket writes the ones we care about; the tails are
// chat_test.cpp's captures.
std::vector<std::uint8_t> youJoined(std::string_view name) { // 0x02: flags, channel id, zero
    return channelNotice(0x02, name, {3, 1, 0, 0, 0, 0, 0, 0, 0});
}

std::vector<std::uint8_t> youLeft(std::string_view name) { // 0x03: channel id, constant flag
    return channelNotice(0x03, name, {2, 0, 0, 0, 1});
}

} // namespace

TEST_CASE("session: say, whisper and channel go out as CMSG_MESSAGECHAT, refused empty") {
    SessionFixture f;
    auto& s = f.session();
    f.transport().clearSent();

    s.say("hello");
    s.say("", net::ChatType::Say); // empty text: the client refuses it
    s.whisper("", "text");         // empty recipient: refused too
    s.whisper("Owtwo", "");        // ...and an empty message
    s.channel("", "text");         // no channel, nothing to say to
    s.channel("General", "anyone selling?");
    s.whisper("Owtwo", "psst");
    s.say("yell this", net::ChatType::Yell, net::language::kDwarvish);
    const auto sent = f.sent(opcode::CMSG_MESSAGECHAT);
    REQUIRE(sent.size() == 4); // everything else was refused locally

    ow::core::ByteReader say(sent[0]);
    CHECK(say.get<std::uint32_t>() == std::to_underlying(net::ChatType::Say));
    CHECK(say.get<std::uint32_t>() == net::language::kCommon);
    CHECK(say.cstring() == "hello");

    ow::core::ByteReader channel(sent[1]);
    CHECK(channel.get<std::uint32_t>() == std::to_underlying(net::ChatType::Channel));
    CHECK(channel.get<std::uint32_t>() == net::language::kCommon);
    CHECK(channel.cstring() == "General");
    CHECK(channel.cstring() == "anyone selling?");

    ow::core::ByteReader whisper(sent[2]);
    CHECK(whisper.get<std::uint32_t>() == std::to_underlying(net::ChatType::Whisper));
    CHECK(whisper.get<std::uint32_t>() == net::language::kCommon);
    CHECK(whisper.cstring() == "Owtwo");
    CHECK(whisper.cstring() == "psst");

    ow::core::ByteReader yell(sent[3]);
    CHECK(yell.get<std::uint32_t>() == std::to_underlying(net::ChatType::Yell));
    CHECK(yell.get<std::uint32_t>() == net::language::kDwarvish);
    CHECK(yell.cstring() == "yell this");
}

TEST_CASE("session: say, whisper and channel speak setChatLanguage's language when given none (T-0258)") {
    SessionFixture f;
    auto& s = f.session();
    f.transport().clearSent();
    CHECK(s.chatLanguage() == net::language::kCommon); // until the front end knows the race

    s.setChatLanguage(net::language::kOrcish);
    s.say("lok'tar");
    s.whisper("Owtwo", "psst");
    s.channel("General", "anyone selling?");
    s.say("in dwarvish", net::ChatType::Say, net::language::kDwarvish); // an explicit one still wins
    const auto sent = f.sent(opcode::CMSG_MESSAGECHAT);
    REQUIRE(sent.size() == 4);
    for (std::size_t i = 0; i < sent.size(); ++i) {
        ow::core::ByteReader r(sent[i]);
        r.get<std::uint32_t>(); // the type
        CHECK(r.get<std::uint32_t>() == (i < 3 ? net::language::kOrcish : net::language::kDwarvish));
    }
}

TEST_CASE("session: text emotes send CMSG_TEXT_EMOTE and SMSG_TEXT_EMOTE waits in takeTextEmotes") {
    SessionFixture f;
    auto& s = f.session();
    f.transport().clearSent();

    s.sendTextEmote(101, 0xFFFFFFFF, kOther); // emoteNum -1: no sound file (0x004CEB70)
    const auto sent = f.sent(opcode::CMSG_TEXT_EMOTE);
    REQUIRE(sent.size() == 1);
    ow::core::ByteReader sentReader(sent[0]);
    CHECK(sentReader.get<std::uint32_t>() == 101);
    CHECK(sentReader.get<std::uint32_t>() == 0xFFFFFFFF);
    CHECK(sentReader.get<std::uint64_t>() == kOther);
    CHECK(sentReader.remaining() == 0);

    ow::core::ByteWriter w;
    w.put(kOther).put(std::uint32_t{101}).put(net::language::kCommon);
    sized(w, "Owtwo");
    f.deliver(opcode::SMSG_TEXT_EMOTE, std::move(w).data());
    auto emotes = s.takeTextEmotes();
    REQUIRE(emotes.size() == 1);
    CHECK(emotes[0].sender == kOther);
    CHECK(emotes[0].emoteId == 101);
    CHECK(emotes[0].emoteNum == net::language::kCommon);
    CHECK(emotes[0].targetName == "Owtwo");
    CHECK(emotes[0].at > 0);
    CHECK(s.takeTextEmotes().empty()); // taking clears, as with chat lines
    CHECK(s.takeChatLines().empty());  // a text emote is not a chat line until the UI formats it
}

TEST_CASE("session: SMSG_MESSAGECHAT and SMSG_GM_MESSAGECHAT land in takeChatLines, cleared by it") {
    SessionFixture f;
    auto& s = f.session();

    f.deliver(opcode::SMSG_MESSAGECHAT, sayFrom(kOther, "hello from another player"));
    auto lines = s.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].sender == 0x11);
    CHECK(lines[0].type == net::ChatType::Say);
    CHECK(lines[0].senderName.empty()); // the sender's name comes from the name cache
    CHECK(lines[0].text == "hello from another player");
    CHECK(lines[0].at > 0); // the client clock, so a name over a head lines up
    CHECK_FALSE(lines[0].notification);
    CHECK(s.takeChatLines().empty()); // taken once

    // A GM line (0x3B3) names its sender: the same reader, told it is a GM's own chat.
    ow::core::ByteWriter gm;
    gm.put(std::uint8_t{std::to_underlying(net::ChatType::Say)});
    gm.put(net::language::kCommon);
    gm.put(kOther).put(std::uint32_t{0});
    sized(gm, "Chetta");
    gm.put(kOther);
    sized(gm, "the server will be restarted");
    gm.put(std::uint8_t{1}); // the sender is a GM
    f.deliver(opcode::SMSG_GM_MESSAGECHAT, std::move(gm).data());
    lines = s.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].type == net::ChatType::Say);
    CHECK(lines[0].senderName == "Chetta");
    CHECK(lines[0].text == "the server will be restarted");
    CHECK_FALSE(lines[0].notification);
}

TEST_CASE("session: channel join and leave lines are what we know our channels by") {
    SessionFixture f;
    auto& s = f.session();
    CHECK(s.joinedChannels().empty());

    // The join notice's text *is* the channel name (chat_test.cpp:169).
    ow::core::ByteWriter join;
    join.put(std::uint8_t{std::to_underlying(net::ChatType::ChannelJoin)});
    join.put(net::language::kUniversal);
    join.put(std::uint64_t{0}).put(std::uint32_t{0}).put(std::uint64_t{0}); // the server, to nobody
    sized(join, "Trade");
    join.put(std::uint8_t{0});
    const auto joinPacket = std::move(join).data();
    f.deliver(opcode::SMSG_MESSAGECHAT, joinPacket);
    CHECK(s.joinedChannels() == std::vector<std::string>{"Trade"});
    {
        const auto lines = s.takeChatLines();
        REQUIRE(lines.size() == 1);
        CHECK(lines[0].type == net::ChatType::ChannelJoin);
        CHECK(lines[0].text == "Trade");
        CHECK_FALSE(lines[0].notification);
    }

    // A repeat join does not duplicate the channel; leaving takes it off again.
    f.deliver(opcode::SMSG_MESSAGECHAT, joinPacket);
    CHECK(s.joinedChannels().size() == 1);
    CHECK(s.takeChatLines().size() == 1);

    ow::core::ByteWriter leave;
    leave.put(std::uint8_t{std::to_underlying(net::ChatType::ChannelLeave)});
    leave.put(net::language::kUniversal);
    leave.put(std::uint64_t{0}).put(std::uint32_t{0}).put(std::uint64_t{0});
    sized(leave, "Trade");
    leave.put(std::uint8_t{0});
    const auto leavePacket = std::move(leave).data();
    f.deliver(opcode::SMSG_MESSAGECHAT, leavePacket);
    CHECK(s.joinedChannels().empty());
    {
        const auto lines = s.takeChatLines();
        REQUIRE(lines.size() == 1);
        CHECK(lines[0].type == net::ChatType::ChannelLeave);
    }
    // A leave for a channel we were never on changes nothing.
    f.deliver(opcode::SMSG_MESSAGECHAT, leavePacket);
    CHECK(s.joinedChannels().empty());
    CHECK(s.takeChatLines().size() == 1); // the line is still shown
}

TEST_CASE("session: joinChannel and leaveChannel send the channel packets; the notify answers") {
    SessionFixture f;
    auto& s = f.session();

    // An empty name sends nothing (T-0267: FrameXML's /join prints its help for one). A custom channel goes out
    // with id 0 (T-0329: 0x00507A80 fills the id only from a ChatChannels row with that name).
    CHECK_FALSE(s.joinChannel(""));
    CHECK(f.sent(opcode::CMSG_JOIN_CHANNEL).empty());
    f.transport().clearSent();
    REQUIRE(s.joinChannel("General"));
    const auto joins = f.sent(opcode::CMSG_JOIN_CHANNEL);
    REQUIRE(joins.size() == 1);
    ow::core::ByteReader r(joins[0]);
    CHECK(r.get<std::uint32_t>() == net::channelId("General").value_or(0)); // the id first
    CHECK(r.get<std::uint8_t>() == 0);                                      // two zero bytes (net/chat.cpp)
    CHECK(r.get<std::uint8_t>() == 0);
    CHECK(r.cstring() == "General"); // then the name and the (empty) password
    CHECK(r.cstring() == "");

    // The answer (0x02 we joined): membership, plus a line for the chat.
    f.transport().clearSent();
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, youJoined("General"));
    CHECK(s.joinedChannels() == std::vector<std::string>{"General"});
    auto lines = s.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].type == net::ChatType::Notification);
    CHECK(lines[0].sender == 0);
    CHECK(lines[0].text == "Joined channel: [General]");
    CHECK(lines[0].notification);
    // A repeat notice does not duplicate the channel, but it is shown again.
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, youJoined("General"));
    CHECK(s.joinedChannels().size() == 1);
    CHECK(s.takeChatLines().size() == 1);

    // Somebody else joins (0x00): no name yet, so the client (and we) say "Someone", and the name
    // query has gone out. The guid is a full u64 here (FUN_00504460), not a packed one.
    f.transport().clearSent();
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, [&](std::string_view name) {
        ow::core::ByteWriter w;
        w.put(std::uint8_t{0x00}).cstring(name).put(kOther);
        return std::move(w).data();
    }("General"));
    CHECK(f.sent(opcode::CMSG_NAME_QUERY).size() == 1); // a full guid comes back with the response
    lines = s.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].text == "Someone joined [General]");

    // We ask to leave: the id, then the name (no zero bytes this time); an empty name sends nothing.
    f.transport().clearSent();
    s.leaveChannel("");
    s.leaveChannel("General");
    const auto leaves = f.sent(opcode::CMSG_LEAVE_CHANNEL);
    REQUIRE(leaves.size() == 1);
    ow::core::ByteReader l(leaves[0]);
    CHECK(l.get<std::uint32_t>() == net::channelId("General").value_or(0));
    CHECK(l.cstring() == "General");
    CHECK(s.joinedChannels().size() == 1); // still on it until the server says otherwise

    // The answer (0x03): the channel is gone, the line says so.
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, youLeft("General"));
    CHECK(s.joinedChannels().empty());
    lines = s.takeChatLines();
    REQUIRE(lines.size() == 1); // our leave; the other player's join was taken above
    CHECK(lines[0].text == "Left channel: [General]");
    CHECK(lines[0].notification);
}

TEST_CASE("session: entering the world asks for every channel's list; SMSG_CHANNEL_LIST confirms membership") {
    SessionFixture f;
    auto& s = f.session();

    // Passed the first world update (checkLifeState): one CMSG_CHANNEL_LIST per ChatChannels.dbc
    // channel, which is the only way to learn which ones we are on.
    CHECK(f.sent(opcode::CMSG_CHANNEL_LIST).size() == net::channels().size());

    // The server answers for a channel we are on: membership, as SMSG_CHANNEL_LIST means that.
    ow::core::ByteWriter list;
    list.put(std::uint8_t{1});
    list.cstring("General");
    list.put(std::uint8_t{3}).put(std::uint32_t{1});
    list.put(SessionFixture::kSelf).put(std::uint8_t{0});
    f.deliver(opcode::SMSG_CHANNEL_LIST, std::move(list).data());
    CHECK(s.joinedChannels() == std::vector<std::string>{"General"});
    CHECK(s.takeChatLines().empty()); // the list is not a chat line

    // A second answer for the same channel does not duplicate it.
    ow::core::ByteWriter again;
    again.put(std::uint8_t{1});
    again.cstring("General");
    again.put(std::uint8_t{3}).put(std::uint32_t{0});
    f.deliver(opcode::SMSG_CHANNEL_LIST, std::move(again).data());
    CHECK(s.joinedChannels().size() == 1);
}

TEST_CASE("session: a chat that did not happen is a notification line, as a lost packet would not be") {
    SessionFixture f;
    auto& s = f.session();

    // SMSG_NOTIFICATION (0x1CB): one bare line of server text.
    ow::core::ByteWriter note;
    note.cstring("You are not in the right place for that.");
    f.deliver(opcode::SMSG_NOTIFICATION, std::move(note).data());

    // SMSG_CHAT_PLAYER_NOT_FOUND (0x2A9) names who did not get the whisper; wrong faction (0x219)
    // carries nothing; restricted (0x2FD) a kind byte.
    ow::core::ByteWriter notFound;
    notFound.cstring("Owshield");
    f.deliver(opcode::SMSG_CHAT_PLAYER_NOT_FOUND, std::move(notFound).data());
    f.deliver(opcode::SMSG_CHAT_WRONG_FACTION, {});
    ow::core::ByteWriter restricted;
    restricted.put(std::uint8_t{2}); // profanity
    f.deliver(opcode::SMSG_CHAT_RESTRICTED, std::move(restricted).data());

    const auto lines = s.takeChatLines();
    REQUIRE(lines.size() == 4);
    for (const auto& line : lines) {
        CHECK(line.sender == 0);
        CHECK(line.type == net::ChatType::Notification);
        CHECK(line.notification); // these are the client's own lines, not the server's chat
    }
    CHECK(lines[0].text == "You are not in the right place for that.");
    CHECK(lines[1].text == "Player Owshield not found.");
    CHECK(lines[2].text == "You cannot whisper across factions.");
    CHECK(lines[3].text == "Your message was blocked by the profanity filter.");
    CHECK(s.takeChatLines().empty()); // each shown once
}

TEST_CASE("session: the client's channel table numbers our channels; the notices carry the slot (T-0329)") {
    SessionFixture f;
    auto& s = f.session();
    // Asking takes the lowest free slot (orig: 0x005076B0), not yet active; a custom channel has id 0.
    REQUIRE(s.joinChannel("OwChatTest"));
    REQUIRE(s.joinChannel("General"));
    REQUIRE(s.chatChannels().size() == 2);
    CHECK(s.chatChannels()[0].number == 1);
    CHECK(s.chatChannels()[0].zoneId == 0);
    CHECK_FALSE(s.chatChannels()[0].active);
    CHECK(s.chatChannels()[1].number == 2);
    CHECK(s.chatChannels()[1].zoneId == 1);
    const auto joins = f.sent(opcode::CMSG_JOIN_CHANNEL);
    REQUIRE(joins.size() == 2);
    ow::core::ByteReader custom(joins[0]);
    CHECK(custom.get<std::uint32_t>() == 0);
    // YOU_JOINED makes the slot active and tells the frames with the slot as it is then.
    // A custom channel's notices carry id 0, so the slot is found by name (0x004FDFC0; by id 0x004FE020 otherwise).
    const auto customJoined = channelNotice(0x02, "OwChatTest", {0x18, 0, 0, 0, 0, 0, 0, 0, 0});
    const auto customLeft = channelNotice(0x03, "OwChatTest", {0, 0, 0, 0, 0});
    (void)s.takeChatLines();
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, customJoined);
    CHECK(s.chatChannels()[0].active);
    CHECK_FALSE(s.chatChannels()[1].active); // General is still only asked for
    auto lines = s.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].origin == ow::client::Session::ChatLine::Origin::ChannelNotice);
    CHECK(lines[0].notice == "YOU_JOINED");
    CHECK(lines[0].channel.value_or(ow::client::Session::ChatChannel{}).number == 1);
    // The same notice again: the slot was active, so the client's word is YOU_CHANGED.
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, customJoined);
    lines = s.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].notice == "YOU_CHANGED");
    // YOU_LEFT frees the slot (0x00507A30) after the line took its number; the next join takes slot 1 again.
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, customLeft);
    lines = s.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].notice == "YOU_LEFT");
    CHECK(lines[0].channel.value_or(ow::client::Session::ChatChannel{}).number == 1);
    CHECK(s.chatChannels()[0].number == 0);
    REQUIRE(s.joinChannel("Other"));
    CHECK(s.chatChannels()[0].number == 1);
    CHECK(s.chatChannels()[0].name == "Other");
    // Ten slots at most: the eleventh join sends nothing (the client's error 0x1BA).
    for (int i = 0; i < 8; ++i) {
        REQUIRE(s.joinChannel("Custom" + std::to_string(i)));
    }
    f.transport().clearSent();
    CHECK_FALSE(s.joinChannel("OneTooMany"));
    CHECK(f.sent(opcode::CMSG_JOIN_CHANNEL).empty());
}

TEST_CASE("session: our own channel list queries answer quietly; the client's NOT_MEMBER is a notice (T-0329)") {
    SessionFixture f;
    auto& s = f.session();
    (void)s.takeChatLines();
    // The login's CHANNEL_LIST queries are ours, not the client's: their NOT_MEMBER answers show nothing.
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, channelNotice(0x05, "General", {}));
    CHECK(s.takeChatLines().empty());
    // Asked about once only: a second NOT_MEMBER for it is the client's CHAT_MSG_CHANNEL_NOTICE.
    f.deliver(opcode::SMSG_CHANNEL_NOTIFY, channelNotice(0x05, "General", {}));
    const auto lines = s.takeChatLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].notice == "NOT_MEMBER");
    CHECK(lines[0].channelName == "General");
}

TEST_CASE("session: a refused chat carries the client's game error; SMSG_NOTIFICATION its own origin (T-0329)") {
    SessionFixture f;
    auto& s = f.session();
    (void)s.takeChatLines();
    using Origin = ow::client::Session::ChatLine::Origin;
    ow::core::ByteWriter notFound;
    notFound.cstring("Nobody");
    f.deliver(opcode::SMSG_CHAT_PLAYER_NOT_FOUND, std::move(notFound).data());
    ow::core::ByteWriter restricted;
    restricted.put(std::uint8_t{2}); // error 0x1EF + 2: ERR_MAIL_REACHED_CAP, a UI error in the client's table
    f.deliver(opcode::SMSG_CHAT_RESTRICTED, std::move(restricted).data());
    ow::core::ByteWriter note;
    note.cstring("Unknown command");
    f.deliver(opcode::SMSG_NOTIFICATION, std::move(note).data());
    const auto lines = s.takeChatLines();
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].origin == Origin::ChatError);
    CHECK(lines[0].notice == "ERR_CHAT_PLAYER_NOT_FOUND_S");
    CHECK(lines[0].noticeArg == "Nobody");
    CHECK(lines[0].errorInChat);
    CHECK(lines[1].notice == "ERR_MAIL_REACHED_CAP");
    CHECK_FALSE(lines[1].errorInChat);
    CHECK(lines[2].origin == Origin::Notification);
}
