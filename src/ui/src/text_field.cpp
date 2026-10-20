#include "ow/ui/text_field.hpp"

namespace ow::ui {
namespace {

bool isContinuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// The length of the code point that starts at `text[at]`: its lead byte and the continuation bytes
// after it.
std::size_t codePointLength(std::string_view text, std::size_t at) {
    std::size_t end = at + 1;
    while (end < text.size() && isContinuation(text[end])) ++end;
    return end - at;
}

// The longest prefix of `text` within `maxLength` bytes that does not end inside a code point.
std::size_t clampToCodePoint(std::string_view text, std::size_t maxLength) {
    if (text.size() <= maxLength) return text.size();
    std::size_t cut = maxLength;
    while (cut > 0 && isContinuation(text[cut])) --cut;
    return cut;
}

} // namespace

void TextField::setText(std::string text) {
    text.resize(clampToCodePoint(text, m_maxLength));
    m_text = std::move(text);
    edited();
}

void TextField::insert(std::string_view utf8) {
    for (std::size_t at = 0; at < utf8.size();) {
        const std::size_t length = codePointLength(utf8, at);
        const auto lead = static_cast<unsigned char>(utf8[at]);
        // Control bytes: Tab and Enter are the screen's, not the field's.
        if (lead >= 0x20 && lead != 0x7F) {
            if (m_text.size() + length > m_maxLength) break; // whole code points only
            m_text.append(utf8.substr(at, length));
        }
        at += length;
    }
    edited();
}

void TextField::backspace() {
    if (m_text.empty()) return;
    std::size_t cut = m_text.size() - 1;
    while (cut > 0 && isContinuation(m_text[cut])) --cut;
    m_text.erase(cut);
    edited();
}

void TextField::edited() {
    if (!m_masked) return;
    std::size_t codePoints = 0;
    for (const char c : m_text) codePoints += isContinuation(c) ? 0 : 1;
    m_stars.assign(codePoints, '*');
}

} // namespace ow::ui
