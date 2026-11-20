/// @file chat_api.cpp
/// The chat functions (T-0329; docs/re/chat-frame.md): the chat windows' settings and the chat types' colours
/// (FrameScript::Environment::chat), sending chat, the channels and the languages (environment.world).

#include "lua_helpers.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/net/chat.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/emotes.hpp"
#include "ow/ui/game_world.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace ow::ui {

namespace {

using lua::owner;

ChatState& chat(lua_State* L) { return owner(L).environment().chat; }
GameWorld* world(lua_State* L) { return owner(L).environment().world; }

// The window argument: 1..10, else null (the client answers nothing for another).
ChatWindowSettings* windowArg(lua_State* L, const char* usage) {
    const int index = lua::checkInt(L, 1, usage);
    if (index < 1 || index > 10) {
        return nullptr;
    }
    return &chat(L).windows[static_cast<std::size_t>(index - 1)];
}

// --- the chat windows (orig: the table at 0x00BCF0B0) ---------------------------------------------------------

// GetChatWindowInfo(index) (orig: 0x004FBD90): name, font size, r, g, b, alpha, shown, locked, docked (nil for 0),
// uninteractable.
int getChatWindowInfo(lua_State* L) {
    const ChatWindowSettings* w = windowArg(L, "Usage: GetChatWindowInfo(index)");
    if (w == nullptr) {
        return 0;
    }
    lua_pushstring(L, w->name.c_str());
    lua_pushnumber(L, w->fontSize);
    lua_pushnumber(L, w->color.r);
    lua_pushnumber(L, w->color.g);
    lua_pushnumber(L, w->color.b);
    lua_pushnumber(L, w->color.a);
    lua::pushFlag(L, w->shown);
    lua::pushFlag(L, w->locked);
    if (w->docked != 0) {
        lua_pushnumber(L, w->docked);
    } else {
        lua_pushnil(L);
    }
    lua::pushFlag(L, w->uninteractable);
    return 10;
}
// SetChatWindowName(index, "name") (orig: 0x004FC330): at most 127 bytes kept.
int setChatWindowName(lua_State* L) {
    ChatWindowSettings* w = windowArg(L, R"(Usage: SetChatWindowName(index, "name"))");
    if (w != nullptr) {
        w->name = std::string(lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "").substr(0, 127);
    }
    return 0;
}
int setChatWindowSize(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, "Usage: SetChatWindowSize(index, size)")) {
        w->fontSize = static_cast<float>(lua_tonumber(L, 2));
    }
    return 0;
}
int setChatWindowColor(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, "Usage: SetChatWindowColor(index, r, g, b)")) {
        w->color.r = static_cast<float>(lua_tonumber(L, 2));
        w->color.g = static_cast<float>(lua_tonumber(L, 3));
        w->color.b = static_cast<float>(lua_tonumber(L, 4));
    }
    return 0;
}
int setChatWindowAlpha(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, "Usage: SetChatWindowAlpha(index, alpha)")) {
        w->color.a = static_cast<float>(lua_tonumber(L, 2));
    }
    return 0;
}
int setChatWindowLocked(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, "Usage: SetChatWindowLocked(index, locked)")) {
        w->locked = lua_toboolean(L, 2) != 0;
    }
    return 0;
}
int setChatWindowUninteractable(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, "Usage: SetChatWindowUninteractable(index, uninteractable)")) {
        w->uninteractable = lua_toboolean(L, 2) != 0;
    }
    return 0;
}
int setChatWindowDocked(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, "Usage: SetChatWindowDocked(index, docked)")) {
        w->docked = lua_isnumber(L, 2) != 0 ? static_cast<int>(std::lround(lua_tonumber(L, 2))) : 0;
    }
    return 0;
}
int setChatWindowShown(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, "Usage: SetChatWindowShown(index, shown)")) {
        w->shown = lua_toboolean(L, 2) != 0;
    }
    return 0;
}
// GetChatWindowSavedPosition(index) (orig: 0x004FBF60): point, x, y once saved; nothing before.
int getChatWindowSavedPosition(lua_State* L) {
    const ChatWindowSettings* w = windowArg(L, "Usage: GetChatWindowSavedPosition(index)");
    if (w == nullptr || !w->savedPosition) {
        return 0;
    }
    lua_pushstring(L, w->savedPosition->point.c_str());
    lua_pushnumber(L, w->savedPosition->x);
    lua_pushnumber(L, w->savedPosition->y);
    return 3;
}
int setChatWindowSavedPosition(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, R"(Usage: SetChatWindowSavedPosition(index, "point", x, y))")) {
        w->savedPosition = ChatWindowSettings::SavedPosition{
            .point = lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "",
            .x = static_cast<float>(lua_tonumber(L, 3)),
            .y = static_cast<float>(lua_tonumber(L, 4)),
        };
    }
    return 0;
}
// GetChatWindowSavedDimensions(index) (orig: 0x004FC020): width, height (430 x 120 until saved).
int getChatWindowSavedDimensions(lua_State* L) {
    const ChatWindowSettings* w = windowArg(L, "Usage: GetChatWindowSavedDimensions(index)");
    if (w == nullptr) {
        return 0;
    }
    lua_pushnumber(L, w->savedWidth);
    lua_pushnumber(L, w->savedHeight);
    return 2;
}
int setChatWindowSavedDimensions(lua_State* L) {
    if (ChatWindowSettings* w = windowArg(L, "Usage: SetChatWindowSavedDimensions(index, width, height)")) {
        w->savedWidth = static_cast<float>(lua_tonumber(L, 2));
        w->savedHeight = static_cast<float>(lua_tonumber(L, 3));
    }
    return 0;
}
// GetChatWindowMessages(index) (orig: 0x004FC0C0): the names of the groups it shows, in the table's order.
int getChatWindowMessages(lua_State* L) {
    const ChatWindowSettings* w = windowArg(L, "Usage: GetChatWindowMessages(index)");
    if (w == nullptr) {
        return 0;
    }
    int count = 0;
    for (std::size_t g = 0; g < kChatMessageGroups; ++g) {
        if (w->messages.test(g)) {
            lua_checkstack(L, 1);
            const std::string_view name = chatMessageGroup(g);
            lua_pushlstring(L, name.data(), name.size());
            ++count;
        }
    }
    return count;
}
int changeChatWindowMessages(lua_State* L, bool on, const char* usage) {
    ChatWindowSettings* w = windowArg(L, usage);
    if (w != nullptr && lua_isstring(L, 2) != 0) {
        if (const auto group = chatMessageGroupIndex(lua_tostring(L, 2))) {
            w->messages.set(*group, on);
        }
    }
    return 0;
}
int addChatWindowMessages(lua_State* L) {
    return changeChatWindowMessages(L, true, R"(Usage: AddChatWindowMessages(index, "messageGroup"))");
}
int removeChatWindowMessages(lua_State* L) {
    return changeChatWindowMessages(L, false, R"(Usage: RemoveChatWindowMessages(index, "messageGroup"))");
}
// GetChatWindowChannels(index) (orig: 0x004FEFF0): name, ChatChannels id for each.
int getChatWindowChannels(lua_State* L) {
    const ChatWindowSettings* w = windowArg(L, "Usage: GetChatWindowChannels(index)");
    if (w == nullptr) {
        return 0;
    }
    for (const auto& [name, id] : w->channels) {
        lua_checkstack(L, 2);
        lua_pushstring(L, name.c_str());
        lua_pushnumber(L, id);
    }
    return static_cast<int>(w->channels.size()) * 2;
}
// AddChatWindowChannel(index, "channel") (orig: 0x00501DB0 -> 0x00501A70): once per name, with id 0.
int addChatWindowChannel(lua_State* L) {
    ChatWindowSettings* w = windowArg(L, R"(Usage: AddChatWindowChannel(index, "channel"))");
    if (w == nullptr || lua_isstring(L, 2) == 0) {
        return 0;
    }
    const std::string_view name = lua_tostring(L, 2);
    if (std::ranges::none_of(w->channels, [&](const auto& c) { return core::iequals(c.first, name); })) {
        w->channels.emplace_back(name, 0);
    }
    return 0;
}
int removeChatWindowChannel(lua_State* L) {
    ChatWindowSettings* w = windowArg(L, R"(Usage: RemoveChatWindowChannel(index, "channel"))");
    if (w != nullptr && lua_isstring(L, 2) != 0) {
        const std::string_view name = lua_tostring(L, 2);
        std::erase_if(w->channels, [&](const auto& c) { return core::iequals(c.first, name); });
    }
    return 0;
}
// ResetChatWindows() (orig: 0x00501F00): the windows as reset (window 1 shows the groups the table marks, window
// 2 the last six), the colours back to the defaults, then UPDATE_CHAT_WINDOWS and every colour's events.
int resetChatWindows(lua_State* L) {
    ChatState& state = chat(L);
    const ChatState fresh;
    state.windows = fresh.windows;
    state.windows[0].messages.reset(35); // TARGETICONS: off in the table (0x009FB7C0), on in the startup state
    state.types = fresh.types;
    lua::fireEvents(L, state.settingsEvents());
    return 0;
}

