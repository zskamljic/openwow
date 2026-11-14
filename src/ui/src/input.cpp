/// @file input.cpp
#include "ow/ui/input.hpp"

#include "lua_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/core/utf8.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/widget.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <tuple>
#include <utility>

namespace ow::ui {

namespace {

constexpr std::array<std::string_view, 5> kMouseButtonNames{
    "LeftButton", "RightButton", "MiddleButton", "Button4", "Button5",
};

// The bit a mouse button has in the held mask and in RegisterForClicks' masks.
std::uint8_t buttonBit(MouseButton button) { return static_cast<std::uint8_t>(1U << std::to_underlying(button)); }

bool isButton(const Frame& frame) { return frame.type() == "Button" || frame.type() == "CheckButton"; }
bool isEditBox(const Frame& frame) { return frame.type() == "EditBox"; }

// The nearest toplevel frame from `frame` up, or null.
Frame* toplevelOf(Frame& frame) {
    for (Frame* f = &frame; f != nullptr; f = f->parent()) {
        if (f->toplevel) {
            return f;
        }
    }
    return nullptr;
}

bool isWithin(const Frame& frame, const Frame& ancestor) {
    for (const Frame* f = &frame; f != nullptr; f = f->parent()) {
        if (f == &ancestor) {
            return true;
        }
    }
    return false;
}

// A toplevel frame clicked comes over the other shown frames of its strata (orig: CSimpleFrame::Raise
// through CSimpleTop's mouse down): its level goes one above the highest of theirs, its children with it.
void raise(FrameRegistry const& registry, Frame& frame) {
    int highest = -1;
    for (const auto& other : registry.frames()) {
        if (other->strata == frame.strata && !isWithin(*other, frame) && other->visible()) {
            highest = std::max(highest, other->level);
        }
    }
    if (frame.level <= highest) {
        frame.setLevel(highest + 1);
    }
}

} // namespace

std::string_view mouseButtonName(MouseButton button) { return kMouseButtonNames[std::to_underlying(button)]; }

namespace {

// (x, y) inside the frame's rectangle less its `<HitRectInsets>`, in the frame's own scale.
bool hitTest(const LayoutPass& layout, const Frame& frame, float x, float y) {
    const auto rect = layout.screenRect(frame);
    if (!rect) {
        return false;
    }
    const float scale = effectiveScale(frame);
    const auto& [left, right, top, bottom] = frame.hitRectInsets;
    return x >= rect->left + (left * scale) && x < rect->right - (right * scale) &&
           y >= rect->bottom + (bottom * scale) && y < rect->top - (top * scale);
}

} // namespace

Frame* InputRouter::frameAt(float x, float y) const {
    const LayoutPass layout(*m_screen);
    Frame* best = nullptr;
    std::size_t bestIndex = 0;
    const auto frames = m_script->registry().frames();
    for (std::size_t i = 0; i < frames.size(); ++i) {
        Frame& frame = *frames[i];
        if (!frame.mouseEnabled || !frame.visible()) {
            continue;
        }
        if (best != nullptr &&
            std::tie(frame.strata, frame.level, i) < std::tie(best->strata, best->level, bestIndex)) {
            continue;
        }
        if (!hitTest(layout, frame, x, y)) {
            continue;
        }
        best = &frame;
        bestIndex = i;
    }
    return best;
}

// orig: CSimpleFrame_IsPointOn @ 0x0048F730 (docs/re/ui.md): the test a button's press and release make: is the
// mouse on this frame (shown, inside its hit rectangle), whatever lies over it.
bool InputRouter::mouseOn(const Frame& frame) const {
    return frame.visible() && hitTest(LayoutPass(*m_screen), frame, m_x, m_y);
}

void InputRouter::setHovered(Frame* frame, bool motion) {
    if (frame == m_hovered) {
        return;
    }
    lua_State* L = m_script->state();
    if (Frame* old = std::exchange(m_hovered, frame)) {
        old->hovered = false;
        if (isButton(*old)) {
            m_script->applyButtonFont(*old);
        }
        lua::pushBoolean(L, motion ? 1 : 0);
        m_script->run(*old, "OnLeave", 1);
    }
    // The handler above may have moved the mouse's frame on (a frame shown or hidden): only the latest counts.
    if (frame != nullptr && m_hovered == frame) {
        frame->hovered = true;
        if (isButton(*frame)) {
            m_script->applyButtonFont(*frame);
        }
        lua::pushBoolean(L, motion ? 1 : 0);
        m_script->run(*frame, "OnEnter", 1);
    }
}

void InputRouter::mouseMove(float x, float y) {
    m_x = x;
    m_y = y;
    m_script->environment().mouseX = x;
    m_script->environment().mouseY = y;
    setHovered(frameAt(x, y), true);
}

// orig: CSimpleTop_OnMouseDown @ 0x00495470, CSimpleButton_OnMouseDown @ 0x0096FA80 (docs/re/ui.md): the frame
// holding the mouse takes every press until all buttons are up, else the mouse's frame comes to hold it; a
// button pushes and clicks only with the mouse on it, so a second press moved off the button does neither.
bool InputRouter::mouseDown(MouseButton button) {
    m_held |= buttonBit(button);
    Frame* frame = m_pressed != nullptr ? m_pressed : m_hovered;
    if (frame == nullptr) {
        return false;
    }
    m_pressed = frame;
    if (Frame* top = toplevelOf(*frame)) {
        raise(m_script->registry(), *top);
    }
    lua_State* L = m_script->state();
    const std::string_view name = mouseButtonName(button);
    lua_pushlstring(L, name.data(), name.size());
    m_script->run(*frame, "OnMouseDown", 1);
    if (isEditBox(*frame)) {
        m_script->setFocus(frame);
    } else if (isButton(*frame) && frame->enabled() && mouseOn(*frame)) {
        if ((frame->clickDown & buttonBit(button)) != 0) {
            click(*frame, button, true, false);
        }
        frame->pushed = true;
        m_script->updateButtonLook(*frame);
    }
    return true;
}

// orig: CSimpleTop_OnMouseUp @ 0x004947A0, CSimpleButton_OnMouseUp @ 0x0096FB60 (docs/re/ui.md): OnMouseUp on
// the frame holding the mouse, which lets go once no button is held; a PUSHED button clicks when the mouse is
// on it and that release is registered, and goes NORMAL on any release (the other button's later is no click).
// Not done: dragging (the frame's drag mask), the 300 ms double-click window (SDL's click count instead).
bool InputRouter::mouseUp(MouseButton button, bool doubleClick) {
    m_held &= static_cast<std::uint8_t>(~buttonBit(button));
    Frame* frame = m_pressed;
    if (m_held == 0) {
        m_pressed = nullptr;
    }
    if (frame == nullptr) {
        return m_hovered != nullptr;
    }
    lua_State* L = m_script->state();
    const std::string_view name = mouseButtonName(button);
    lua_pushlstring(L, name.data(), name.size());
    m_script->run(*frame, "OnMouseUp", 1);
    if (!isButton(*frame) || !frame->pushed) {
        return true;
    }
    if (frame->enabled() && mouseOn(*frame) && (frame->clickUp & buttonBit(button)) != 0) {
        click(*frame, button, false, doubleClick);
    }
    frame->pushed = false;
    m_script->updateButtonLook(*frame);
    return true;
}

// orig: CSimpleButton::OnClick: a check button flips first, so OnClick reads the new state; a double click
// runs OnDoubleClick instead when the button has one.
void InputRouter::click(Frame& button, MouseButton mouse, bool down, bool doubleClick) {
    lua_State* L = m_script->state();
    const std::string_view name = mouseButtonName(mouse);
    if (doubleClick && button.script("OnDoubleClick") != 0) {
        lua_pushlstring(L, name.data(), name.size());
        m_script->run(button, "OnDoubleClick", 1);
        return;
    }
    if (button.type() == "CheckButton") {
        button.setValue(button.value() != 0.0f ? 0.0f : 1.0f);
        m_script->updateButtonLook(button);
    }
    for (const char* handler : {"PreClick", "OnClick", "PostClick"}) {
        lua_pushlstring(L, name.data(), name.size());
        lua::pushBoolean(L, down ? 1 : 0);
        m_script->run(button, handler, 2);
    }
}

bool InputRouter::keyDown(std::string_view key, KeyModifiers modifiers) {
    if (Frame* edit = m_script->focus()) {
        return editKey(*edit, key, modifiers);
    }
    // Without an edit box's focus the key goes to the top shown frame that takes the keyboard.
    Frame* best = nullptr;
    std::size_t bestIndex = 0;
    const auto frames = m_script->registry().frames();
    for (std::size_t i = 0; i < frames.size(); ++i) {
        Frame& frame = *frames[i];
        if (!frame.keyboardEnabled || !frame.visible()) {
            continue;
        }
        if (best == nullptr ||
            std::tie(best->strata, best->level, bestIndex) < std::tie(frame.strata, frame.level, i)) {
            best = &frame;
            bestIndex = i;
        }
    }
    m_keyDown = best;
    if (best == nullptr) {
        return false;
    }
    lua_pushlstring(m_script->state(), key.data(), key.size());
    m_script->run(*best, "OnKeyDown", 1);
    return true;
}

bool InputRouter::keyUp(std::string_view key) {
    if (m_script->focus() != nullptr) {
        return true;
    }
    Frame* frame = std::exchange(m_keyDown, nullptr);
    if (frame == nullptr) {
        return false;
    }
    lua_pushlstring(m_script->state(), key.data(), key.size());
    m_script->run(*frame, "OnKeyUp", 1);
    return true;
}

namespace {
bool isArrowKey(std::string_view key) {
    return core::iequals(key, "LEFT") || core::iequals(key, "RIGHT") || core::iequals(key, "UP") ||
           core::iequals(key, "DOWN");
}
} // namespace

// The keys an edit box with the focus acts on (orig: CSimpleEditBox::OnKeyDown 0x00967760); it keeps every other
// one from the frames below it, except an arrow pressed without Alt in a box with ignoreArrows (ChatFrame's), which
// goes on to the key bindings. Its text comes through text(), as the client's OnChar. Not yet: the Ctrl keys
// (A selects all, C/X/V the clipboard, ...) and the selection with Shift.
bool InputRouter::editKey(Frame& edit, std::string_view key, KeyModifiers modifiers) {
    if (edit.edit.ignoreArrows && !modifiers.alt && isArrowKey(key)) {
        return false;
    }
    std::string& value = edit.text();
    std::size_t& cursor = edit.edit.cursor;
    cursor = std::min(cursor, value.size());
    // The cursor moves and deletes whole UTF-8 characters.
    const auto previous = [&](std::size_t at) {
        --at;
        while (at > 0 && core::isUtf8Continuation(value[at])) {
            --at;
        }
        return at;
    };
    const auto next = [&](std::size_t at) { return at + core::utf8Length(value, at); };
    // The keys that only run a handler (SPACE's space itself comes as text).
    static constexpr std::array<std::pair<std::string_view, const char*>, 4> kHandlerKeys{
        {
            {"ENTER", "OnEnterPressed"},
            {"ESCAPE", "OnEscapePressed"},
            {"TAB", "OnTabPressed"},
            {"SPACE", "OnSpacePressed"},
        },
    };
    if (const auto* handler =
            std::ranges::find_if(kHandlerKeys, [&](const auto& entry) { return core::iequals(key, entry.first); });
        handler != kHandlerKeys.end()) {
        m_script->run(edit, handler->second);
    } else if (core::iequals(key, "BACKSPACE")) {
        if (cursor > 0) {
            const std::size_t from = previous(cursor);
            value.erase(from, cursor - from);
            cursor = from;
            m_script->editTextChanged(edit, true);
        }
    } else if (core::iequals(key, "DELETE")) {
        if (cursor < value.size()) {
            value.erase(cursor, next(cursor) - cursor);
            m_script->editTextChanged(edit, true);
        }
    } else if (core::iequals(key, "LEFT")) {
        if (cursor > 0) {
            cursor = previous(cursor);
        }
    } else if (core::iequals(key, "RIGHT")) {
        if (cursor < value.size()) {
            cursor = next(cursor);
        }
    } else if (core::iequals(key, "UP") || core::iequals(key, "DOWN")) {
        historyKey(edit, core::iequals(key, "UP"));
    } else if (core::iequals(key, "HOME")) {
        cursor = 0;
    } else if (core::iequals(key, "END")) {
        cursor = value.size();
    }
    edit.edit.blink = 0.0f; // the cursor shows at once after a key
    m_script->updateEditLook(edit);
    return true;
}

// UP and DOWN: a single-line box's history; a multi-line box moves a line (0x00964550): not yet.
void InputRouter::historyKey(Frame& edit, bool up) {
    if (!edit.edit.multiLine) {
        recallHistoryLine(edit, up ? edit.edit.history.previous() : edit.edit.history.next());
    }
}

// A history line into the box (orig: 0x00966580): when it differs from the text (case and all), the text goes and
// the line goes in as typed (the numeric filter skipped, the length limits kept), the cursor after it. The client
// then runs a handler of its own (0x009654E0, +0x3A8 of the box, not identified): not run here.
void InputRouter::recallHistoryLine(Frame& edit, std::optional<std::string_view> line) {
    if (!line || *line == edit.text()) {
        return;
    }
    const bool had = !edit.text().empty();
    edit.text().clear();
    edit.edit.cursor = 0;
    const bool numeric = std::exchange(edit.edit.numeric, false);
    m_script->insertEditText(edit, *line, true);
    edit.edit.numeric = numeric;
    if (edit.text().empty() && had) {
        m_script->editTextChanged(edit, true);
    }
}

bool InputRouter::text(std::string_view typed) {
    Frame* edit = m_script->focus();
    if (edit == nullptr || typed.empty()) {
        return false;
    }
    m_script->insertEditText(*edit, typed, true);
    lua_pushlstring(m_script->state(), typed.data(), typed.size());
    m_script->run(*edit, "OnChar", 1);
    return true;
}

void InputRouter::update(float elapsed) {
    if (m_x >= 0.0f) {
        setHovered(frameAt(m_x, m_y), false);
    }
    if (Frame* edit = m_script->focus()) {
        edit->edit.blink += elapsed;
        m_script->updateEditLook(*edit);
    }
}

} // namespace ow::ui
