#pragma once
/// @file chat.hpp
/// The client's chat state the chat functions read and write (T-0329; docs/re/chat-frame.md): the chat types and
/// their colours, the ten chat windows' settings, and the events a line of chat fires (CHAT_MSG_*, the channel
/// notices, UI_ERROR_MESSAGE), as the client builds them from the session's lines.

#include "ow/core/function_ref.hpp"
#include "ow/net/gm_ticket.hpp"
#include "ow/ui/game_world.hpp"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::ui {

/// One chat type (orig: the table at 0x00B746E8, 0x4C each, filled from the defaults at 0x009FA558): its name
/// ("SAY"), colour and whether names in it take their class colour. 62 types by net::ChatType, then CHANNEL1..10.
struct ChatTypeInfo {
    std::string name;
    glm::vec3 color{1.0f};
    bool colorNameByClass = false;
};

/// The message groups a chat window shows (orig: the table at 0x009FB7C0, 0xC each: name, on in window 1),
/// GetChatWindowMessages' names, in order.
inline constexpr std::size_t kChatMessageGroups = 46;
[[nodiscard]] std::string_view chatMessageGroup(std::size_t index);
/// The group's index for its name, case-insensitive; nullopt for none.
[[nodiscard]] std::optional<std::size_t> chatMessageGroupIndex(std::string_view name);

/// A chat window's settings (orig: the table at 0x00BCF0B0, 0x100 each), as the client starts them without a
/// chat-cache.txt (0x0050EDD0 with 0x00501800 per window): no name, font size 0, black at alpha 0x28/255,
/// locked, the saved size 430 x 120 and no saved place; window 1 shown and docked (1) with the first 40 groups,
/// window 2 shown and docked (2) with the last six.
struct ChatWindowSettings {
    std::string name;
    float fontSize = 0.0f;
    glm::vec4 color{0.0f, 0.0f, 0.0f, 40.0f / 255.0f};
    bool shown = false, locked = true, uninteractable = false;
    int docked = 0;
    struct SavedPosition {
        std::string point;
        float x = 0.0f, y = 0.0f;
    };
    std::optional<SavedPosition> savedPosition;
    float savedWidth = 430.0f, savedHeight = 120.0f;
    std::bitset<kChatMessageGroups> messages;
    std::vector<std::pair<std::string, std::uint32_t>> channels; ///< name, ChatChannels.dbc id (0 when added by name)
};

class ChatState {
public:
    ChatState();

    // NOLINTBEGIN(*-non-private-member-variables-in-classes) the chat functions' state, read and written by them
    std::array<ChatWindowSettings, 10> windows;
    /// The types (net::ChatType order, 62 of them) and CHANNEL1..CHANNEL10 after them: GetChatTypeIndex is the
    /// position + 1.
    std::vector<ChatTypeInfo> types;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    /// The default colour of type `index` (0x009FA558's table; CHANNELn take CHANNEL's).
    [[nodiscard]] static glm::vec3 defaultColor(std::size_t index);
    /// The type named `name` (case-insensitive), or null.
    [[nodiscard]] ChatTypeInfo* type(std::string_view name);

    /// The chat windows' and colours' events the client fires once the character's chat settings are in (orig:
    /// the end of 0x00508320, after VARIABLES_LOADED): UPDATE_CHAT_WINDOWS, then UPDATE_CHAT_COLOR and
    /// UPDATE_CHAT_COLOR_NAME_BY_CLASS for every type.
    struct Event {
        std::string name;
        std::vector<EventArg> args;
    };
    [[nodiscard]] std::vector<Event> settingsEvents() const;
    /// UPDATE_CHAT_COLOR and UPDATE_CHAT_COLOR_NAME_BY_CLASS for one type.
    static void colorEvents(const ChatTypeInfo& type, std::vector<Event>& out);

    /// The events of one line of chat (orig: 0x00509DD0 -> 0x004FDBC0). `globalText` reads a GlobalStrings
    /// value (ERR_CHAT_PLAYER_NOT_FOUND_S) for a refused chat. Each CHAT_MSG_* takes the next line id.
    std::vector<Event> lineEvents(const GameWorld& world, const ChatLineView& line,
                                  core::FunctionRef<std::string(std::string_view)> globalText);

    /// The lines a GM ticket sends (orig: the ring 0x00B75A60, 60 lines, that 0x004FDD80 fills from each line of a
    /// kind 0x004FB1A0 keeps): the ring's lines, oldest first, with their ages at `now` (time()). docs/re/help.md.
    [[nodiscard]] std::vector<net::TicketChatLine> ticketChatLines(std::int64_t now) const;

private:
    void keepTicketLine(const GameWorld& world, const ChatLineView& line, std::uint8_t type, std::string_view text);

    struct RingLine {
        std::string text;    ///< +0x3C, the formatted line; empty for a slot never written
        std::int64_t time{}; ///< +0x17B8, time()
    };
    static constexpr std::size_t kTicketRing = 60;
    std::array<RingLine, kTicketRing> m_ring;
    std::size_t m_ringNext = 0; ///< orig: 0x00BCEFF4, the slot the next line goes to
    std::uint32_t m_lineId = 0; ///< orig: 0x00BCF000, one more for every line
};

/// CHAT_MSG_<name> for a chat type (orig: the event ids 0x009FBE80[type]; 7 and 8 both WHISPER, BATTLENET has
/// none); empty for a type with none or past the table.
[[nodiscard]] std::string chatEventName(std::uint8_t type);

/// A GlobalStrings value filled the way the client's formatter (0x0076F0A0) fills it, with arguments already made
/// text: %s, %d, %i and %u take the next argument (%n$s the n-th), %% is a percent sign.
[[nodiscard]] std::string fillFormat(std::string_view format, std::span<const std::string> args);

/// SendChatMessage's chat type names (orig: 0x004FBB20): "SAY" 1 ... "BN_CONVERSATION" 0x37; nullopt for another.
[[nodiscard]] std::optional<std::uint8_t> sendableChatType(std::string_view name);

} // namespace ow::ui
