/// @file quest_text.cpp
/// orig: QuestTextParser 0x00579590 and its codes 0x00578F20 (docs/re/gossip.md "Text codes").

#include "ow/ui/quest_text.hpp"

#include "ow/core/strings.hpp"

#include <algorithm>
#include <cctype>

namespace ow::ui {

namespace {

constexpr std::size_t kBuffer = 3000; // the caller's buffer in 0x0058AC30

/// Appends text[from, to) without its trailing spaces (the client zeroes them after the copy).
void appendTrimmed(std::string& out, std::string_view text, std::size_t from, std::size_t to) {
    while (to > from && text[to - 1] == ' ') {
        --to;
    }
    out.append(text.substr(from, to - from));
}

/// `$G`/`$T` after the letter (orig: 0x00576CD0): spaces, then "male:female;" (or "a:b...;"). `at` is the
/// cursor; returns false when there is no ':' or ';' (nothing appended, the cursor stays).
bool appendSexed(std::string& out, std::string_view text, std::size_t& at, int sex) {
    while (at < text.size() && text[at] == ' ') {
        ++at;
    }
    const std::size_t colon = text.find(':', at);
    if (colon == std::string_view::npos) {
        return false;
    }
    const std::size_t end = text.find(';', colon);
    if (end == std::string_view::npos) {
        return false;
    }
    // A second ':' counts only before the ';' (and not right in front of it).
    std::size_t second = text.find(':', colon + 1);
    if (second != std::string_view::npos && second + 1 >= end) {
        second = std::string_view::npos;
    }
    if (sex != 0) {
        std::size_t from = colon + 1;
        while (from < text.size() && text[from] == ' ') {
            ++from;
        }
        appendTrimmed(out, text, from, second != std::string_view::npos ? second : end);
    } else {
        appendTrimmed(out, text, at, colon);
    }
    at = end;
    return true;
}

} // namespace

std::string expandQuestText(std::string_view text, const QuestTextSubject& who) {
    std::string out;
    std::size_t at = 0;
    for (std::size_t dollar = text.find('$'); dollar != std::string_view::npos; dollar = text.find('$', at)) {
        out.append(text.substr(at, dollar - at));
        at = dollar + 1;
        while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])) != 0) {
            ++at; // the number of $D, $E, $K, $W
        }
        if (at >= text.size()) {
            out += '$'; // no letter: the client's "unknown code"
            break;
        }
        const char code = text[at];
        bool advance = true;
        switch (code) {
        case 'N':
        case 'n': out += who.name; break;
        case 'C': out += who.className; break;
        case 'c': out += core::toLowerAscii(who.className); break;
        case 'R': out += who.raceName; break;
        case 'r': out += core::toLowerAscii(who.raceName); break;
        case 'B':
        case 'b': out += '\n'; break;
        case 'G':
        case 'g':
        case 'T':
        case 't':
            ++at;
            if (!appendSexed(out, text, at, who.sex)) {
                advance = code == 'G' || code == 'g'; // $G steps one more character either way; $T does not
            }
            break;
        default:
            out += '$';
            advance = false;
            break;
        }
        if (advance && at < text.size()) {
            ++at;
        }
    }
    if (at < text.size()) {
        out.append(text.substr(at));
    }
    if (out.size() >= kBuffer) {
        out.resize(kBuffer - 1);
    }
    return out;
}

int compareText(std::string_view a, std::string_view b) {
    int caseDiff = 0;
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const int la = std::tolower(static_cast<unsigned char>(a[i]));
        const int lb = std::tolower(static_cast<unsigned char>(b[i]));
        if (la != lb) {
            return la - lb;
        }
        if (caseDiff == 0) {
            caseDiff = static_cast<unsigned char>(a[i]) - static_cast<unsigned char>(b[i]);
        }
    }
    if (a.size() != b.size()) {
        return a.size() < b.size() ? -1 : 1;
    }
    return caseDiff;
}

} // namespace ow::ui
