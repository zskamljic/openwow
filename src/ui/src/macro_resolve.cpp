#include "ow/ui/macro_resolve.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace ow::ui::macro {

namespace {

bool isDigit(char c) { return c >= '0' && c <= '9'; }

/// `text` without its leading and trailing spaces (only ' ', as the client's range helpers trim).
std::string_view trim(std::string_view text) {
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    return text;
}

/// orig: 0x005EEA40 with a separator: the range from `text`'s first non-space up to `sep` (or the end), trimmed;
/// `rest` is what starts at the separator (empty without one).
std::string_view upTo(std::string_view text, char sep, std::string_view* rest = nullptr) {
    std::size_t start = 0;
    while (start < text.size() && text[start] == ' ') {
        ++start;
    }
    std::size_t end = text.find(sep, start);
    if (end == std::string_view::npos) {
        end = text.size();
    }
    if (rest != nullptr) {
        *rest = text.substr(end);
    }
    return trim(text.substr(start, end - start));
}

/// orig: 0x005EEB00: the leading digits' number (none: 0). Accumulates in 32-bit arithmetic as the client
/// does (a wrap on overflow), so an over-long number is not signed overflow (T-0441).
int number(std::string_view text) {
    std::uint32_t n = 0;
    for (const char c : text) {
        if (!isDigit(c)) {
            break;
        }
        n = (n * 10u) + static_cast<std::uint32_t>(c - '0');
    }
    return static_cast<int>(n);
}

/// The client reads the first character even of an empty range (the byte after it in the body: a space, a newline
/// or the terminator, none of them a digit).
bool startsWithDigit(std::string_view text) { return !text.empty() && isDigit(text.front()); }

/// The inventory slot branch of 0x005650C0: "<slot>" (the player's slots 1..23: equipment and the bags), "0 <slot>"
/// (the backpack, inventory slots 23..38; slot 0 gives 22) or "<bag> <slot>" for bags 1..4.
Target slotTarget(std::string_view text, const Lookups& lookups) {
    constexpr int kLastPlayerSlot = 22; // 0x16: the equipment and the bag slots
    constexpr int kPackFirst = 23;      // the backpack's first inventory slot
    constexpr int kLastPackSlot = 38;   // 0x26
    constexpr int kBags = 4;
    std::string_view after;
    const std::string_view first = upTo(text, ' ', &after);
    const std::string_view second = trim(after);
    std::optional<std::uint32_t> entry;
    if (second.empty()) {
        const int slot = number(first) - 1;
        if (slot >= 0 && slot <= kLastPlayerSlot) {
            entry = lookups.entryAt(0, slot);
        }
    } else {
        const int bag = number(first) - 1;
        const int slot = number(second) - 1;
        if (bag == -1) {
            const int inventorySlot = slot + kPackFirst;
            if (inventorySlot >= 0 && inventorySlot <= kLastPackSlot) {
                entry = lookups.entryAt(0, inventorySlot);
            }
        } else if (bag >= 0 && bag < kBags && slot >= 0) {
            entry = lookups.entryAt(bag + 1, slot);
        }
    }
    if (entry && *entry != 0) {
        return {.item = *entry, .spell = 0};
    }
    return {.item = 0, .spell = kNoSpell};
}

/// /equipslot's slot number and the spaces after it (orig: 0x00565C40 and 0x005650C0 both pass over them).
std::string_view afterSlotNumber(std::string_view text) {
    std::size_t at = 0;
    while (at < text.size() && isDigit(text[at])) {
        ++at;
    }
    while (at < text.size() && text[at] == ' ') {
        ++at;
    }
    return text.substr(at);
}

/// A line's command word: "#show..." (setting showTooltip for "#showtooltip"; strncmp, so the case counts) or one
/// of the table's slash commands.
std::optional<Command> lineCommand(std::string_view word, const CommandOf& commandOf, Parsed& parsed) {
    constexpr std::size_t kShow = 5;     // "#show"
    constexpr std::size_t kTooltip = 12; // "#showtooltip"
    if (word.starts_with('/')) {
        return commandOf(word);
    }
    if (!word.starts_with("#show")) {
        return std::nullopt;
    }
    if (word.size() >= kTooltip && word.substr(kShow, kTooltip - kShow) == "tooltip") {
        parsed.showTooltip = true;
    }
    return Command::Show;
}

/// Whether a kept line depends on the moment: conditions, a cast sequence, or an inventory slot number.
bool dependsOnMoment(Command command, std::string_view text) {
    if (command == Command::Sequence || text.starts_with('[')) {
        return true;
    }
    return startsWithDigit(command == Command::EquipSlot ? afterSlotNumber(text) : text);
}

/// The name or slot a line's value gives once its command has had its say (0x005650C0's switch); `sequence` keeps
/// QueryCastSequence's answer, which the result then points into.
std::string_view commandValue(Command command, std::string_view text, const Lookups& lookups, std::string& sequence) {
    switch (command) {
    case Command::Random: return upTo(text, ',');
    case Command::Sequence:
        if (auto step = lookups.castSequence(text)) {
            sequence = std::move(*step);
            return trim(sequence);
        }
        return text;
    case Command::EquipSlot: return afterSlotNumber(text);
    default: return text;
    }
}

} // namespace