// --- the chat types' colours (orig: the table at 0x00B746E8) ---------------------------------------------------

// GetChatTypeIndex(type) (orig: 0x004FEEE0): the type's place in the table, from 1 (SAY 2, CHANNEL1 63); 0 for none.
int getChatTypeIndex(lua_State* L) {
    const std::string_view name = lua::checkString(L, 1, "Usage: GetChatTypeIndex(type)");
    const auto& types = chat(L).types;
    for (std::size_t i = 0; i < types.size(); ++i) {
        if (core::iequals(types[i].name, name)) {
            lua_pushnumber(L, static_cast<double>(i + 1));
            return 1;
        }
    }
    lua_pushnumber(L, 0);
    return 1;
}
// ChangeChatColor("type", r, g, b) (orig: 0x004FEAF0): the type's colour, then UPDATE_CHAT_COLOR.
int changeChatColor(lua_State* L) {
    const char* name = lua::checkString(L, 1, R"(Usage: ChangeChatColor("chatType", r, g, b))");
    ChatTypeInfo* type = chat(L).type(name);
    if (type == nullptr) {
        return 0;
    }
    type->color = {static_cast<float>(lua_tonumber(L, 2)), static_cast<float>(lua_tonumber(L, 3)),
                   static_cast<float>(lua_tonumber(L, 4))};
    std::vector<ChatState::Event> events;
    ChatState::colorEvents(*type, events);
    events.pop_back(); // only UPDATE_CHAT_COLOR
    lua::fireEvents(L, events);
    return 0;
}
// ResetChatColors() (orig: 0x004FED10): every type's default colour and its events.
int resetChatColors(lua_State* L) {
    ChatState& state = chat(L);
    std::vector<ChatState::Event> events;
    for (std::size_t i = 0; i < state.types.size(); ++i) {
        state.types[i].color = ChatState::defaultColor(i < 62 ? i : 17);
        ChatState::colorEvents(state.types[i], events);
    }
    lua::fireEvents(L, events);
    return 0;
}
// SetChatColorNameByClass("type", colorNameByClass) (orig: 0x004FEDC0), then UPDATE_CHAT_COLOR_NAME_BY_CLASS.
int setChatColorNameByClass(lua_State* L) {
    const char* name = lua::checkString(L, 1, R"(Usage: SetChatColorNameByClass("chatType", colorNameByClass))");
    ChatTypeInfo* type = chat(L).type(name);
    if (type == nullptr) {
        return 0;
    }
    type->colorNameByClass = lua_toboolean(L, 2) != 0;
    std::vector<ChatState::Event> events;
    ChatState::colorEvents(*type, events);
    events.erase(events.begin()); // only UPDATE_CHAT_COLOR_NAME_BY_CLASS
    lua::fireEvents(L, events);
    return 0;
}

