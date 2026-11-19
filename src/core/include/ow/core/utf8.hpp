#pragma once

// UTF-8 code points over std::string_view: the text the server sends (names, chat) and what the
// player types. A code point is its lead byte and the continuation bytes after it; a malformed
// one decodes to U+FFFD and consumes the lead and every continuation after it, so a stray byte
// costs one replacement character and never desynchronises the walk.

#include <cstddef>
#include <string_view>

namespace ow::core {

inline constexpr char32_t kReplacementCharacter = 0xFFFD;

[[nodiscard]] constexpr bool isUtf8Continuation(char c) noexcept {
    return (static_cast<unsigned char>(c) & 0xC0) == 0x80;
}

// The bytes of the code point that starts at `text[at]`: its lead byte and the continuation bytes
// after it. `at` must be inside `text`.
[[nodiscard]] constexpr std::size_t utf8Length(std::string_view text, std::size_t at) noexcept {
    std::size_t end = at + 1;
    while (end < text.size() && isUtf8Continuation(text[end])) {
        ++end;
    }
    return end - at;
}

// Move `at` back to the start of its code point if it landed inside one (a continuation byte).
// `at` at or past the end stays at the end. Cursor unit not checked against the client (T-0294).
[[nodiscard]] constexpr std::size_t utf8Floor(std::string_view text, std::size_t at) noexcept {
    at = std::min(at, text.size());
    while (at > 0 && at < text.size() && isUtf8Continuation(text[at])) {
        --at;
    }
    return at;
}

struct CodePoint {
    char32_t value = 0;
    std::size_t length = 0; // bytes consumed: utf8Length, or 1 for an ASCII byte
};

// The code point at `text[at]` (`at` inside `text`). Overlong forms, surrogates, values past
// U+10FFFF and a lead byte with the wrong number of continuations are U+FFFD.
[[nodiscard]] constexpr CodePoint decodeUtf8(std::string_view text, std::size_t at) noexcept {
    const std::size_t length = utf8Length(text, at);
    const auto lead = static_cast<unsigned char>(text[at]);
    std::size_t expected = 0;
    char32_t value = 0;
    if (lead < 0x80) {
        return {.value = lead, .length = 1}; // stray continuations after it are a U+FFFD of their own
    }
    if (lead >= 0xC2 && lead <= 0xDF) {
        expected = 2;
        value = lead & 0x1F;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        expected = 3;
        value = lead & 0x0F;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        expected = 4;
        value = lead & 0x07;
    }
    if (expected == 0 || length != expected) {
        return {.value = kReplacementCharacter, .length = length};
    }
    for (std::size_t i = 1; i < length; ++i) {
        value = value << 6 | (static_cast<unsigned char>(text[at + i]) & 0x3F);
    }
    char32_t minimum = 0x80;
    if (expected == 3) {
        minimum = 0x800;
    } else if (expected == 4) {
        minimum = 0x10000;
    }
    if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        return {.value = kReplacementCharacter, .length = length};
    }
    return {.value = value, .length = length};
}

} // namespace ow::core
