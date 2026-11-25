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
#include <cmath>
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
void raise(const FrameRegistry& registry, Frame& frame) {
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

// A frame moved by the top's capture (FUN_00493CE0 -> FUN_0048E9C0 -> FUN_0048ABD0, case 3 at
// 0x0048AD1B): delta mouse units become offsets in the frame's own scale. A clamped frame is kept inside
// the screen plus its SetClampRectInsets (the top's clamp rect at FUN_0048ABD0 +0x1A..+0x1D).
void moveFrame(Frame& frame, const Screen& screen, float dx, float dy) {
    const auto before = LayoutPass(screen).screenRect(frame);
    if (!before) {
        return;
    }
    if (frame.clampedToScreen) {
        const auto& inset = frame.clampInsets; // left, right, top, bottom
        dx = std::clamp(dx, -before->left - inset[0], screen.width + inset[1] - before->right);
        dy = std::clamp(dy, -before->bottom - inset[3], screen.height + inset[2] - before->top);
    }
    if (dx == 0.0f && dy == 0.0f) {
        return;
    }
    const float scale = effectiveScale(frame);
    frame.translate(dx / scale, dy / scale);
}

} // namespace

std::string_view mouseButtonName(MouseButton button) { return kMouseButtonNames[std::to_underlying(button)]; }

std::uint8_t parseMouseButtonMask(std::string_view name) {
    if (core::iequals(name, "Any")) {
        return 0x1F;
    }
    for (std::size_t i = 0; i < kMouseButtonNames.size(); ++i) {
        if (core::iequals(name, kMouseButtonNames[i])) {
            return static_cast<std::uint8_t>(1U << i);
        }
    }
    return 0;
}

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

// orig: CSimpleTop_OnMouseMove 0x004945A0 and CSimpleFrame_MouseMoveCheck 0x0048F950 (docs/re/ui.md).
// With a capture (StartMoving/drag) only the captured frame is moved; the normal enter/leave dispatch is
// skipped. An armed drag starts at squared movement 0x00AC1264 = 0.0001 from its press position, runs
// OnDragStart and clears the remembered press position (+0x128/+0x12C).
void InputRouter::mouseMove(float x, float y) {
    m_x = x;
    m_y = y;
    m_script->environment().mouseX = x;
    m_script->environment().mouseY = y;

    if (Frame* moving = m_script->moving()) {
        moveFrame(*moving, *m_screen, x - m_script->moveOriginX(), y - m_script->moveOriginY());
        m_script->advanceMoveOrigin(x, y);
        return;
    }

    if (Frame* pressed = m_pressed; pressed != nullptr && pressed->dragArmed && !pressed->dragging) {
        const float dx = x - pressed->dragX;
        const float dy = y - pressed->dragY;
        if (dx * dx + dy * dy >= 0.0001f) {
            pressed->dragging = true;
            pressed->dragX = 0.0f;
            pressed->dragY = 0.0f;
            lua_State* L = m_script->state();
            const std::string_view name = mouseButtonName(m_dragButton);
            lua_pushlstring(L, name.data(), name.size());
            m_script->run(*pressed, "OnDragStart", 1);
            if (m_script->moving() != nullptr) {
                return;
            }
        }
    }

    setHovered(frameAt(x, y), true);
}

// orig: CSimpleTop_OnMouseDown @ 0x00495470, CSimpleButton_OnMouseDown @ 0x0096FA80 (docs/re/ui.md): the frame
// holding the mouse takes every press until all buttons are up, else the mouse's frame comes to hold it; a
// button pushes and clicks only with the mouse on it, so a second press moved off the button does neither.
void InputRouter::setModifiers(KeyModifiers modifiers) { m_script->environment().modifiers = modifiers; }