// --- sending (orig: Script_SendChatMessage 0x0050D170) ----------------------------------------------------------

// The text as the client lets it go: "||" and "|c...|r" are the only escapes (a "|c" without a "|r" after it is
// cut off there); any other raises.
bool checkEscapes(lua_State* L, std::string& text) {
    std::size_t at = text.find('|');
    while (at != std::string::npos) {
        std::size_t next = at; // "||": the next bar after both
        if (at + 1 < text.size() && text[at + 1] == 'c') {
            next = text.find("|r", at);
            if (next == std::string::npos) {
                text.resize(at);
                return true;
            }
        } else if (at + 1 >= text.size() || text[at + 1] != '|') {
            lua::raise(L, "SendChatMessage(): Invalid escape code in chat message");
            return false;
        }
        at = text.find('|', next + 2);
    }
    return true;
}

// SendChatMessage's language: the player's own, or the known one argument 3 names (an unknown one raises).
std::uint32_t languageArg(lua_State* L, const GameWorld& w) {
    if (lua_isstring(L, 3) == 0) {
        return w.defaultLanguage();
    }
    const std::string_view name = lua_tostring(L, 3);
    for (const std::uint32_t id : w.languages()) {
        if (core::iequals(w.languageName(id), name)) {
            return id;
        }
    }
    lua::raise(L, "SendChatMessage(): Unknown language");
    return 0;
}

