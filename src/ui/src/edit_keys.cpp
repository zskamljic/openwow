// An edit box's keys (orig: CSimpleEditBox::OnKeyDown 0x00967760; docs/re/ui.md "Edit box keys"): the moves, the
// selection Shift makes, the deletes, the clipboard and the Ctrl keys. Positions are byte offsets into the text; a
// move/delete steps one client unit (0x00962D50's table at +0x2B8), which groups escape codes with the visible
// character they colour or link (T-0504).
#include "ow/core/strings.hpp"
#include "ow/core/utf8.hpp"
#include "ow/ui/font.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/input.hpp"
#include "ow/ui/widget.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cwctype>
#include <string>
#include <utility>

namespace ow::ui {

namespace {

bool isArrowKey(std::string_view key) {
    return core::iequals(key, "LEFT") || core::iequals(key, "RIGHT") || core::iequals(key, "UP") ||
           core::iequals(key, "DOWN");
}

// The client fills a per-byte table with Text_Utf8EscapeScanner's units (0x00962CC0) and 0x00962D50 groups
// them: an opening |c/|H/|T steps together with the next visible character, a closing |r/|h/|t with the
// character before it; with the key handlers' param_4 = 1 a whole link is one unit. HighlightText asks for
// raw bytes instead (param_4 = 0, 0x009636A0). T-0504.
bool isOpener(std::uint8_t kind) { return kind == 1 || kind == 5 || kind == 7; }
bool isCloser(std::uint8_t kind) { return kind == 2 || kind == 6 || kind == 8; }

// The unit boundary strictly before `at`: the client's table lookup steps back over the zero entries (the
// bytes inside a multi-byte unit) to the previous unit's first byte. A cursor inside a unit lands on that
// unit's start (0x00962D50).
std::size_t unitStart(std::string_view text, std::size_t at) {
    std::size_t start = 0;
    for (std::size_t p = 0; p < at;) {
        const std::size_t next = p + textUnit(text, p).length;
        if (next >= at) {
            break;
        }
        start = next;
        p = next;
    }
    return start;
}

std::size_t nextUnit(std::string_view text, std::size_t at) {
    if (at >= text.size()) {
        return at;
    }
    std::size_t p = at;
    bool insideLink = false;
    while (p < text.size()) {
        const TextUnit unit = textUnit(text, p);
        std::uint8_t kind = unit.kind;
        p += unit.length;
        if (kind == 5) {
            insideLink = true;
        }
        while (kind == 1 && p < text.size()) { // an opener and the glyph it colours are one unit
            const TextUnit following = textUnit(text, p);
            kind = following.kind;
            p += following.length;
            if (kind == 5) {
                insideLink = true;
            }
        }
        if (kind == 5 || kind == 7 || (insideLink && kind != 6)) {
            continue;
        }
        while (p < text.size() && isCloser(textUnit(text, p).kind)) { // a closer joins the unit before it
            p += textUnit(text, p).length;
        }
        break;
    }
    return p;
}

// The client's unit table marks the inside of a link with bit 31 (+0x2B8, set at |H and cleared after |h).
bool insideLinkAt(std::string_view text, std::size_t at) {
    bool inside = false;
    for (std::size_t p = 0; p <= at && p < text.size();) {
        const TextUnit unit = textUnit(text, p);
        if (unit.kind == 5) {
            inside = true;
        }
        p += unit.length;
        if (unit.kind == 6) {
            inside = false;
        }
    }
    return inside;
}

std::size_t previousUnit(std::string_view text, std::size_t at) {
    if (at == 0) {
        return 0;
    }
    std::size_t p = unitStart(text, at);
    while (p > 0) {
        const std::uint8_t kind = textUnit(text, p).kind;
        // A closer joins the unit before it; with param_4 = 1 every unit inside a link joins its opener.
        if (!isCloser(kind) && (!insideLinkAt(text, p) || isOpener(kind))) {
            break;
        }
        const std::size_t before = unitStart(text, p);
        if (before == p) {
            break;
        }
        p = before;
    }
    const std::size_t before = unitStart(text, p);
    return before < p && isOpener(textUnit(text, before).kind) ? before : p;
}

// The character starting at `at` is white space (iswspace of the decoded code point, as 0x0047BD40 + _iswspace).
bool spaceAt(std::string_view text, std::size_t at) {
    const auto c = core::decodeUtf8(text, at);
    return std::iswspace(static_cast<wint_t>(c.value)) != 0;
}

bool hasSelection(const Frame::EditBox& e) { return e.selStart != e.selEnd; }
void clearSelection(Frame::EditBox& e) { e.selStart = e.selEnd = 0; }

// One step of the cursor to `to` (orig: the body of 0x00963CD0 and its kin): without Shift the selection goes;
// with it an empty selection starts at the cursor and the end the cursor leaves follows it (0x009631A0).
void stepCursor(Frame::EditBox& e, std::size_t to, std::size_t size, bool shift) {
    if (!shift) {
        clearSelection(e);
    } else {
        if (!hasSelection(e)) {
            e.selStart = e.selEnd = e.cursor;
        }
        const std::size_t clamped = std::min(to, size);
        if (to < e.cursor) {
            (clamped < e.selStart ? e.selStart : e.selEnd) = clamped;
        } else if (to > e.cursor) {
            (clamped <= e.selEnd ? e.selStart : e.selEnd) = clamped;
        }
    }
    e.cursor = to;
}

} // namespace

void InputRouter::stepEditCursor(Frame& edit, std::size_t to, bool shift) {
    stepCursor(edit.edit, to, edit.text().size(), shift);
}

// The selected bytes go (orig: 0x00963260, clamped to the text, then 0x00962F90): the cursor where they began.
void InputRouter::deleteRange(Frame& edit, std::size_t from, std::size_t to) {
    std::string& value = edit.text();
    from = std::min(from, value.size());
    to = std::clamp(to, from, value.size());
    edit.edit.cursor = from;
    clearSelection(edit.edit);
    if (to > from) {
        value.erase(from, to - from);
        m_script->editTextChanged(edit, true);
        m_script->editCursorChanged(edit);
    }
}

void InputRouter::deleteSelection(Frame& edit) { deleteRange(edit, edit.edit.selStart, edit.edit.selEnd); }

// 0x009632D0: the selection to the clipboard; a password box copies nothing (an empty string). The client
// filters it through 0x006BDC50 with flags 0x1500 (0x00AD99C8's table): drop |c/|r (0x100), link markup
// (0x400) and texture markup (0x1000), turn |n/CR/LF/CRLF into one '\n' (0x200 clear) and || into '|'
// (0x800 clear). Ordinary text is copied unchanged. T-0504.
void InputRouter::copySelection(const Frame& edit) {
    const auto& e = edit.edit;
    const auto& set = m_script->environment().setClipboardText;
    if (!hasSelection(e) || !set) {
        return;
    }
    if (e.password) {
        set("");
        return;
    }
    const std::string_view text = edit.text();
    const std::size_t from = std::min(e.selStart, text.size());
    const std::size_t to = std::clamp(e.selEnd, from, text.size());
    std::string copied;
    copied.reserve(to - from);
    for (std::size_t at = from; at < to;) {
        const TextUnit unit = textUnit(text, at);
        const std::size_t length = std::min(unit.length, to - at); // the filter stops at the selection's end
        switch (unit.kind) {
        case 1: // |cAARRGGBB
        case 2: // |r
        case 5: // |H...|h
        case 6: // |h
        case 7: // |T...|t
        case 8: // |t
            break;
        case 3: copied += '\n'; break;
        case 4: copied += '|'; break;
        default: copied.append(text.substr(at, length)); break;
        }
        at += length;
    }
    set(copied);
}

// 0x00965ED0 -> 0x00965CE0 for each character: a tab is four spaces, other control characters are dropped (a line
// break kept in a multi-line box), '|' doubles to "||", the rest goes in as typed (replacing the selection).
void InputRouter::paste(Frame& edit) {
    const auto& get = m_script->environment().clipboardText;
    if (!get) {
        return;
    }
    const std::string text = get();
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t length = core::utf8Length(text, at);
        const std::string_view letter = std::string_view(text).substr(at, length);
        at += length;
        const auto c = static_cast<unsigned char>(letter.front());
        if (letter.size() == 1 && (c < 0x20 || c == 0x7F)) {
            if (c == '\t') {
                insertTyped(edit, "    ");
                continue;
            }
            if (!edit.edit.multiLine || c != '\n') {
                continue;
            }
        }
        insertTyped(edit, letter == "|" ? std::string_view("||") : letter);
    }
}

