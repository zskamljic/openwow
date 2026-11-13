#pragma once

// ASCII case folding and case-insensitive comparison.
//
// Everything here is deliberately ASCII-only and locale-independent: the paths, map
// directories and account names we fold are all ASCII, and `std::tolower` depends on the
// global C locale, which would make archive lookup and account matching depend on a
// locale nobody set. Non-ASCII bytes pass through unchanged.
//
// This header used to be six copies of `lower()` and two of `upper()` (see the
// case-helper lint rule). If you are about to write another one, use these.

#include <charconv>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace ow::core {

// ASCII 'A'..'Z' -> 'a'..'z', everything else untouched. Safe for signed char: unlike
// std::tolower it never reads a negative value as an index into the ctype table.
[[nodiscard]] constexpr char toLowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] constexpr char toUpperAscii(char c) noexcept {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

[[nodiscard]] constexpr std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = toLowerAscii(c);
    }
    return out;
}

[[nodiscard]] constexpr std::string toUpperAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = toUpperAscii(c);
    }
    return out;
}

// ASCII case-insensitive equality. Not std::ranges::equal with a tolower predicate:
// that one passes a plain char to std::tolower, which is undefined for c >= 0x80.
[[nodiscard]] constexpr bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (toLowerAscii(a[i]) != toLowerAscii(b[i])) {
            return false;
        }
    }
    return true;
}

// ASCII case-insensitive suffix test (file extensions: ".wmo" vs ".WMO" both occur in the DBCs).
[[nodiscard]] constexpr bool iendsWith(std::string_view s, std::string_view suffix) noexcept {
    return s.size() >= suffix.size() && iequals(s.substr(s.size() - suffix.size()), suffix);
}

// Three-way, for case-insensitive map keys and sorted containers.
// `s` without leading and trailing spaces and tabs.
[[nodiscard]] constexpr std::string_view trim(std::string_view s) noexcept {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

// `s` as a number when all of it is one (decimal, no sign for unsigned types, no spaces); nullopt otherwise.
template <class T> [[nodiscard]] std::optional<T> parseNumber(std::string_view s) noexcept {
    T value{};
    const auto* const last = std::to_address(s.end());
    const auto [end, ec] = std::from_chars(std::to_address(s.begin()), last, value);
    if (s.empty() || ec != std::errc{} || end != last) {
        return std::nullopt;
    }
    return value;
}

// Takes the next line off the front of `text`: up to its '\n' (or the end), without a trailing '\r', so LF and CRLF
// files read alike. Walk a text with `while (!text.empty()) { const auto line = nextLine(text); ... }`: a final
// newline gives no empty line after it.
[[nodiscard]] constexpr std::string_view nextLine(std::string_view& text) noexcept {
    const auto eol = text.find('\n');
    auto line = text.substr(0, eol);
    text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }
    return line;
}

// Whether `s` starts with `prefix`, ignoring ASCII case.
[[nodiscard]] constexpr bool istartsWith(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

// Whether `s` contains `part`, ignoring ASCII case (the client's SStrStrI, 0x0076F7E0).
[[nodiscard]] constexpr bool icontains(std::string_view s, std::string_view part) noexcept {
    if (part.size() > s.size()) {
        return false;
    }
    for (std::size_t i = 0; i + part.size() <= s.size(); ++i) {
        if (iequals(s.substr(i, part.size()), part)) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] constexpr std::strong_ordering icompare(std::string_view a, std::string_view b) noexcept {
    const auto n = (a.size() < b.size()) ? a.size() : b.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto ca = toLowerAscii(a[i]);
        const auto cb = toLowerAscii(b[i]);
        if (ca != cb) {
            return ca <=> cb;
        }
    }
    return a.size() <=> b.size();
}

// Folds a path into the key form used by the VFS index and the world's model caches:
// lower-cased, with '/' normalised to '\\' because that is how MPQ paths are written.
// Use with CaseInsensitiveHash/CaseInsensitiveEqual below, or toLowerAscii() alone when the
// map already stores folded keys.
[[nodiscard]] inline std::string foldPath(std::string_view path) {
    std::string out(path);
    for (char& c : out) {
        c = (c == '/') ? '\\' : toLowerAscii(c);
    }
    return out;
}

// For std::unordered_map<std::string, T, CaseInsensitiveHash, CaseInsensitiveEqual>. FNV-1a over the
// lower-cased bytes, so a lookup does not build a lower-cased copy first.
struct CaseInsensitiveHash {
    // NOLINTNEXTLINE(readability-identifier-naming) std::unordered_map requires this customization point name.
    using is_transparent = void;
    [[nodiscard]] std::size_t operator()(std::string_view s) const noexcept {
        std::uint64_t h = 0xcbf29ce484222325ull;
        for (const char c : s) {
            h = (h ^ static_cast<unsigned char>(toLowerAscii(c))) * 0x100000001b3ull;
        }
        return static_cast<std::size_t>(h);
    }
};

struct CaseInsensitiveEqual {
    // NOLINTNEXTLINE(readability-identifier-naming) std::unordered_map requires this customization point name.
    using is_transparent = void;
    [[nodiscard]] bool operator()(std::string_view a, std::string_view b) const noexcept { return iequals(a, b); }
};

// For std::map<std::string, T, CaseInsensitiveLess>: icompare's order, transparent like std::less<>.
struct CaseInsensitiveLess {
    // NOLINTNEXTLINE(readability-identifier-naming) std::map requires this customization point name.
    using is_transparent = void;
    [[nodiscard]] bool operator()(std::string_view a, std::string_view b) const noexcept {
        return std::is_lt(icompare(a, b));
    }
};

} // namespace ow::core