// SendChatMessage's target for the type: a whisper's name (needed), a channel's number turned into its slot's name;
// false (nothing sent) for a channel number with no active slot and for the types not sent yet.
bool sendTarget(lua_State* L, const GameWorld& w, std::uint8_t type, std::string& target) {
    switch (type) {
    case 0x07: // WHISPER
        if (target.empty()) {
            lua::raise(L, "SendChatMessage(): Whisper message missing target player!");
        }
        return true;
    case 0x11: { // CHANNEL
        if (target.empty()) {
            lua::raise(L, "SendChatMessage(): Channel send missing channel number");
        }
        // The client's atoi (0x0076F0D0): the leading digits, 0 for none.
        int number = 0;
        if (std::from_chars(std::to_address(target.begin()), std::to_address(target.end()), number).ec != std::errc{}) {
            number = 0;
        }
        const auto channels = w.chatChannels();
        const auto slot =
            std::ranges::find_if(channels, [&](const ChatChannelView& c) { return c.number == number && c.active; });
        if (slot == channels.end()) {
            return false;
        }
        target = slot->name;
        return true;
    }
    case 0x01:
    case 0x06:
    case 0x0A: return true; // SAY, YELL, EMOTE
    default: log::debug("ui: SendChatMessage: chat type {:#x} is not sent yet", type); return false;
    }
}

// DoEmote("emote"[, "target"]) (orig: Script_DoEmote @ 0x00500980): the name is resolved against
// EmotesText.dbc and sent via CMSG_TEXT_EMOTE (0x006DD9E0). A name the DBC does not hold is ignored; a
// non-string first argument raises the client's usage error. An emote requested with no target resolves
// to guid 0, as does one aimed at the player (the client never sends its own guid).
int doEmote(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: DoEmote("emote"[, "target"]))");
    }
    GameWorld* w = world(L);
    if (w == nullptr || w->player() == 0 || w->database() == nullptr) {
        return 0;
    }
    const std::string_view name = lua_tostring(L, 1);
    const auto id = textEmoteId(*w->database(), name);
    if (!id) {
        return 0;
    }
    const std::string_view target = lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : std::string_view{};
    std::optional<std::uint64_t> guid;
    if (!target.empty() && target.front() != '%') {
        // 0x00520190: a unit token or a name; the client passes the min/max distance as 0/FLT_MAX.
        const UnitToken token = resolveUnit(*w, target);
        if (token.valid && token.guid != kNoUnit) {
            guid = token.guid;
        }
    }
    // 0x006DD9E0 writes 0 when the target is the player, who is the sender of this emote.
    if (guid == w->player()) {
        guid = 0;
    }
    w->doEmote(*id, w->defaultLanguage(), guid);
    return 0;
}

