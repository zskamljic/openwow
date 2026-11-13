#include "ow/app/macro.hpp"

#include "ow/core/strings.hpp"
#include "ow/net/chat.hpp"

#include <charconv>
#include <initializer_list>
#include <system_error>

namespace ow::app {
namespace {

// "Rank 3" -> 3; 0 for a spell without a rank.
int rankNumber(std::string_view rank) {
    const auto digits = rank.find_first_of("0123456789");
    if (digits == std::string_view::npos) {
        return 0;
    }
    int n = 0;
    const auto number = rank.substr(digits);
    if (std::from_chars(std::to_address(number.begin()), std::to_address(number.end()), n).ec != std::errc{}) {
        return 0;
    }
    return n;
}

} // namespace

MacroLine parseMacroLine(std::string_view line) {
    line = core::trim(line);
    MacroLine out;
    if (line.empty() || line.front() == '#') {
        return out; // Skip
    }
    const auto slash = net::splitSlash(line);
    const auto word = slash.word;
    const auto rest = core::trim(slash.rest);
    const auto is = [&](std::initializer_list<std::string_view> names) { return slash.is(names); };
    const auto with = [&](MacroLine::Kind kind) {
        // A conditional ("[target=focus]", "[combat]") decides whether and on what the command runs: not read yet.
        out.kind = rest.starts_with('[') ? MacroLine::Kind::Unsupported : kind;
        out.arg = std::string(rest);
        return out;
    };
    if (is({"/cast", "/use", "/spell"})) {
        return with(MacroLine::Kind::Cast);
    }
    if (is({"/target", "/tar"})) {
        return with(MacroLine::Kind::Target);
    }
    if (is({"/cleartarget", "/clear"})) {
        return with(MacroLine::Kind::ClearTarget);
    }
    if (is({"/startattack"})) {
        return with(MacroLine::Kind::StartAttack);
    }
    if (is({"/stopattack"})) {
        return with(MacroLine::Kind::StopAttack);
    }
    out.arg = std::string(line);
    out.kind = word.empty() || net::isChatCommand(word) ? MacroLine::Kind::Chat : MacroLine::Kind::Unsupported;
    return out;
}

void forEachMacroLine(std::string_view body, const std::function<void(std::string_view text, const MacroLine&)>& run) {
    while (!body.empty()) {
        const auto text = core::nextLine(body);
        run(text, parseMacroLine(text));
    }
}

std::optional<std::uint32_t> spellByName(std::string_view text, std::span<const std::uint32_t> known,
                                         const Spellbook& book) {
    text = core::trim(text);
    std::string_view name = text;
    std::optional<int> wantedRank;
    if (const auto open = text.find('('); open != std::string_view::npos && text.ends_with(')')) {
        name = core::trim(text.substr(0, open));
        wantedRank = rankNumber(text.substr(open + 1, text.size() - open - 2));
    }
    std::optional<std::uint32_t> best;
    int bestRank = -1;
    for (const auto id : known) {
        const auto* info = book.find(id);
        if ((info == nullptr) || info->passive || !core::iequals(info->name, name)) {
            continue;
        }
        const int rank = rankNumber(info->rank);
        if (wantedRank) {
            if (rank == *wantedRank) {
                return id;
            }
        } else if (rank > bestRank) {
            best = id;
            bestRank = rank;
        }
    }
    return best;
}

} // namespace ow::app