// Text as typed (orig: 0x00965960): a selection is replaced.
void InputRouter::insertTyped(Frame& edit, std::string_view text) {
    if (hasSelection(edit.edit)) {
        deleteSelection(edit);
    }
    m_script->insertEditText(edit, text, true);
}

namespace {

// The word and line moves step one unit at a time while a test holds, as the client's loops do.
void stepWhile(Frame::EditBox& e, std::string_view text, bool forward, bool shift,
               bool (*test)(std::string_view, std::size_t)) {
    if (forward) {
        while (e.cursor < text.size() && test(text, e.cursor)) {
            stepCursor(e, nextUnit(text, e.cursor), text.size(), shift);
        }
    } else {
        while (e.cursor > 0 && test(text, e.cursor)) {
            stepCursor(e, previousUnit(text, e.cursor), text.size(), shift);
        }
    }
}

// The tests stepWhile asks at the cursor: the character before it (going back) or at it (going forward).
bool spaceBefore(std::string_view text, std::size_t at) { return spaceAt(text, previousUnit(text, at)); }
bool wordBefore(std::string_view text, std::size_t at) { return !spaceBefore(text, at); }
bool wordAfter(std::string_view text, std::size_t at) { return !spaceAt(text, at); }
bool spaceAfter(std::string_view text, std::size_t at) { return spaceAt(text, at); }
bool notLineBefore(std::string_view text, std::size_t at) { return text[at - 1] != '\n'; }
bool notLineAfter(std::string_view text, std::size_t at) { return text[at] != '\n'; }
bool always(std::string_view /*text*/, std::size_t /*at*/) { return true; }

// The cursor moves (orig: Left 0x00964000, Right 0x00963D80, a word left 0x00964050 and right 0x00963E40, the
// line's start 0x00964200 and end 0x009642E0, the text's 0x009643C0 and 0x00964480). Each steps one client unit at
// a time; without Shift a selection that is left is cleared at the end.
void moveCursor(Frame& edit, InputRouter::CursorMove move, bool shift) {
    using Move = InputRouter::CursorMove;
    auto& e = edit.edit;
    const std::string_view text = edit.text();
    e.cursor = core::utf8Floor(text, e.cursor);
    switch (move) {
    case Move::Left:
        if (e.cursor > 0) {
            stepCursor(e, previousUnit(text, e.cursor), text.size(), shift);
        }
        break;
    case Move::Right:
        if (e.cursor < text.size()) {
            stepCursor(e, nextUnit(text, e.cursor), text.size(), shift);
        }
        break;
    case Move::WordLeft:
        stepWhile(e, text, false, shift, spaceBefore);
        stepWhile(e, text, false, shift, wordBefore);
        break;
    case Move::WordRight:
        stepWhile(e, text, true, shift, wordAfter);
        stepWhile(e, text, true, shift, spaceAfter);
        break;
    case Move::LineStart: stepWhile(e, text, false, shift, notLineBefore); break;
    case Move::LineEnd: stepWhile(e, text, true, shift, notLineAfter); break;
    case Move::TextStart: stepWhile(e, text, false, shift, always); break;
    case Move::TextEnd: stepWhile(e, text, true, shift, always); break;
    }
    if (!shift) {
        clearSelection(e);
    }
}

} // namespace