// SendChatMessage(text [,type] [,language] [,target]): CMSG_MESSAGECHAT. Not done of what the client does: the
// group types (PARTY, RAID, BATTLEGROUND, RAID_WARNING: the client checks the group first and shows game error
// 0x50 without one; we have no group, so they send nothing), AFK and DND (their own packets, 0x006DC640), the
// drunk slur (0x00577F60) and the add-on whisper path.
int sendChatMessage(lua_State* L) {
    GameWorld* w = world(L);
    if (w == nullptr || w->player() == 0) {
        return 0; // the client needs its player object
    }
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: SendChatMessage(text [,type] [,language] [,targetPlayer])");
    }
    std::string text = lua_tostring(L, 1);
    std::uint8_t type = 0x01; // SAY
    if (lua_isstring(L, 2) != 0) {
        const auto named = sendableChatType(lua_tostring(L, 2));
        if (!named) {
            return lua::raise(L, "SendChatMessage(): Unknown chat type");
        }
        type = *named;
    }
    if (text.empty() && type != 0x18 && type != 0x17) {
        return 0;
    }
    const std::uint32_t language = languageArg(L, *w);
    std::string target = lua_isstring(L, 4) != 0 ? lua_tostring(L, 4) : "";
    if (!sendTarget(L, *w, type, target) || !checkEscapes(L, text)) {
        return 0;
    }
    w->sendChat(type, language, target, text);
    return 0;
}

// --- channels (orig: the channel table 0x00BCF094) --------------------------------------------------------------

