#include "ow/ui/edit_history.hpp"

namespace ow::ui {

void EditHistory::resize(std::size_t size) {
    m_slots.resize(size);
    if (m_cursor >= size) {
        m_cursor = size == 0 ? 0 : size - 1;
    }
}

void EditHistory::add(std::string_view line) {
    if (m_slots.empty()) {
        return;
    }
    m_slots[m_cursor] = std::string(line);
    m_cursor = (m_cursor + 1) % m_slots.size();
}

void EditHistory::clear() {
    for (auto& slot : m_slots) {
        slot.reset();
    }
    m_cursor = 0;
}

std::optional<std::string_view> EditHistory::previous() {
    const std::size_t size = m_slots.size();
    for (std::size_t step = 1; step <= size; ++step) {
        const std::size_t at = (m_cursor + size - step) % size;
        if (const auto& slot = m_slots[at]; slot.has_value()) {
            m_cursor = at;
            return std::string_view(*slot);
        }
    }
    return std::nullopt;
}

std::optional<std::string_view> EditHistory::next() {
    const std::size_t size = m_slots.size();
    for (std::size_t step = 1; step <= size; ++step) {
        const std::size_t at = (m_cursor + step) % size;
        if (const auto& slot = m_slots[at]; slot.has_value()) {
            m_cursor = at;
            return std::string_view(*slot);
        }
    }
    return std::nullopt;
}

} // namespace ow::ui
