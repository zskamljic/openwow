/// @file load_log.cpp

#include "ow/ui/load_log.hpp"

#include <iterator>
#include <utility>

namespace ow::ui {

void LoadLog::add(Level level, std::string text) {
    if (level != Level::Info) {
        ++m_problems;
    }
    m_entries.push_back({.level = level, .text = std::move(text)});
}

void LoadLog::append(LoadLog&& child, std::string header, int debugLevel) {
    if (debugLevel <= 0 && child.m_problems == 0) {
        return;
    }
    m_entries.push_back({.level = Level::Info, .text = std::move(header)});
    auto entries = std::move(child.m_entries);
    m_entries.insert(m_entries.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
    m_problems += child.m_problems;
}

std::string LoadLog::text() const {
    std::string out;
    for (const auto& entry : m_entries) {
        out += entry.text;
        out += '\n';
    }
    return out;
}

} // namespace ow::ui
