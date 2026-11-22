/// @file message_frame.cpp
/// ScrollingMessageFrame (T-0329; orig: CSimpleMessageScrollFrame, docs/re/ui.md "ScrollingMessageFrame"): the
/// messages it keeps, its Lua methods beyond the font ones (frame_methods.cpp), and the FontStrings that show
/// them, laid out from the bottom (or the top) up to the frame's height.

#include "lua_helpers.hpp"

#include "ow/ui/frame_script.hpp"
#include "ow/ui/layout.hpp"
#include "ow/ui/widget.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <span>
#include <string>
#include <utility>

namespace ow::ui {

namespace {

using lua::owner, lua::frameSelf;

double clockSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int roundedArg(lua_State* L, int index) { return static_cast<int>(std::lround(lua_tonumber(L, index))); }

// AddMessage("text", [r, g, b,] typeID, backFill, accessID, extraData) (orig: 0x00972F20): empty text adds
// nothing; without all three of r, g, b the frame's text colour (its font's) and the next arguments move up.
int addMessage(lua_State* L) {
    Frame& frame = frameSelf(L);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: {}:AddMessage("text", [r, g, b,] typeID, backFill, accessID, extraData))",
                          lua::displayName(frame));
    }
    const char* text = lua_tostring(L, 2);
    if (*text == '\0') {
        return 0;
    }
    glm::vec4 color = frame.messageLog.font.color;
    const bool colored = lua_isnumber(L, 3) != 0 && lua_isnumber(L, 4) != 0 && lua_isnumber(L, 5) != 0;
    if (colored) {
        color = {static_cast<float>(lua_tonumber(L, 3)), static_cast<float>(lua_tonumber(L, 4)),
                 static_cast<float>(lua_tonumber(L, 5)), 1.0f};
    }
    const int next = colored ? 6 : 3;
    const int typeId = lua_isnumber(L, next) != 0 ? roundedArg(L, next) : 0;
    const bool backFill = lua_type(L, next + 1) == LUA_TBOOLEAN && lua_toboolean(L, next + 1) != 0;
    const int accessId = lua_isnumber(L, next + 2) != 0 ? roundedArg(L, next + 2) : 0;
    const int extraData = lua_isnumber(L, next + 3) != 0 ? roundedArg(L, next + 3) : 0;
    owner(L).addMessage(frame, text, color, {.typeId = typeId, .accessId = accessId, .extraData = extraData}, backFill);
    return 0;
}

int clearMessages(lua_State* L) {
    Frame& frame = frameSelf(L);
    auto& log = frame.messageLog;
    log.messages.clear();
    log.scroll = 0;
    log.currentLine = -1;
    log.atBottom = true;
    owner(L).layoutMessageLog(frame);
    return 0;
}

