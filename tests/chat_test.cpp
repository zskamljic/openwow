#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/net/chat.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

using namespace ow::net;

namespace {

// A u32-prefixed string the way both ends write it: the length counts the terminator, and the
// terminator is really on the wire (AzerothCore's operator<<(std::string_view) appends it).
void sized(ow::core::ByteWriter& w, std::string_view s) {
    w.put(static_cast<std::uint32_t>(s.size() + 1));
    w.cstring(s);
}

// A player guid (0x40000000 in the high bits) and a creature guid, as the high bits look on the wire.
constexpr std::uint64_t kPlayer = 0x00000000000003EB;
constexpr std::uint64_t kCreature = 0xF130000000000002;

} // namespace

TEST_CASE("net: CMSG_MESSAGECHAT is type, language, the text") {
    // Script_SendChatMessage (0x0050D170): PutUInt32(0x95), type, language, and only for a whisper
    // or a channel a CString in front of the message.
    const auto payload = buildChatMessage({static_cast<std::uint8_t>(ChatType::Say), language::kCommon, {}, "hi there"});
    ow::core::ByteReader r(payload);
    CHECK(r.get<std::uint32_t>() == static_cast<std::uint32_t>(ChatType::Say));
    CHECK(r.get<std::uint32_t>() == language::kCommon);
    CHECK(r.cstring() == "hi there");
    CHECK(r.remaining() == 0);
}

TEST_CASE("net: a whisper carries the target's name in front of the text") {
    // The target is a *name*, not a guid (the client writes the string the caller gave it and the
    // server reads a CString).
    const auto payload =
        buildChatMessage({static_cast<std::uint8_t>(ChatType::Whisper), language::kCommon, "Owtwo", "psst"});
    ow::core::ByteReader r(payload);
    CHECK(r.get<std::uint32_t>() == static_cast<std::uint32_t>(ChatType::Whisper));
    CHECK(r.get<std::uint32_t>() == language::kCommon);
    CHECK(r.cstring() == "Owtwo");
    CHECK(r.cstring() == "psst");
    CHECK(r.remaining() == 0);
    // A channel message carries the channel *name* the same way.
    CHECK(chatHasTarget(static_cast<std::uint8_t>(ChatType::Channel)));
    CHECK(chatHasTarget(static_cast<std::uint8_t>(ChatType::Whisper)));
    CHECK_FALSE(chatHasTarget(static_cast<std::uint8_t>(ChatType::Yell)));
}

TEST_CASE("net: SMSG_MESSAGECHAT, a plain say") {
    // The common shape: type, language, sender, the flags word, the receiver guid, the text, the tag.
    ow::core::ByteWriter w;
    w.put(std::uint8_t{static_cast<std::uint8_t>(ChatType::Say)});
    w.put(language::kCommon);
    w.put(kPlayer);
    w.put(std::uint32_t{0});       // "some flags"
    w.put(kPlayer);               // receiver
    sized(w, "hello");
    w.put(std::uint8_t{0});       // chat tag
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
    w.put(std::uint8_t{static_cast<std::uint8_t>(ChatType::MonsterYell)});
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
    w.put(std::uint8_t{static_cast<std::uint8_t>(ChatType::MonsterWhisper)});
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
    pet.put(std::uint8_t{static_cast<std::uint8_t>(ChatType::MonsterWhisper)});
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
    w.put(std::uint8_t{static_cast<std::uint8_t>(ChatType::Channel)});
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
    w.put(std::uint8_t{static_cast<std::uint8_t>(ChatType::ChannelJoin)});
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
    w.put(std::uint8_t{static_cast<std::uint8_t>(ChatType::Say)});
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
    CHECK_FALSE(parseChatMessage(buildChatMessage({static_cast<std::uint8_t>(ChatType::Say), 7, {}, "x"}),
                                 true).has_value());
}

TEST_CASE("net: SMSG_MESSAGECHAT, an achievement carries its id at the end") {
    ow::core::ByteWriter w;
    w.put(std::uint8_t{static_cast<std::uint8_t>(ChatType::Achievement)});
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
    const std::vector<std::uint8_t> headOnly = {0x01, 0x07, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                               0,   0,   0, 0, 0, 0, 0, 0};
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