// The deletes (orig: Backspace 0x00963B10, Ctrl-Backspace and Ctrl-W 0x00963B60, Delete and Ctrl-D 0x009639B0,
// Ctrl-Delete 0x00963A10): a selection goes instead, if there is one. A word: the white space next to the cursor,
// then the rest of the word. Ctrl-K (0x00963C90) and Ctrl-U (0x00963C60) take the text after or before the cursor
// whatever is selected.
void InputRouter::deleteText(Frame& edit, TextDelete what) {
    auto& e = edit.edit;
    const std::string_view text = edit.text();
    e.cursor = core::utf8Floor(text, e.cursor);
    if (what == TextDelete::ToEnd) {
        deleteRange(edit, e.cursor, text.size());
        return;
    }
    if (what == TextDelete::ToStart) {
        deleteRange(edit, 0, e.cursor);
        return;
    }
    if (hasSelection(e)) {
        deleteSelection(edit);
        return;
    }
    std::size_t from = e.cursor;
    std::size_t to = e.cursor;
    switch (what) {
    case TextDelete::Back: from = previousUnit(text, to); break;
    case TextDelete::Forward: to = nextUnit(text, from); break;
    case TextDelete::WordBack:
        while (from > 0 && spaceAt(text, previousUnit(text, from))) {
            from = previousUnit(text, from);
        }
        while (from > 0 && !spaceAt(text, previousUnit(text, from))) {
            from = previousUnit(text, from);
        }
        break;
    case TextDelete::WordForward:
        while (to < text.size() && spaceAt(text, to)) {
            to = nextUnit(text, to);
        }
        while (to < text.size() && !spaceAt(text, to)) {
            to = nextUnit(text, to);
        }
        break;
    case TextDelete::ToEnd:
    case TextDelete::ToStart: break;
    }
    if (to > from) {
        deleteRange(edit, from, to);
    }
}