// Scrolling (orig: ScrollUp 0x0096A8A0, PageUp 0x0096AB50 and their downward twins, each through the layout
// 0x00969FA0): up moves only while the oldest message is not on show; a page is as many messages as the last
// layout showed, one at a time, stopping at the top or the bottom.
void scrollBy(FrameScript& script, Frame& frame, int steps) {
    auto& log = frame.messageLog;
    for (int i = 0; i < std::abs(steps); ++i) {
        if (steps > 0) {
            if (log.messages.empty() || log.scroll + log.shown >= log.messages.size()) {
                break;
            }
            ++log.scroll;
        } else {
            if (log.scroll == 0) {
                break;
            }
            --log.scroll;
        }
        script.layoutMessageLog(frame);
    }
}
int scrollUp(lua_State* L) {
    scrollBy(owner(L), frameSelf(L), 1);
    return 0;
}
int scrollDown(lua_State* L) {
    scrollBy(owner(L), frameSelf(L), -1);
    return 0;
}
int pageUp(lua_State* L) {
    Frame& frame = frameSelf(L);
    scrollBy(owner(L), frame, static_cast<int>(frame.messageLog.shown));
    return 0;
}
int pageDown(lua_State* L) {
    Frame& frame = frameSelf(L);
    scrollBy(owner(L), frame, -static_cast<int>(frame.messageLog.shown));
    return 0;
}
// SetScrollOffset(offset): clamped to the oldest message (measured, T-0329).
void scrollTo(FrameScript& script, Frame& frame, long offset) {
    auto& log = frame.messageLog;
    const long last = log.messages.empty() ? 0 : static_cast<long>(log.messages.size()) - 1;
    log.scroll = static_cast<std::size_t>(std::clamp(offset, 0L, last));
    script.layoutMessageLog(frame);
}
int scrollToTop(lua_State* L) {
    scrollTo(owner(L), frameSelf(L), std::numeric_limits<long>::max());
    return 0;
}
int scrollToBottom(lua_State* L) {
    scrollTo(owner(L), frameSelf(L), 0);
    return 0;
}
int setScrollOffset(lua_State* L) {
    Frame& frame = frameSelf(L);
    scrollTo(owner(L), frame, std::lround(luaL_checknumber(L, 2)));
    return 0;
}
int atTop(lua_State* L) {
    const auto& log = frameSelf(L).messageLog;
    lua::pushFlag(L, log.scroll + log.shown >= log.messages.size());
    return 1;
}
int atBottom(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).messageLog.scroll == 0);
    return 1;
}
// UpdateColorByID(id, r, g, b): every message of that type takes the colour (ChatFrame on UPDATE_CHAT_COLOR).
int updateColorById(lua_State* L) {
    Frame& frame = frameSelf(L);
    const int id = static_cast<int>(std::lround(luaL_checknumber(L, 2)));
    const glm::vec4 color{static_cast<float>(luaL_checknumber(L, 3)), static_cast<float>(luaL_checknumber(L, 4)),
                          static_cast<float>(luaL_checknumber(L, 5)), 1.0f};
    for (auto& message : frame.messageLog.messages) {
        if (message.typeId == id) {
            message.color = color;
        }
    }
    owner(L).layoutMessageLog(frame);
    return 0;
}
// RemoveMessagesByAccessID(id): the messages added with that access id go.
int removeMessagesByAccessId(lua_State* L) {
    Frame& frame = frameSelf(L);
    const int id = static_cast<int>(std::lround(luaL_checknumber(L, 2)));
    auto& log = frame.messageLog;
    std::erase_if(log.messages, [id](const Frame::MessageLog::Message& m) { return m.accessId == id; });
    log.scroll = std::min(log.scroll, log.messages.empty() ? 0 : log.messages.size() - 1);
    owner(L).layoutMessageLog(frame);
    return 0;
}
// GetMessageInfo(index): the text and the three numbers it was added with, oldest first (the original answered
// "m1", 0, 0, 0 for a message added with none; their order is not checked).
int getMessageInfo(lua_State* L) {
    const auto& log = frameSelf(L).messageLog;
    const long index = std::lround(luaL_checknumber(L, 2)) - 1;
    if (index < 0 || std::cmp_greater_equal(index, log.messages.size())) {
        return 0;
    }
    const auto& message = log.messages[static_cast<std::size_t>(index)];
    lua_pushstring(L, message.text.c_str());
    lua_pushnumber(L, message.accessId);
    lua_pushnumber(L, message.typeId);
    lua_pushnumber(L, message.extraData);
    return 4;
}
int getNumMessages(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).messageLog.messages.size()));
    return 1;
}
int getNumLinesDisplayed(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).messageLog.shown));
    return 1;
}
int getCurrentScroll(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).messageLog.scroll));
    return 1;
}
int getCurrentLine(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).messageLog.currentLine);
    return 1;
}
int getMaxLines(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(frameSelf(L).messageLog.maxLines));
    return 1;
}
// SetMaxLines(n), n above 0: the oldest messages beyond it go.
int setMaxLines(lua_State* L) {
    Frame& frame = frameSelf(L);
    const long lines = std::lround(luaL_checknumber(L, 2));
    if (lines <= 0) {
        return lua::raise(L, "Usage: {}:SetMaxLines(lines)", lua::displayName(frame));
    }
    auto& log = frame.messageLog;
    log.maxLines = static_cast<std::size_t>(lines);
    while (log.messages.size() > log.maxLines) {
        log.messages.pop_front();
    }
    log.scroll = std::min(log.scroll, log.messages.empty() ? 0 : log.messages.size() - 1);
    owner(L).layoutMessageLog(frame);
    return 0;
}
int setFading(lua_State* L) {
    frameSelf(L).messageLog.fading = lua_toboolean(L, 2) != 0;
    return 0;
}
int getFading(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).messageLog.fading);
    return 1;
}
int setTimeVisible(lua_State* L) {
    frameSelf(L).messageLog.timeVisible = static_cast<float>(luaL_checknumber(L, 2));
    return 0;
}
int getTimeVisible(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).messageLog.timeVisible);
    return 1;
}
int setFadeDuration(lua_State* L) {
    frameSelf(L).messageLog.fadeDuration = static_cast<float>(luaL_checknumber(L, 2));
    return 0;
}
int getFadeDuration(lua_State* L) {
    lua_pushnumber(L, frameSelf(L).messageLog.fadeDuration);
    return 1;
}
int setInsertMode(lua_State* L) {
    Frame& frame = frameSelf(L);
    frame.messageLog.insertTop = core::iequals(luaL_checkstring(L, 2), "TOP");
    owner(L).layoutMessageLog(frame);
    return 0;
}
int getInsertMode(lua_State* L) {
    lua_pushstring(L, frameSelf(L).messageLog.insertTop ? "TOP" : "BOTTOM");
    return 1;
}
int setIndentedWordWrap(lua_State* L) {
    frameSelf(L).messageLog.indented = lua_toboolean(L, 2) != 0;
    return 0;
}
int getIndentedWordWrap(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).messageLog.indented);
    return 1;
}
int setHyperlinksEnabled(lua_State* L) {
    frameSelf(L).messageLog.hyperlinks = lua_toboolean(L, 2) != 0;
    return 0;
}
int getHyperlinksEnabled(lua_State* L) {
    lua::pushFlag(L, frameSelf(L).messageLog.hyperlinks);
    return 1;
}

