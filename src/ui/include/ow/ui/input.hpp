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
#include <optional>
#include <string_view>

namespace ow::ui {

class Frame;
class FrameScript;

enum class MouseButton : std::uint8_t { Left, Right, Middle, Button4, Button5 };
// "LeftButton", "RightButton", "MiddleButton", "Button4", "Button5": what the handlers get.
[[nodiscard]] std::string_view mouseButtonName(MouseButton button);
/// The bit "LeftButton"/"RightButton"/"MiddleButton"/"Button4"/"Button5"/"Any" has in the masks; 0 for
/// anything else (RegisterForClicks, RegisterForDrag).
[[nodiscard]] std::uint8_t parseMouseButtonMask(std::string_view name);

// The modifier keys held with a key (the client asks its keyboard state, 0x0047D230: 0/1 shift, 2/3 ctrl, 4/5 alt).
struct KeyModifiers {
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
};

class InputRouter {
public:
    // An edit box's cursor moves (edit_keys.cpp).
    enum class CursorMove : std::uint8_t { Left, Right, WordLeft, WordRight, LineStart, LineEnd, TextStart, TextEnd };
    // Both are non-owning observers and must outlive the router.
    InputRouter(FrameScript& script, const Screen& screen) : m_script(&script), m_screen(&screen) {}

    // The mouse moved to (x, y): the frame under it changes (OnLeave on the old one, OnEnter on the new).
    void mouseMove(float x, float y);
    // A press: OnMouseDown on the frame holding the mouse (the one the first of the held buttons went to),
    // else on the frame under the mouse, which then holds it; an enabled button with the mouse on it goes
    // PUSHED (and clicks now if registered for this button's press), an edit box takes the focus, a toplevel
    // frame comes to the front. True when a frame took it.
    bool mouseDown(MouseButton button);
    // A release: OnMouseUp on the frame holding the mouse, which lets go once no button is held; a pushed
    // button goes NORMAL again and clicks when the mouse is still on it. `doubleClick`: the second click of a
    // double click (OnDoubleClick when it has one). True when a frame held the mouse or is under it.
    bool mouseUp(MouseButton button, bool doubleClick = false);
    // The modifiers the host's keyboard state holds now, as the macro conditions read them (0x005EF040).
    void setModifiers(KeyModifiers modifiers);
    // A key by the client's name ("ENTER", "TAB", "ESCAPE", "BACKSPACE", "LEFT", "A", ...) with the modifiers
    // held. True when a frame took it; an edit box with ignoreArrows leaves an arrow pressed without Alt.
    bool keyDown(std::string_view key, KeyModifiers modifiers = {});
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
    [[nodiscard]] bool mouseOn(const Frame& frame) const;
    void click(Frame& button, MouseButton mouse, bool down, bool doubleClick);
    // An edit box's keys (edit_keys.cpp, orig: 0x00967760).
    enum class TextDelete : std::uint8_t { Back, Forward, WordBack, WordForward, ToEnd, ToStart };
    bool editKey(Frame& edit, std::string_view key, KeyModifiers modifiers);
    void editLetterKey(Frame& edit, char letter, KeyModifiers modifiers);
    void editNamedKey(Frame& edit, std::string_view key, KeyModifiers modifiers);
    void deleteText(Frame& edit, TextDelete what);
    void deleteRange(Frame& edit, std::size_t from, std::size_t to);
    void deleteSelection(Frame& edit);
    static void stepEditCursor(Frame& edit, std::size_t to, bool shift);
    void copySelection(const Frame& edit);
    void paste(Frame& edit);
    void insertTyped(Frame& edit, std::string_view text);
    void historyKey(Frame& edit, bool up, bool shift);
    void lineMove(Frame& edit, int direction, bool shift);
    void recallHistoryLine(Frame& edit, std::optional<std::string_view> line);

    FrameScript* m_script;  // never null
    const Screen* m_screen; // never null
    float m_x = -1.0f;
    float m_y = -1.0f;
    MouseButton m_dragButton = MouseButton::Left; ///< the button whose press armed the current drag
    Frame* m_hovered = nullptr;
    Frame* m_pressed = nullptr; // the frame holding the mouse: the first press's, until no button is held
    std::uint8_t m_held = 0;    // the buttons down, one bit per MouseButton
    Frame* m_keyDown = nullptr; // the frame OnKeyDown went to, for OnKeyUp
};

} // namespace ow::ui
