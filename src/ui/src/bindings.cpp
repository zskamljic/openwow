/// @file bindings.cpp
/// ui::Bindings (bindings.hpp).

#include "ow/ui/bindings.hpp"

#include "ow/core/strings.hpp"
#include "ow/ui/xml.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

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

// orig: 0x005622E0 (CGBindings' key lookup for 0x00563150, which runs a pressed key): the key's modifiers are the
// "X-" prefixes in front of it, up to three; it tries the name with each subset of them, in the order of its table
// (a bit per prefix, left to right, kept), until one is bound to a command (0x00562140).
std::optional<std::string> Bindings::resolve(std::string_view key) const {
    std::vector<std::string_view> modifiers;
    std::string_view rest = key;
    for (auto dash = rest.find('-'); dash != std::string_view::npos && dash != 0 && modifiers.size() < 3;
         dash = rest.find('-')) {
        modifiers.push_back(rest.substr(0, dash + 1));
        rest.remove_prefix(dash + 1);
    }
    static constexpr auto kSubsets = std::to_array<std::array<std::uint8_t, 8>>({
        {0},
        {1, 0},
        {3, 2, 1, 0},
        {7, 6, 5, 3, 4, 2, 1, 0},
    });
    static constexpr auto kCounts = std::to_array<std::size_t>({1, 2, 4, 8});
    for (std::size_t i = 0; i < kCounts.at(modifiers.size()); ++i) {
        const std::uint8_t keep = kSubsets.at(modifiers.size()).at(i);
        std::string name;
        for (std::size_t m = 0; m < modifiers.size(); ++m) {
            if ((keep & (1U << m)) != 0) {
                name += modifiers[m];
            }
        }
        name += rest;
        if (commandFor(name) != nullptr) {
            return name;
        }
    }
    return std::nullopt;
}

std::vector<std::string> Bindings::keysFor(std::string_view command) const {
    std::vector<std::string> keys;
    for (const auto& [key, name] : m_keys) {
        if (core::iequals(name, command)) { // orig: 0x0055E750 compares the names with 0x0076E780, ignoring case
            keys.push_back(key);
        }
    }
    return keys;
}

} // namespace ow::ui