constexpr auto kMessageLogMethods = std::to_array<luaL_Reg>({
    {.name = "AddMessage", .func = addMessage},
    {.name = "GetMessageInfo", .func = getMessageInfo},
    {.name = "RemoveMessagesByAccessID", .func = removeMessagesByAccessId},
    {.name = "ScrollUp", .func = scrollUp},
    {.name = "ScrollDown", .func = scrollDown},
    {.name = "PageUp", .func = pageUp},
    {.name = "PageDown", .func = pageDown},
    {.name = "ScrollToTop", .func = scrollToTop},
    {.name = "ScrollToBottom", .func = scrollToBottom},
    {.name = "SetScrollOffset", .func = setScrollOffset},
    {.name = "AtTop", .func = atTop},
    {.name = "AtBottom", .func = atBottom},
    {.name = "UpdateColorByID", .func = updateColorById},
    {.name = "GetNumMessages", .func = getNumMessages},
    {.name = "GetNumLinesDisplayed", .func = getNumLinesDisplayed},
    {.name = "GetCurrentScroll", .func = getCurrentScroll},
    {.name = "GetCurrentLine", .func = getCurrentLine},
    {.name = "GetMaxLines", .func = getMaxLines},
    {.name = "SetMaxLines", .func = setMaxLines},
    {.name = "SetFading", .func = setFading},
    {.name = "GetFading", .func = getFading},
    {.name = "SetTimeVisible", .func = setTimeVisible},
    {.name = "GetTimeVisible", .func = getTimeVisible},
    {.name = "SetFadeDuration", .func = setFadeDuration},
    {.name = "GetFadeDuration", .func = getFadeDuration},
    {.name = "Clear", .func = clearMessages},
    {.name = "SetInsertMode", .func = setInsertMode},
    {.name = "GetInsertMode", .func = getInsertMode},
    {.name = "SetIndentedWordWrap", .func = setIndentedWordWrap},
    {.name = "GetIndentedWordWrap", .func = getIndentedWordWrap},
    {.name = "SetHyperlinksEnabled", .func = setHyperlinksEnabled},
    {.name = "GetHyperlinksEnabled", .func = getHyperlinksEnabled},
});

// How visible a message is at `now`: whole for timeVisible seconds, then fading out over fadeDuration
// (orig: the message's shown flag +8 and its times +0xC/+0x10, set by AddMessage 0x0096A9F0).
float messageAlpha(const Frame::MessageLog& log, const Frame::MessageLog::Message& message, double now) {
    if (!log.fading) {
        return 1.0f;
    }
    const double age = now - message.added - log.timeVisible;
    if (age <= 0.0) {
        return 1.0f;
    }
    if (log.fadeDuration <= 0.0f || age >= log.fadeDuration) {
        return 0.0f;
    }
    return static_cast<float>(1.0 - (age / log.fadeDuration));
}

// One message on its FontString: its text in the frame's font and its colour, `y` up from the frame's bottom
// (down from its top for insertMode TOP) less the insets, as wide as the frame.
struct LinePlace {
    float width = 0.0f;
    float y = 0.0f;
    double now = 0.0;
};
void showMessage(Region& line, Frame& frame, const Frame::MessageLog::Message& message, LinePlace at) {
    const auto& log = frame.messageLog;
    const auto& [left, right, top, bottom] = log.insets;
    if (line.text != message.text) {
        line.text = message.text;
    }
    line.font = log.font;
    line.font.color = message.color;
    line.fontObject = log.fontObject;
    line.clearPoints();
    const FramePoint corner = log.insertTop ? FramePoint::TopLeft : FramePoint::BottomLeft;
    line.setPoint(corner, Anchor{
                              .relativeTo = &frame,
                              .relativePoint = corner,
                              .x = left,
                              .y = log.insertTop ? -(top + at.y) : bottom + at.y,
                          });
    line.layout.width = at.width;
    line.layout.textWidth = at.width;
    line.layout.textHeight = std::max(message.height - log.font.spacing, 1.0f);
    line.setAlpha(messageAlpha(log, message, at.now));
    line.setShown(line.alpha() > 0.0f);
}

} // namespace