// orig: 0x00565C40 (docs/re/action-bar.md "A macro's spell and item").
Parsed parse(std::string_view body, const CommandOf& commandOf) {
    Parsed parsed;
    std::string_view rest = body;
    while (!rest.empty()) {
        std::string_view next;
        const std::string_view line = upTo(rest, '\n', &next);
        rest = next.empty() ? next : next.substr(1);
        std::string_view args;
        const std::optional<Command> command = lineCommand(upTo(line, ' ', &args), commandOf, parsed);
        const std::string_view text = trim(args);
        if (!command || text.empty()) {
            continue;
        }
        if (text == "none") { // compared with the case (0x005EEB30)
            break;
        }
        parsed.dynamic = parsed.dynamic || dependsOnMoment(*command, text);
        parsed.lines.push_back({.command = *command, .text = text});
        if (*command == Command::Show || !parsed.dynamic) {
            break;
        }
    }
    return parsed;
}

// orig: 0x005F0DF0. `start` is where the option's value begins: the option's start, or just after its last ']'.
Pick selectOption(std::string_view text, const ConditionTest& test) {
    std::size_t start = 0;
    bool groups = false; // the option has a "[...]" group
    bool passed = false; // one of its groups passed (the rest are not tested)
    std::size_t at = 0;
    while (true) {
        if (at >= text.size() || text[at] == ';') {
            if (!groups || passed) {
                return {.value = trim(text.substr(start, at - start))};
            }
            if (at >= text.size()) {
                return {};
            }
            start = at + 1;
            groups = false;
            at = start;
            continue;
        }
        if (text[at] != '[') {
            ++at;
            continue;
        }
        std::size_t open = at + 1;
        while (open < text.size() && text[open] == ' ') {
            ++open;
        }
        std::size_t close = open;
        while (close < text.size() && text[close] != ']') {
            ++close;
        }
        if (!passed) {
            switch (test(trim(text.substr(open, close - open)))) {
            case Test::True: passed = true; break;
            case Test::False: break;
            case Test::Unknown: return {.unknown = true, .value = std::nullopt};
            }
        }
        start = std::min(close + 1, text.size()); // past the end without a ']': an empty value
        groups = true;
        at = start;
    }
}

// orig: 0x005650C0.
Target resolve(const Parsed& parsed, const Lookups& lookups) {
    constexpr std::size_t kNameMax = 0x3FF; // the 0x400 buffer's characters
    for (const Line& line : parsed.lines) {
        std::string_view text = line.text;
        if (text.starts_with('[')) {
            const Pick pick = selectOption(text, lookups.test);
            if (pick.unknown) {
                return {};
            }
            if (!pick.value || pick.value->empty()) {
                continue;
            }
            text = *pick.value;
        }
        std::string sequence;
        text = commandValue(line.command, text, lookups, sequence);
        if (startsWithDigit(text)) {
            return slotTarget(text, lookups);
        }
        const std::string_view name = text.substr(0, kNameMax);
        const std::uint32_t item = lookups.itemByName(name);
        std::uint32_t spell = 0;
        if (item == 0 && line.command != Command::Equip && line.command != Command::EquipSlot) {
            spell = lookups.spellByName(name);
        }
        if (item != 0 || spell != 0) {
            return {.item = item, .spell = spell};
        }
        return {.item = 0, .spell = kNoSpell};
    }
    return {};
}

} // namespace ow::ui::macro
