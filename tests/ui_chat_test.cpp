/// @file ui_chat_test.cpp
/// The chat frame's side of the client (T-0329; docs/re/chat-frame.md): the events a chat line fires (their
/// thirteen arguments as the original's CHAT_MSG_SAY carried them, measured), the chat windows' and colours'
/// defaults, SendChatMessage and the channel functions, and ScrollingMessageFrame's message log.
#include "ui_fixture.hpp"

#include "ow/net/chat.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/widget.hpp"

#include <doctest/doctest.h>

#include <format>
#include <map>
#include <string>
#include <variant>
#include <vector>

using ow::test::UiFixture;
using ow::ui::ChatLineView;

namespace {

constexpr std::uint64_t kPlayer = 0x3EB; // Owtwo's guid in the measured run
constexpr std::uint64_t kOther = 0x3EC;

struct ChatWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::vector<ow::ui::ChatChannelView> slots;
    std::vector<std::string> sent;
    std::vector<ChatLineView> lines;

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return 0; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& /*unit*/) const override { return {}; }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 3; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }

    std::vector<ChatLineView> takeChatLines() override { return std::exchange(lines, {}); }
    std::vector<ow::ui::ChatChannelView> chatChannels() const override { return slots; }
    std::string_view playerName(std::uint64_t guid) const override {
        if (guid == kPlayer) {
            return "Owtwo";
        }
        return guid == kOther ? "Owshield" : "";
    }
    std::string languageName(std::uint32_t id) const override { return id == 7 ? "Common" : ""; }
    std::uint32_t defaultLanguage() const override { return 7; }
    std::vector<std::uint32_t> languages() const override { return {7}; }
    void sendChat(std::uint8_t type, std::uint32_t language, std::string_view target, std::string_view text) override {
        sent.push_back(std::format("{:#x} {} [{}] {}", type, language, target, text));
    }
    bool joinChannel(std::string_view name, std::string_view password) override {
        sent.push_back(std::format("join {} {}", name, password));
        return true;
    }
    void leaveChannel(std::string_view name) override { sent.push_back(std::format("leave {}", name)); }
};

std::string show(const ow::ui::EventArg& a) {
    if (std::holds_alternative<std::monostate>(a)) {
        return "nil";
    }
    if (const auto* s = std::get_if<std::string>(&a)) {
        return *s;
    }
    if (const auto* b = std::get_if<bool>(&a)) {
        return *b ? "true" : "false";
    }
    return std::format("{}", std::get<double>(a));
}
// An event as the original's trace printed it: name|arg1|arg2|...
std::string joined(const ow::ui::ChatState::Event& e) {
    std::string out = e.name;
    for (const auto& a : e.args) {
        out += "|" + show(a);
    }
    return out;
}

const auto kGlobalText = [](std::string_view key) -> std::string {
    if (key == "ERR_CHAT_PLAYER_NOT_FOUND_S") {
        return "No player named '%s' is currently playing.";
    }
    if (key == "CHAT_SAY_UNKNOWN") {
        return "says something unintelligible.";
    }
    return std::string(key);
};

ChatLineView chat(std::uint8_t type, std::uint64_t sender, std::string text) {
    ChatLineView line;
    line.type = type;
    line.language = 0; // a GM's chat comes as Universal, which has no Languages row (the measured run)
    line.sender = sender;
    line.receiver = sender; // AzerothCore's receiver for a say is the sender
    line.text = std::move(text);
    return line;
}

} // namespace

TEST_CASE("chat: a say's thirteen arguments are the original's (measured CHAT_MSG_SAY)") {
    const ChatWorld world;
    ow::ui::ChatState state;
    // Line ids count every line before it; the measured one was the 13th.
    for (int i = 0; i < 12; ++i) {
        (void)state.lineEvents(world, chat(0x00, 0, "server line"), kGlobalText);
    }
    const auto events = state.lineEvents(world, chat(0x01, kPlayer, "hello there"), kGlobalText);
    REQUIRE(events.size() == 1);
    CHECK(joined(events[0]) == "CHAT_MSG_SAY|hello there|Owtwo|||Owtwo||0|0||0|13|0x00000000000003EB|0");
}