bool InputRouter::mouseDown(MouseButton button) {
    m_script->environment().lastButton = button;
    m_held |= buttonBit(button);
    Frame* frame = m_pressed != nullptr ? m_pressed : m_hovered;
    if (frame == nullptr) {
        return false;
    }
    m_pressed = frame;
    if (Frame* top = toplevelOf(*frame)) {
        raise(m_script->registry(), *top);
    }
    const std::uint8_t bit = buttonBit(button);
    if ((frame->dragMask & bit) != 0) {
        frame->dragArmed = true;
        frame->dragging = false;
        frame->dragX = m_x;
        frame->dragY = m_y;
        m_dragButton = button;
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

// orig: CSimpleTop_OnMouseUp @ 0x004947A0, CSimpleFrame_OnMouseUp @ 0x0048FCE0 and CSimpleButton_OnMouseUp
// @ 0x0096FB60 (docs/re/ui.md): a release in the drag mask ends a drag with OnDragStop (vtable +0xBC) and
// returns 1 without OnMouseUp; else OnMouseUp on the frame holding the mouse, which lets go once no button is
// held. A PUSHED button clicks when the mouse is on it and that release is registered, and goes NORMAL on any
// release. Not done: the 300 ms double-click window (SDL's click count instead).
bool InputRouter::mouseUp(MouseButton button, bool doubleClick) {
    const std::uint8_t bit = buttonBit(button);
    m_held &= static_cast<std::uint8_t>(~bit);
    Frame* frame = m_pressed;
    if (m_held == 0) {
        m_pressed = nullptr;
    }
    if (frame == nullptr) {
        return m_hovered != nullptr;
    }
    if (frame->dragging && (frame->dragMask & bit) != 0) {
        frame->dragging = false;
        frame->dragArmed = false;
        frame->dragX = 0.0f;
        frame->dragY = 0.0f;
        m_script->run(*frame, "OnDragStop", 0);
        if (m_script->moving() == frame) {
            m_script->stopMoving();
        }
        return true;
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
    setModifiers(modifiers);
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

// UP and DOWN: a single-line box's history; a multi-line box moves a visual line (0x00964550).
void InputRouter::historyKey(Frame& edit, bool up, bool shift) {
    if (!edit.edit.multiLine) {
        recallHistoryLine(edit, up ? edit.edit.history.previous() : edit.edit.history.next());
        return;
    }
    lineMove(edit, up ? -1 : 1, shift);
}

// 0x00964550: the current line's index among the FontString's wrapped lines, clamp it to one step,
// measure the distance from the line's start to the caret (0x00962EA0), then convert that width back
// into a byte offset on the new line (0x00962D50). Shift extends the selection instead of clearing it.
void InputRouter::lineMove(Frame& edit, int direction, bool shift) {
    const auto lines = m_script->editLines(edit);
    if (lines.empty()) {
        return;
    }
    const FrameScript::EditPoint point = m_script->editPointAt(edit, edit.edit.cursor);
    const std::size_t target =
        std::clamp(static_cast<int>(point.line) + direction, 0, static_cast<int>(lines.size()) - 1);
    if (target == point.line) {
        return;
    }
    const std::string_view text = edit.text();
    const std::size_t at = lines[target].firstByte;
    std::size_t best = at;
    float bestDistance = std::abs(m_script->editPointAt(edit, at).x - point.x);
    const std::size_t last = std::min(lines[target].endByte, text.size());
    for (std::size_t i = at;;) {
        const float x = m_script->editPointAt(edit, i).x;
        const float distance = std::abs(x - point.x);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = i;
        }
        if (i == last) {
            break;
        }
        i += core::utf8Length(text, i);
    }
    InputRouter::stepEditCursor(edit, best, shift);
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
    m_script->editCursorChanged(edit);
}

bool InputRouter::text(std::string_view typed) {
    Frame* edit = m_script->focus();
    if (edit == nullptr || typed.empty()) {
        return false;
    }
    insertTyped(*edit, typed); // a selection is replaced (0x00965960)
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
