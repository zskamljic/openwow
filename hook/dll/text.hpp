#pragma once

// Hook-side string helpers. The hook cannot link ow::core (it is 32-bit mingw against the client's
// own CRT, see docs/re/hook.md), so the helpers that tools/lint.py's case-helper rule keeps out of
// src/ live here - their one home in hook/.

#include <algorithm>
#include <cctype>
#include <ranges>
#include <string>
#include <string_view>

namespace owhook {

inline std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace owhook