// JoinChannelByName("channel" [, "password" [, frameId]]) / JoinTemporaryChannel (orig: 0x0050DAA0 -> 0x0050D900,
// ClientServices_SendJoinChannel 0x00507A80): a name with a space or of 128 bytes or more joins nothing. Answers the
// ChatChannels id and, for a zone channel, its name (0 and nil for a custom one); with a frame id the channel goes
// into that chat window's list.
int joinChannelByName(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: JoinChannelByName("channel", "password", frameId))");
    }
    const std::string name = lua_tostring(L, 1);
    const std::string password = lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "";
    GameWorld* w = world(L);
    if (w == nullptr || name.contains(' ') || name.size() >= 0x80 || !w->joinChannel(name, password)) {
        return 0;
    }
    const std::uint32_t id = net::channelId(name).value_or(0);
    if (lua_isnumber(L, 3) != 0) {
        const long frame = std::lround(lua_tonumber(L, 3)) - 1;
        if (frame >= 0 && frame < 10) {
            auto& channels = chat(L).windows[static_cast<std::size_t>(frame)].channels;
            if (std::ranges::none_of(channels, [&](const auto& c) { return core::iequals(c.first, name); })) {
                channels.emplace_back(name, id);
            }
        }
    }
    lua_pushnumber(L, id);
    if (id != 0) {
        lua_pushstring(L, name.c_str());
    } else {
        lua_pushnil(L);
    }
    return 2;
}
// JoinPermanentChannel (orig: 0x0050DAC0): the same with the slot marked permanent (0x0050D900(1), the slot's
// byte +0xA5), which nothing we do reads yet.
int joinPermanentChannel(lua_State* L) { return joinChannelByName(L); }
// LeaveChannelByName("name") (orig: 0x005096D0): CMSG_LEAVE_CHANNEL.
int leaveChannelByName(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: LeaveChannelByName("name"))");
    }
    if (GameWorld* w = world(L)) {
        w->leaveChannel(lua_tostring(L, 1));
    }
    return 0;
}
// GetChannelName(index or "name") (orig: 0x004FE850): number, name, instance of an active slot; 0, nil, 0 for none.
int getChannelName(lua_State* L) {
    const GameWorld* w = world(L);
    const auto channels = w != nullptr ? w->chatChannels() : std::vector<ChatChannelView>{};
    const ChatChannelView* found = nullptr;
    if (lua_isnumber(L, 1) != 0) {
        const long number = std::lround(lua_tonumber(L, 1));
        for (const auto& c : channels) {
            if (c.number == number && c.active) {
                found = &c;
            }
        }
    } else if (lua_isstring(L, 1) != 0) {
        const std::string_view name = lua_tostring(L, 1);
        for (const auto& c : channels) {
            if (c.number != 0 && core::iequals(c.name, name)) {
                found = &c;
            }
        }
    } else {
        return lua::raise(L, "Usage: GetChannelName([channelIndex] or [channelName])");
    }
    lua_pushnumber(L, found != nullptr ? found->number : 0);
    if (found != nullptr) {
        lua_pushstring(L, found->name.c_str());
    } else {
        lua_pushnil(L);
    }
    lua_pushnumber(L, found != nullptr ? found->instance : 0);
    return 3;
}
// GetChannelList() (orig: 0x004FE650): number, name for every active slot; a zone channel by its ChatChannels name
// ("General", not "General - Elwynn Forest").
int getChannelList(lua_State* L) {
    const GameWorld* w = world(L);
    if (w == nullptr) {
        return 0;
    }
    int count = 0;
    for (const auto& c : w->chatChannels()) {
        if (c.number == 0 || !c.active) {
            continue;
        }
        std::string_view name = c.name;
        for (const auto& known : net::channels()) {
            if (c.zoneId != 0 && known.id == c.zoneId) {
                name = known.name;
            }
        }
        lua_checkstack(L, 2);
        lua_pushnumber(L, c.number);
        lua_pushlstring(L, name.data(), name.size());
        ++count;
    }
    return count * 2;
}

// GetAutoCompleteResults(text, includeBitField, excludeBitField, numReturns[, cursorPosition[, allowFullMatch]])
// (orig: 0x0057B3A0 -> 0x0057B250): the names from the friends, guild, group and the recent whisperers (0x0057B7C0)
// that start with the text. We keep none of those lists yet, so there are no results.
int getAutoCompleteResults(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0 || lua_isnumber(L, 3) == 0 || lua_isnumber(L, 4) == 0) {
        return lua::raise(L, "Usage: GetAutoCompleteResults(text, includeBitField, excludeBitField, numReturns[, "
                             "cursorPosition[, allowFullMatch]])");
    }
    return 0;
}

// GetAutoCompletePresenceID("name") (orig: 0x0057B500): a Battle.net friend's presence id; there is no Battle.net,
// so nothing.
int getAutoCompletePresenceId(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: GetAutoCompletePresenceID("name"))");
    }
    return 0;
}

// --- languages --------------------------------------------------------------------------------------------------