namespace lua {
std::span<const luaL_Reg> messageLogMethods() { return kMessageLogMethods; }
} // namespace lua

// orig: 0x0096A9F0. A new message goes after the newest (the oldest goes once there are maxLines); backFill puts
// it before the oldest instead (in the oldest's slot once full). The view stays on the messages it shows unless it
// was at the bottom, where it follows the new one (measured, T-0329: offset 2 became 3; before the first layout
// the client counts as at the bottom).
void FrameScript::addMessage(Frame& frame, std::string text, glm::vec4 color, MessageTags tags, bool backFill) {
    auto& log = frame.messageLog;
    Frame::MessageLog::Message message{
        .text = std::move(text),
        .color = color,
        .typeId = tags.typeId,
        .accessId = tags.accessId,
        .extraData = tags.extraData,
        .added = clockSeconds(),
    };
    if (backFill) {
        if (log.messages.size() >= log.maxLines && !log.messages.empty()) {
            log.messages.front() = std::move(message);
        } else {
            log.messages.push_front(std::move(message));
        }
        log.currentLine = std::max(log.currentLine, 0);
    } else {
        if (log.messages.size() >= log.maxLines && !log.messages.empty()) {
            log.messages.pop_front();
        }
        log.messages.push_back(std::move(message));
        log.currentLine = static_cast<int>((static_cast<std::size_t>(log.currentLine + 1)) % log.maxLines);
        if (!log.atBottom) {
            log.scroll = std::min(log.scroll + 1, log.messages.size() - 1);
        } else {
            log.scroll = 0;
        }
    }
    if (std::ranges::find(m_messageFrames, &frame) == m_messageFrames.end()) {
        m_messageFrames.push_back(&frame);
    }
    layoutMessageLog(frame);
}

// orig: the layout 0x00969FA0. From the message the view is scrolled to towards the oldest, one FontString each,
// wrapped to the frame's width less its insets: the first on the frame's bottom (insertMode TOP: its top), each
// next one on the one before, a line spacing apart, as long as it fits the height (the first always goes). A
// message that has faded out keeps its place, hidden.
void FrameScript::layoutMessageLog(Frame& frame) {
    auto& log = frame.messageLog;
    const Screen screen{.width = m_environment.screenWidth, .height = m_environment.screenHeight};
    const auto rect = layoutRect(frame, screen);
    const auto& [left, right, top, bottom] = log.insets;
    const float width = rect ? std::max(rect->right - rect->left - left - right, 0.0f) : 0.0f;
    const float height = rect ? std::max(rect->top - rect->bottom - top - bottom, 0.0f) : 0.0f;
    const double now = clockSeconds();
    std::size_t used = 0;
    float y = 0.0f;
    for (std::size_t i = log.scroll; rect && i < log.messages.size(); ++i) {
        auto& message = log.messages[log.messages.size() - 1 - i];
        if (message.measuredWidth != width) {
            const auto size = textSize ? textSize(log.font, message.text, width, effectiveScale(frame)) : std::nullopt;
            message.height = (size ? size->second : 0.0f) + log.font.spacing;
            message.measuredWidth = width;
        }
        if (used > 0 && y + message.height > height) {
            break;
        }
        if (used == log.lines.size()) {
            Region& line = m_registry.createRegion("FontString", {}, frame);
            log.lines.push_back(&line);
        }
        showMessage(*log.lines[used++], frame, message, {.width = width, .y = y, .now = now});
        y += message.height;
    }
    for (std::size_t i = used; i < log.lines.size(); ++i) {
        log.lines[i]->setShown(false);
    }
    log.shown = used;
    if (log.drawn) {
        log.atBottom = log.scroll == 0;
    }
}

void FrameScript::layoutMessageLogs() {
    for (Frame* frame : m_messageFrames) {
        if (frame->visible()) {
            frame->messageLog.drawn = true;
            layoutMessageLog(*frame);
        }
    }
}

} // namespace ow::ui
