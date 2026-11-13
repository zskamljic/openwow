#include "ow/client/macros.hpp"

#include "ow/core/strings.hpp"

#include <charconv>
#include <iterator>
#include <optional>

namespace ow::client {
namespace {

// `MACRO <id> "<name>" <icon>`: nullopt when the line is not one.
std::optional<Macro> header(std::string_view line) {
    constexpr std::string_view kTag = "MACRO ";
    if (!line.starts_with(kTag)) {
        return std::nullopt;
    }
    line.remove_prefix(kTag.size());
    Macro m;
    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage) from_chars receives the explicit end iterator.
    const auto [end, ec] = std::from_chars(line.data(), std::to_address(line.end()), m.id);
    if (ec != std::errc{}) {
        return std::nullopt;
    }
    line.remove_prefix(static_cast<std::size_t>(std::distance(line.begin(), end)));
    const auto open = line.find('"');
    const auto close = line.find('"', open + 1);
    if (open == std::string_view::npos || close == std::string_view::npos) {
        return std::nullopt;
    }
    m.name = line.substr(open + 1, close - open - 1);
    m.icon = core::trim(line.substr(close + 1));
    return m;
}

} // namespace

std::vector<Macro> parseMacros(std::string_view text) {
    std::vector<Macro> out;
    std::optional<Macro> current;
    bool skipping = false; // inside a malformed macro, up to its END
    while (!text.empty()) {
        const auto line = core::nextLine(text);
        if (line == "END") {
            if (current) {
                out.push_back(std::move(*current));
            }
            current.reset();
            skipping = false;
        } else if (current) {
            if (!current->body.empty()) {
                current->body += '\n';
            }
            current->body += line;
        } else if (!skipping) {
            current = header(line);
            skipping = !current && line.starts_with("MACRO");
        }
    }
    return out;
}

} // namespace ow::client