// GetDefaultLanguage() (orig: 0x00500910): the player's own language's name; nothing without the player.
int getDefaultLanguage(lua_State* L) {
    const GameWorld* w = world(L);
    if (w == nullptr || w->player() == 0) {
        return 0;
    }
    const std::string name = w->languageName(w->defaultLanguage());
    if (name.empty()) {
        return 0;
    }
    lua_pushstring(L, name.c_str());
    return 1;
}
// GetNumLanguages() (orig: 0x00500760): the languages the player speaks.
int getNumLanguages(lua_State* L) {
    const GameWorld* w = world(L);
    if (w == nullptr || w->player() == 0) {
        return 0;
    }
    lua_pushnumber(L, static_cast<double>(w->languages().size()));
    return 1;
}
// GetLanguageByIndex(index) (orig: 0x00500810): the index-th of them, from 1.
int getLanguageByIndex(lua_State* L) {
    const int index = lua::checkInt(L, 1, "Usage: GetLanguageByIndex(index)");
    const GameWorld* w = world(L);
    if (w == nullptr || w->player() == 0) {
        return 0;
    }
    const auto languages = w->languages();
    if (index < 1 || std::cmp_greater(index, languages.size())) {
        return 0;
    }
    lua_pushstring(L, w->languageName(languages[static_cast<std::size_t>(index - 1)]).c_str());
    return 1;
}

constexpr auto kChatGlobals = std::to_array<luaL_Reg>({
    {.name = "GetChatWindowInfo", .func = getChatWindowInfo},
    {.name = "SetChatWindowName", .func = setChatWindowName},
    {.name = "SetChatWindowSize", .func = setChatWindowSize},
    {.name = "SetChatWindowColor", .func = setChatWindowColor},
    {.name = "SetChatWindowAlpha", .func = setChatWindowAlpha},
    {.name = "SetChatWindowLocked", .func = setChatWindowLocked},
    {.name = "SetChatWindowUninteractable", .func = setChatWindowUninteractable},
    {.name = "SetChatWindowDocked", .func = setChatWindowDocked},
    {.name = "SetChatWindowShown", .func = setChatWindowShown},
    {.name = "GetChatWindowSavedPosition", .func = getChatWindowSavedPosition},
    {.name = "SetChatWindowSavedPosition", .func = setChatWindowSavedPosition},
    {.name = "GetChatWindowSavedDimensions", .func = getChatWindowSavedDimensions},
    {.name = "SetChatWindowSavedDimensions", .func = setChatWindowSavedDimensions},
    {.name = "GetChatWindowMessages", .func = getChatWindowMessages},
    {.name = "AddChatWindowMessages", .func = addChatWindowMessages},
    {.name = "RemoveChatWindowMessages", .func = removeChatWindowMessages},
    {.name = "GetChatWindowChannels", .func = getChatWindowChannels},
    {.name = "AddChatWindowChannel", .func = addChatWindowChannel},
    {.name = "RemoveChatWindowChannel", .func = removeChatWindowChannel},
    {.name = "ResetChatWindows", .func = resetChatWindows},
    {.name = "GetChatTypeIndex", .func = getChatTypeIndex},
    {.name = "ChangeChatColor", .func = changeChatColor},
    {.name = "ResetChatColors", .func = resetChatColors},
    {.name = "SetChatColorNameByClass", .func = setChatColorNameByClass},
    {.name = "LoggingChat", .func = lua::returnNil}, // orig: 0x004FBD00, chat logging is off
    {.name = "SendChatMessage", .func = sendChatMessage},
    {.name = "DoEmote", .func = doEmote},
    {.name = "JoinChannelByName", .func = joinChannelByName},
    {.name = "JoinTemporaryChannel", .func = joinChannelByName},
    {.name = "JoinPermanentChannel", .func = joinPermanentChannel},
    {.name = "LeaveChannelByName", .func = leaveChannelByName},
    {.name = "GetChannelName", .func = getChannelName},
    {.name = "GetChannelList", .func = getChannelList},
    {.name = "GetAutoCompleteResults", .func = getAutoCompleteResults},
    {.name = "GetAutoCompletePresenceID", .func = getAutoCompletePresenceId},
    {.name = "GetDefaultLanguage", .func = getDefaultLanguage},
    {.name = "GetNumLanguages", .func = getNumLanguages},
    {.name = "GetLanguageByIndex", .func = getLanguageByIndex},
});

} // namespace

void FrameScript::registerChatApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kChatGlobals); }

} // namespace ow::ui
