/// @file input.cpp
#include "ow/ui/input.hpp"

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
        const auto rect = layout.screenRect(frame);
        if (!rect) {
            continue;
        }
        // The insets shrink the rectangle the mouse counts in, in the frame's own scale.
        const float scale = effectiveScale(frame);
        const auto& [left, right, top, bottom] = frame.hitRectInsets;
        if (x < rect->left + (left * scale) || x >= rect->right - (right * scale) ||
            y < rect->bottom + (bottom * scale) || y >= rect->top - (top * scale)) {
            continue;
        }
        best = &frame;
        bestIndex = i;
    }
    return best;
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
        lua_pushboolean(L, motion ? 1 : 0);
        m_script->run(*old, "OnLeave", 1);
    }
    // The handler above may have moved the mouse's frame on (a frame shown or hidden): only the latest counts.
    if (frame != nullptr && m_hovered == frame) {
        frame->hovered = true;
        if (isButton(*frame)) {
            m_script->applyButtonFont(*frame);
        }
        lua_pushboolean(L, motion ? 1 : 0);
        m_script->run(*frame, "OnEnter", 1);
    }
}

void InputRouter::mouseMove(float x, float y) {
    m_x = x;
    m_y = y;
    m_script->environment.mouseX = x;
    m_script->environment.mouseY = y;
    setHovered(frameAt(x, y), true);
}

void InputRouter::mouseDown(MouseButton button) {
    Frame* frame = m_hovered;
    m_pressed = frame;
    if (frame == nullptr) {
        return;
    }
    if (Frame* top = toplevelOf(*frame)) {
        raise(m_script->registry(), *top);
    }
    lua_State* L = m_script->state();
    const std::string_view name = mouseButtonName(button);
    lua_pushlstring(L, name.data(), name.size());
    m_script->run(*frame, "OnMouseDown", 1);
    if (isEditBox(*frame)) {
        m_script->setFocus(frame);
    } else if (isButton(*frame) && frame->enabled) {
        frame->pushed = true;
        m_script->updateButtonLook(*frame);
        if ((frame->clickDown & (1U << std::to_underlying(button))) != 0) {
            click(*frame, button, true, false);
        }
    }
}

void InputRouter::mouseUp(MouseButton button, bool doubleClick) {
    Frame* frame = std::exchange(m_pressed, nullptr);
    if (frame == nullptr) {
        return;
    }
    lua_State* L = m_script->state();
    const std::string_view name = mouseButtonName(button);
    lua_pushlstring(L, name.data(), name.size());
    m_script->run(*frame, "OnMouseUp", 1);
    if (!isButton(*frame) || !frame->pushed) {
        return;
    }
    frame->pushed = false;
    m_script->updateButtonLook(*frame);
    // A release away from the button is no click (the client clicks only the frame still under the mouse).
    if (frame->enabled && frame == m_hovered && (frame->clickUp & (1U << std::to_underlying(button))) != 0) {
        click(*frame, button, false, doubleClick);
    }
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
        button.value = button.value != 0.0f ? 0.0f : 1.0f;
        m_script->updateButtonLook(button);
    }
    for (const char* handler : {"PreClick", "OnClick", "PostClick"}) {
        lua_pushlstring(L, name.data(), name.size());
        lua_pushboolean(L, down ? 1 : 0);
        m_script->run(button, handler, 2);
    }
}

bool InputRouter::keyDown(std::string_view key) {
    if (Frame* edit = m_script->focus) {
        return editKey(*edit, key);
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
    if (m_script->focus != nullptr) {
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

// The keys an edit box with the focus acts on (orig: CSimpleEditBox::OnKeyDown); it keeps every other one
// from the frames below it. Its text comes through text(), as the client's OnChar.
bool InputRouter::editKey(Frame& edit, std::string_view key) {
    std::string& value = edit.text;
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
    if (core::iequals(key, "ENTER")) {
        m_script->run(edit, "OnEnterPressed");
    } else if (core::iequals(key, "ESCAPE")) {
        m_script->run(edit, "OnEscapePressed");
    } else if (core::iequals(key, "TAB")) {
        m_script->run(edit, "OnTabPressed");
    } else if (core::iequals(key, "SPACE")) {
        m_script->run(edit, "OnSpacePressed"); // the space itself comes as text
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
    } else if (core::iequals(key, "HOME")) {
        cursor = 0;
    } else if (core::iequals(key, "END")) {
        cursor = value.size();
    }
    edit.edit.blink = 0.0f; // the cursor shows at once after a key
    m_script->updateEditLook(edit);
    return true;
}

bool InputRouter::text(std::string_view typed) {
    Frame* edit = m_script->focus;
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
    if (Frame* edit = m_script->focus) {
        edit->edit.blink += elapsed;
        m_script->updateEditLook(*edit);
    }
}

} // namespace ow::ui