TEST_CASE("chat: whispers, channels, notices, errors and the MOTD") {
    ChatWorld world;
    world.slots.push_back({.number = 1, .name = "General - Elwynn Forest", .zoneId = 1, .instance = 0, .active = true});
    ow::ui::ChatState state;
    const auto one = [&](const ChatLineView& line) {
        const auto events = state.lineEvents(world, line, kGlobalText);
        return events.empty() ? std::string("<none>") : joined(events.front());
    };
    // WHISPER_FOREIGN fires WHISPER; the chat tag's bits are the flags (1 AFK, 2 DND, 4 GM, 0x10 DEV).
    auto whisper = chat(0x08, kOther, "psst");
    whisper.chatTag = 4;
    CHECK(one(whisper) == "CHAT_MSG_WHISPER|psst|Owshield|||Owshield|GM|0|0||0|1|0x00000000000003EC|0");
    // A channel line: "N. name" and the slot's zone id, number and name (measured: 1|1|General - Elwynn Forest).
    auto channel = chat(0x11, kPlayer, "chan msg");
    channel.channelName = "General - Elwynn Forest";
    channel.language = 7;
    CHECK(one(channel) == "CHAT_MSG_CHANNEL|chan msg|Owtwo|Common|1. General - Elwynn Forest|Owtwo||1|1|General - "
                          "Elwynn Forest|0|2|0x00000000000003EB|0");
    // Our channel's notice: the word, the slot as the notice found it (measured YOU_JOINED).
    ChatLineView notice;
    notice.origin = ChatLineView::Origin::ChannelNotice;
    notice.notice = "YOU_JOINED";
    notice.channelName = "LocalDefense - Elwynn Forest";
    notice.channel = ow::ui::ChatChannelView{
        .number = 3,
        .name = "LocalDefense - Elwynn Forest",
        .zoneId = 22,
        .instance = 0,
        .active = true,
    };
    CHECK(one(notice) == "CHAT_MSG_CHANNEL_NOTICE|YOU_JOINED|||3. LocalDefense - Elwynn Forest|||22|3|LocalDefense - "
                         "Elwynn Forest|0|3||0");
    // The MOTD: a SYSTEM line with "MOTD" for the flags (measured).
    ChatLineView motd;
    motd.origin = ChatLineView::Origin::Motd;
    motd.text = "Welcome to an AzerothCore server.";
    CHECK(one(motd) == "CHAT_MSG_SYSTEM|Welcome to an AzerothCore server.|||||MOTD|0|0||0|4||0");
    // SMSG_NOTIFICATION is no chat line but UI_ERROR_MESSAGE, and takes no line id.
    ChatLineView notification;
    notification.origin = ChatLineView::Origin::Notification;
    notification.text = "Unknown command";
    CHECK(one(notification) == "UI_ERROR_MESSAGE|Unknown command");
    // A refused whisper: the game error's text as a SYSTEM line.
    ChatLineView error;
    error.origin = ChatLineView::Origin::ChatError;
    error.notice = "ERR_CHAT_PLAYER_NOT_FOUND_S";
    error.noticeArg = "Nobody";
    CHECK(one(error) == "CHAT_MSG_SYSTEM|No player named 'Nobody' is currently playing.||||||0|0||0|5||0");
    error.errorInChat = false;
    error.notice = "ERR_MAIL_REACHED_CAP";
    CHECK(one(error) == "UI_ERROR_MESSAGE|ERR_MAIL_REACHED_CAP");
    // A game error whose text is filled in already (the cast refusals): as it is.
    CHECK(one(ow::ui::uiErrorLine({}, "Not enough mana")) == "UI_ERROR_MESSAGE|Not enough mana");
    // Another player's channel join has no text and still fires (measured: CHAT_MSG_CHANNEL_JOIN||Owshield||6.
    // OwChatTest|||0|6|OwChatTest|0|104|0x00000000000003EC|0).
    world.slots.push_back({.number = 6, .name = "OwChatTest", .zoneId = 0, .instance = 0, .active = true});
    auto join = chat(0x12, kOther, "");
    join.receiver = 0;
    join.channelName = "OwChatTest";
    CHECK(one(join) == "CHAT_MSG_CHANNEL_JOIN||Owshield||6. OwChatTest|||0|6|OwChatTest|0|6|0x00000000000003EC|0");
    // An empty say is the "says something unintelligible" emote.
    CHECK(one(chat(0x01, kOther, "")) ==
          "CHAT_MSG_EMOTE|says something unintelligible.|Owshield|||Owshield||0|0||0|7|0x00000000000003EC|0");
}

TEST_CASE("chat: the event names follow the client's table, 7 and 8 both WHISPER") {
    CHECK(ow::ui::chatEventName(0x00) == "CHAT_MSG_SYSTEM");
    CHECK(ow::ui::chatEventName(0x08) == "CHAT_MSG_WHISPER");
    CHECK(ow::ui::chatEventName(0x15) == "CHAT_MSG_CHANNEL_NOTICE");
    CHECK(ow::ui::chatEventName(0x2F).empty()); // BATTLENET: the client's id has no name
    CHECK(ow::ui::chatEventName(0x33) == "CHAT_MSG_PARTY_LEADER");
    CHECK(ow::ui::chatEventName(0x3E).empty());
    CHECK(ow::ui::sendableChatType("say") == 0x01);
    CHECK(ow::ui::sendableChatType("CHANNEL") == 0x11);
    CHECK_FALSE(ow::ui::sendableChatType("SYSTEM").has_value());
}

