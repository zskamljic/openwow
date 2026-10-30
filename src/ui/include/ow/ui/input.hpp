#pragma once
// The mouse and the keyboard into the frame tree (the client's CSimpleTop, docs/re/ui.md "Input"): the frame
// under the mouse (OnEnter/OnLeave, its HIGHLIGHT layer), presses and clicks (OnMouseDown/OnMouseUp, a
// button's PUSHED state, PreClick/OnClick/PostClick), the keys and text an edit box with the focus takes
// (Enter, Tab, Escape, editing, OnTextChanged, OnChar), and OnKeyDown/OnKeyUp for the top frame that
// takes the keyboard. The host turns its window's events into these calls; positions are in UI units,
// y up from the bottom, as the layout's.
//
//   InputRouter input(script, screen);
//   input.mouseMove(x, y);  input.mouseDown(MouseButton::Left);  input.mouseUp(MouseButton::Left);
//   input.keyDown("TAB");   input.text("a");   input.update(dt);  // the cursor's blink
//   list.collect(registry, screen, input.hovered());

#include "ow/ui/layout.hpp"

#include <cstdint>
#include <string_view>

namespace ow::ui {

class Frame;
class FrameScript;

enum class MouseButton : std::uint8_t { Left, Right, Middle, Button4, Button5 };
// "LeftButton", "RightButton", "MiddleButton", "Button4", "Button5": what the handlers get.
[[nodiscard]] std::string_view mouseButtonName(MouseButton button);

class InputRouter {
public:
    // Both are non-owning observers and must outlive the router.
    InputRouter(FrameScript& script, const Screen& screen) : m_script(&script), m_screen(&screen) {}

    // The mouse moved to (x, y): the frame under it changes (OnLeave on the old one, OnEnter on the new).
    void mouseMove(float x, float y);
    // A press: OnMouseDown on the frame under the mouse; an enabled button goes PUSHED (and clicks now if
    // registered for this button's press), an edit box takes the focus, a toplevel frame comes to the front.
    void mouseDown(MouseButton button);
    // A release: OnMouseUp on the frame that was pressed; a button goes NORMAL again and clicks when the
    // mouse is still over it. `doubleClick`: the second click of a double click (OnDoubleClick when it has one).
    void mouseUp(MouseButton button, bool doubleClick = false);
    // A key by the client's name ("ENTER", "TAB", "ESCAPE", "BACKSPACE", "LEFT", "A", ...). True when a
    // frame took it.
    bool keyDown(std::string_view key);
    bool keyUp(std::string_view key);
    // Typed text (UTF-8, one or more characters) into the edit box with the focus. True when one took it.
    bool text(std::string_view typed);
    // Once a frame: the frames may have moved, shown or hidden under a still mouse; the cursor blinks.
    void update(float elapsed);

    // The frame under the mouse that takes it, or null (the one whose HIGHLIGHT layer draws).
    [[nodiscard]] const Frame* hovered() const { return m_hovered; }
    // The mouse-enabled frame at (x, y): the top one by strata, level and then the latest made.
    [[nodiscard]] Frame* frameAt(float x, float y) const;

private:
    void setHovered(Frame* frame, bool motion);
    void click(Frame& button, MouseButton mouse, bool down, bool doubleClick);
    bool editKey(Frame& edit, std::string_view key);

    FrameScript* m_script;  // never null
    const Screen* m_screen; // never null
    float m_x = -1.0f;
    float m_y = -1.0f;
    Frame* m_hovered = nullptr;
    Frame* m_pressed = nullptr; // the frame a press went to, until its release
    Frame* m_keyDown = nullptr; // the frame OnKeyDown went to, for OnKeyUp
};

} // namespace ow::ui
