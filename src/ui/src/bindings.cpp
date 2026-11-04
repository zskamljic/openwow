/// @file bindings.cpp
/// ui::Bindings (bindings.hpp).

#include "ow/ui/bindings.hpp"

#include "ow/ui/xml.hpp"

#include <algorithm>

namespace ow::ui {

bool Bindings::loadXml(std::string_view text) {
    const auto root = parseXml(text);
    if (!root) {
        return false;
    }
    for (const XmlNode& node : root->children) {
        const std::string* name = node.attribute("name");
        if (!node.is("Binding") || name == nullptr) {
            continue;
        }
        m_commands.insert_or_assign(
            *name, Command{.name = *name, .script = node.text, .runOnUp = xmlTrue(node.attribute("runOnUp"))});
    }
    return true;
}

void Bindings::loadWtf(std::string_view text) {
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        // "bind KEY COMMAND", the words split at spaces, tabs and the line's \r.
        std::vector<std::string_view> words;
        while (!line.empty()) {
            const auto start = line.find_first_not_of(" \t\r");
            if (start == std::string_view::npos) {
                break;
            }
            line.remove_prefix(start);
            const auto stop = line.find_first_of(" \t\r");
            words.push_back(line.substr(0, stop));
            line = stop == std::string_view::npos ? std::string_view() : line.substr(stop);
        }
        if (words.size() != 3 || words[0] != "bind") {
            continue;
        }
        const std::string key(words[1]);
        std::erase_if(m_keys, [&](const auto& k) { return k.first == key; });
        if (words[2] != "NONE") {
            m_keys.emplace_back(key, std::string(words[2]));
        }
    }
}

const Bindings::Command* Bindings::commandFor(std::string_view key) const {
    const auto it = std::ranges::find(m_keys, key, &std::pair<std::string, std::string>::first);
    if (it == m_keys.end()) {
        return nullptr;
    }
    const auto command = m_commands.find(it->second);
    return command != m_commands.end() ? &command->second : nullptr;
}

std::vector<std::string> Bindings::keysFor(std::string_view command) const {
    std::vector<std::string> keys;
    for (const auto& [key, name] : m_keys) {
        if (name == command) {
            keys.push_back(key);
        }
    }
    return keys;
}

} // namespace ow::ui