// The keys an edit box with the focus acts on (orig: CSimpleEditBox::OnKeyDown 0x00967760); it keeps every other
// one from the frames below it, except an arrow pressed without Alt in a box with ignoreArrows (ChatFrame's), which
// goes on to the key bindings. Its text comes through text(), as the client's OnChar. Up and Down move by visual
// line in a multi-line box (0x00964550).
bool InputRouter::editKey(Frame& edit, std::string_view key, KeyModifiers modifiers) {
    if (edit.edit.ignoreArrows && !modifiers.alt && isArrowKey(key)) {
        return false;
    }
    const std::size_t beforeCursor = edit.edit.cursor;
    const std::size_t beforeText = edit.text().size();
    // The keys that only run a handler (SPACE's space itself comes as text).
    static constexpr std::array<std::pair<std::string_view, const char*>, 4> kHandlerKeys{
        {
            {"ENTER", "OnEnterPressed"},
            {"ESCAPE", "OnEscapePressed"},
            {"TAB", "OnTabPressed"},
            {"SPACE", "OnSpacePressed"},
        },
    };
    const auto is = [&](std::string_view name) { return core::iequals(key, name); };
    if (const auto* handler = std::ranges::find_if(kHandlerKeys, [&](const auto& entry) { return is(entry.first); });
        handler != kHandlerKeys.end()) {
        m_script->run(edit, handler->second);
    } else if (key.size() == 1) {
        editLetterKey(edit, static_cast<char>(std::toupper(static_cast<unsigned char>(key.front()))), modifiers);
    } else {
        editNamedKey(edit, key, modifiers);
    }
    edit.edit.blink = 0.0f; // the cursor shows at once after a key
    m_script->updateEditLook(edit);
    // insertEditText/deleteRange fire for the keys that change the text; a move alone needs its own event.
    if (edit.edit.cursor != beforeCursor && edit.text().size() == beforeText) {
        m_script->editCursorChanged(edit);
    }
    return true;
}

