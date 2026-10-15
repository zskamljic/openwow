#include "ow/ui/text_field.hpp"

namespace ow::ui {

void TextField::setText(std::string text) {
    if (text.size() > m_maxLength) text.resize(m_maxLength);
    m_text = std::move(text);
}

void TextField::insert(std::string_view utf8) {
    for (const unsigned char c : utf8) {
        if (c < 0x20 || c == 0x7F) continue; // control bytes: Tab and Enter are the screen's, not the field's
        if (m_text.size() >= m_maxLength) break;
        m_text.push_back(static_cast<char>(c));
    }
}

void TextField::backspace() {
    if (!m_text.empty()) m_text.pop_back();
}

std::string TextField::display() const {
    if (!m_masked) return m_text;
    return std::string(m_text.size(), '*');
}

} // namespace ow::ui