namespace {

struct ChatUi : UiFixture {
    ChatWorld world;
    ChatUi() : UiFixture(ow::ui::kGameFrameTypes) {
        script->registerGameApi();
        script->environment().world = &world;
        // Every line 12 units high, wrapped at nothing: enough for the message frame's layout.
        script->textSize = [](const ow::ui::FontSpec& /*font*/, std::string_view /*text*/, float /*wrap*/,
                              float /*scale*/) { return std::optional(std::pair{100.0f, 12.0f}); };
        files["T.toc"] = "A.xml\n";
        files["A.xml"] = R"(<Ui>
  <Font name="TestFont" font="Fonts\ARIALN.TTF"><FontHeight><AbsValue val="14"/></FontHeight></Font>
  <ScrollingMessageFrame name="Log" displayDuration="120.0" maxLines="128" hidden="false">
    <Size><AbsDimension x="200" y="50"/></Size>
    <Anchors><Anchor point="CENTER"/></Anchors>
    <FontString inherits="TestFont" justifyH="LEFT"/>
  </ScrollingMessageFrame>
</Ui>)";
        load("T.toc");
        CHECK(vm.errors().empty());
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

} // namespace

TEST_CASE("chat api: the windows and colours start as the original's without a chat-cache.txt") {
    ChatUi ui;
    // Measured (GetChatWindowInfo in the original; its names come from FrameXML's Lua, so they are "" here).
    CHECK(ui.eval("local n, s, r, g, b, a, shown, locked, docked, u = GetChatWindowInfo(1) out = "
                  "string.format('%q %d %d %d %d %.3f %s %s %s %s', n, s, r, g, b, a, tostring(shown), "
                  "tostring(locked), tostring(docked), tostring(u))") == R"("" 0 0 0 0 0.157 1 1 1 nil)");
    CHECK(ui.eval("local _, _, _, _, _, _, shown, _, docked = GetChatWindowInfo(2) out = tostring(shown) .. ' ' .. "
                  "docked") == "1 2");
    CHECK(ui.eval("out = table.concat({GetChatWindowSavedDimensions(3)}, ' ')") == "430 120");
    CHECK(ui.eval("out = select('#', GetChatWindowSavedPosition(1))") == "0");
    CHECK(ui.eval("out = select('#', GetChatWindowMessages(1)) .. ' ' .. table.concat({GetChatWindowMessages(2)}, "
                  "' ')") == "40 OPENING TRADESKILLS PET_INFO COMBAT_XP_GAIN COMBAT_HONOR_GAIN COMBAT_MISC_INFO");
    CHECK(ui.eval("out = GetChatTypeIndex('SAY') .. ' ' .. GetChatTypeIndex('CHANNEL1') .. ' ' .. "
                  "GetChatTypeIndex('BOGUS')") == "2 63 0");
    // The colour events the login fires (UPDATE_CHAT_COLOR, then by class), 72 types.
    const auto events = ui.script->environment().chat.settingsEvents();
    REQUIRE(events.size() == 1 + 72 * 2);
    CHECK(joined(events[0]) == "UPDATE_CHAT_WINDOWS");
    CHECK(joined(events[3]).starts_with("UPDATE_CHAT_COLOR|SAY|1|1|1"));
    CHECK(joined(events[4]) == "UPDATE_CHAT_COLOR_NAME_BY_CLASS|SAY|false");
    CHECK(joined(events.back()) == "UPDATE_CHAT_COLOR_NAME_BY_CLASS|CHANNEL10|false");
}

TEST_CASE("chat api: SendChatMessage, channels and languages") {
    ChatUi ui;
    ui.world.slots.push_back({.number = 1, .name = "OwChatTest", .zoneId = 0, .instance = 0, .active = true});
    CHECK(ui.eval("SendChatMessage('hello') SendChatMessage('psst', 'WHISPER', nil, 'Owtwo') "
                  "SendChatMessage('chan', 'CHANNEL', nil, '1') SendChatMessage('nope', 'CHANNEL', nil, '2') "
                  "SendChatMessage('') SendChatMessage('|cffff0000red|r and ||') out = ''") == "");
    CHECK(ui.world.sent == std::vector<std::string>{"0x1 7 [] hello", "0x7 7 [Owtwo] psst", "0x11 7 [OwChatTest] chan",
                                                    "0x1 7 [] |cffff0000red|r and ||"});
    CHECK(ui.eval("SendChatMessage('x', 'WHISPER')").contains("Whisper message missing target player!"));
    CHECK(ui.eval("SendChatMessage('x', 'NOPE')").contains("Unknown chat type"));
    CHECK(ui.eval("SendChatMessage('bad |q escape')").contains("Invalid escape code in chat message"));
    CHECK(ui.eval("out = table.concat({GetChannelName(1)}, ' ') .. '/' .. tostring(GetChannelName(2)) .. '/' .. "
                  "table.concat({GetChannelList()}, ' ')") == "1 OwChatTest 0/0/1 OwChatTest");
    ui.world.sent.clear();
    CHECK(ui.eval("local id, name = JoinChannelByName('General', nil, 1) out = id .. ' ' .. tostring(name) .. ' ' .. "
                  "select('#', JoinChannelByName('two words'))") == "1 General 0");
    CHECK(ui.world.sent == std::vector<std::string>{"join General "});
    CHECK(ui.eval("out = table.concat({GetChatWindowChannels(1)}, ' ')") == "General 1");
    CHECK(ui.eval("out = GetDefaultLanguage() .. GetNumLanguages() .. GetLanguageByIndex(1)") == "Common1Common");
}

TEST_CASE("scrolling message frame: the original's defaults; its <FontString> is the lines' font, no region") {
    ChatUi ui;
    CHECK(ui.eval("local f = CreateFrame('ScrollingMessageFrame') out = string.format('%d %s %d %d %s %s %s %s', "
                  "f:GetMaxLines(), tostring(f:GetFading()), f:GetTimeVisible(), f:GetFadeDuration(), "
                  "f:GetInsertMode(), f:GetJustifyH(), tostring(f:GetIndentedWordWrap()), "
                  "tostring(f:GetHyperlinksEnabled())) .. ' ' .. select('#', f:GetFont())") ==
          "8 1 10 3 BOTTOM CENTER nil 1 0");
    CHECK(ui.eval("out = Log:GetMaxLines() .. ' ' .. Log:GetTimeVisible() .. ' ' .. Log:GetJustifyH() .. ' ' .. "
                  "select(2, Log:GetFont()) .. ' ' .. select('#', Log:GetRegions())") == "128 120 LEFT 14 0");
}

TEST_CASE("scrolling message frame: lines kept, the ring's line, scrolling as measured") {
    ChatUi ui;
    // Measured: max 3 and five adds keep three, the newest in ring slot 1; Clear leaves -1.
    CHECK(ui.eval("local f = CreateFrame('ScrollingMessageFrame') f:SetMaxLines(3) for i = 1, 5 do f:AddMessage('m' "
                  ".. i, 1, 0, 0, 7) end out = f:GetNumMessages() .. ' ' .. f:GetCurrentLine() .. ' ' .. "
                  "f:GetMessageInfo(1) f:Clear() out = out .. ' ' .. f:GetNumMessages() .. ' ' .. "
                  "f:GetCurrentLine()") == "3 1 m3 0 -1");
    // 50 units of 12-unit lines show four; scrolled up, a new message keeps the view (offset 2 -> 3) once drawn.
    CHECK(ui.eval("for i = 1, 10 do Log:AddMessage('m' .. i) end out = Log:GetNumLinesDisplayed() .. ' ' .. "
                  "tostring(Log:AtTop()) .. ' ' .. tostring(Log:AtBottom())") == "4 nil 1");
    ui.script->layoutMessageLogs(); // a frame drawn
    CHECK(ui.eval("Log:SetScrollOffset(2) Log:AddMessage('x') out = Log:GetCurrentScroll()") == "3");
    CHECK(ui.eval("Log:SetScrollOffset(40) out = Log:GetCurrentScroll() .. ' ' .. tostring(Log:AtTop())") == "10 1");
    CHECK(ui.eval("Log:ScrollToBottom() Log:ScrollUp() out = Log:GetCurrentScroll() Log:PageUp() out = out .. ' ' .. "
                  "Log:GetCurrentScroll() Log:ScrollDown() out = out .. ' ' .. Log:GetCurrentScroll()") == "1 5 4");
    // At the bottom a new message is followed.
    CHECK(ui.eval("Log:ScrollToBottom() Log:AddMessage('y') out = Log:GetCurrentScroll()") == "0");
    const ow::ui::Frame* log = ui.registry.findFrame("Log");
    REQUIRE(log != nullptr);
    REQUIRE(log->messageLog.lines.size() >= 4);
    CHECK(log->messageLog.lines[0]->text == "y");                   // the newest at the bottom
    CHECK(log->messageLog.lines[0]->font.color == glm::vec4(1.0f)); // the font's colour without r, g, b
}
