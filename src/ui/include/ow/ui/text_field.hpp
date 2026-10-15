#pragma once

// One text field's edit state: the glue screens (T-0117) use it for the account, password and
// server boxes. Pure logic (no GPU, no SDL), so it is unit-tested; the screen draws display().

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

    // Replaces the contents, clamped to maxLength.
    void setText(std::string text);
    // Appends the printable bytes of `utf8` up to maxLength (control bytes and DEL are dropped).
    void insert(std::string_view utf8);
    // Removes the last byte; does nothing when empty.
    void backspace();
    void clear() { m_text.clear(); }

    // What the screen draws: the text, or one '*' per byte when the field is masked.
    [[nodiscard]] std::string display() const;

private:
    std::string m_text;
    std::size_t m_maxLength;
    bool m_masked;
};

} // namespace ow::ui