// Backspace, Delete, Insert, the arrows, Home and End (0x00967760's cases 0x202..0x20B).
void InputRouter::editNamedKey(Frame& edit, std::string_view key, KeyModifiers modifiers) {
    const auto& e = edit.edit;
    const bool ctrl = modifiers.ctrl;
    const bool shift = modifiers.shift;
    const auto is = [&](std::string_view name) { return core::iequals(key, name); };
    // The moves: the plain key's, then Ctrl's.
    struct MoveKey {
        std::string_view name;
        CursorMove plain, withCtrl;
    };
    static constexpr std::array<MoveKey, 4> kMoves{
        {
            {.name = "LEFT", .plain = CursorMove::Left, .withCtrl = CursorMove::WordLeft},
            {.name = "RIGHT", .plain = CursorMove::Right, .withCtrl = CursorMove::WordRight},
            {.name = "HOME", .plain = CursorMove::LineStart, .withCtrl = CursorMove::TextStart},
            {.name = "END", .plain = CursorMove::LineEnd, .withCtrl = CursorMove::TextEnd},
        },
    };
    if (const auto* m = std::ranges::find_if(kMoves, [&](const MoveKey& k) { return is(k.name); }); m != kMoves.end()) {
        moveCursor(edit, ctrl ? m->withCtrl : m->plain, shift);
        return;
    }
    if (is("BACKSPACE")) {
        deleteText(edit, ctrl ? TextDelete::WordBack : TextDelete::Back);
    } else if (is("DELETE")) {
        if (!shift) {
            deleteText(edit, ctrl ? TextDelete::WordForward : TextDelete::Forward);
        } else if (hasSelection(e)) { // Shift-Delete cuts
            copySelection(edit);
            deleteSelection(edit);
        }
    } else if (is("INSERT")) {
        if (!ctrl && shift) { // Shift-Insert pastes, Ctrl-Insert copies
            paste(edit);
        } else if (ctrl && hasSelection(e)) {
            copySelection(edit);
        }
    } else if (is("UP") || is("DOWN")) {
        historyKey(edit, is("UP"), shift);
    }
}

// The Ctrl letters (0x00967760's cases 0x41..0x77): A selects all, B and F move left and right (Shift selecting),
// C copies, X cuts, V pastes, D deletes forward, K and U kill to the end and the start, W deletes a word back, N and
// P recall the next and previous history line (in a multi-line box too). Without Ctrl a letter does nothing here: its
// text comes as OnChar.
void InputRouter::editLetterKey(Frame& edit, char letter, KeyModifiers modifiers) {
    if (!modifiers.ctrl) {
        return;
    }
    auto& e = edit.edit;
    switch (letter) {
    case 'A':
        e.selStart = 0;
        e.selEnd = edit.text().size();
        break;
    case 'B': moveCursor(edit, CursorMove::Left, modifiers.shift); break;
    case 'F': moveCursor(edit, CursorMove::Right, modifiers.shift); break;
    case 'C':
    case 'X':
        if (hasSelection(e)) {
            copySelection(edit);
            if (letter == 'X') {
                deleteSelection(edit);
            }
        }
        break;
    case 'V': paste(edit); break;
    case 'D': deleteText(edit, TextDelete::Forward); break;
    case 'K': deleteText(edit, TextDelete::ToEnd); break;
    case 'U': deleteText(edit, TextDelete::ToStart); break;
    case 'W': deleteText(edit, TextDelete::WordBack); break;
    case 'N': recallHistoryLine(edit, e.history.next()); break;
    case 'P': recallHistoryLine(edit, e.history.previous()); break;
    default: break;
    }
}

} // namespace ow::ui
