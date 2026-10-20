#pragma once

// One text field's edit state: the glue screens (T-0117) use it for the account, password and
// server boxes, the HUD for the chat line. Pure logic (no GPU, no SDL), so it is unit-tested; the
// screen draws display(). The text is UTF-8 and every edit keeps whole code points: a half one
// would be sent to the server as broken text. maxLength counts bytes, as the server's limits do.

#include <cstddef>
#include <string>
#include <string_view>

namespace ow::ui {

class TextField {
public:
    explicit TextField(std::size_t maxLength = 64, bool masked = false) : m_maxLength(maxLength), m_masked(masked) {}

    [[nodiscard]] const std::string& text() const { return m_text; }
    [[nodiscard]] bool masked() const { return m_masked; }
    [[nodiscard]] std::size_t maxLength() const { return m_maxLength; }
    [[nodiscard]] bool empty() const { return m_text.empty(); }

    // Replaces the contents, clamped to maxLength (at a code point boundary).
    void setText(std::string text);
    // Appends the code points of `utf8` while they fit in maxLength (control bytes and DEL are dropped).
    void insert(std::string_view utf8);
    // Removes the last code point; does nothing when empty.
    void backspace();
    void clear() {
        m_text.clear();
        m_stars.clear();
    }

    // What the screen draws: the text, or one '*' per code point when the field is masked. A view
    // into the field, valid until the next edit (drawn every frame, so never a copy).
    [[nodiscard]] std::string_view display() const { return m_masked ? m_stars : m_text; }

private:
    void edited(); // keeps m_stars in step with m_text

    std::string m_text;
    std::string m_stars; // display() of a masked field
    std::size_t m_maxLength;
    bool m_masked;
};

} // namespace ow::ui
