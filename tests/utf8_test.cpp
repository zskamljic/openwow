// core::decodeUtf8: the walk the 2D text, the text fields and font widths share.

#include "ow/core/utf8.hpp"

#include <doctest/doctest.h>

#include <string_view>
#include <vector>

using namespace ow::core;

namespace {

std::vector<char32_t> decodeAll(std::string_view text) {
    std::vector<char32_t> out;
    for (std::size_t at = 0; at < text.size();) {
        const auto c = decodeUtf8(text, at);
        REQUIRE(c.length > 0);
        out.push_back(c.value);
        at += c.length;
    }
    return out;
}

} // namespace

TEST_CASE("utf8: one to four byte code points") {
    CHECK(decodeAll("a") == std::vector<char32_t>{U'a'});
    CHECK(decodeAll("\xC3\xA9") == std::vector<char32_t>{U'é'});            // é
    CHECK(decodeAll("\xE2\x80\xA6") == std::vector<char32_t>{U'…'});        // …
    CHECK(decodeAll("\xF0\x9F\x99\x82") == std::vector<char32_t>{0x1F642}); // 🙂
    CHECK(decodeAll("h\xC3\xA9llo") == std::vector<char32_t>{U'h', U'é', U'l', U'l', U'o'});
    CHECK(utf8Length("\xC3\xA9x", 0) == 2);
}

TEST_CASE("utf8: malformed sequences are one U+FFFD each and the walk stays in step") {
    constexpr char32_t kBad = kReplacementCharacter;
    CHECK(decodeAll("\xC3") == std::vector<char32_t>{kBad});                   // truncated
    CHECK(decodeAll("\xA9x") == std::vector<char32_t>{kBad, U'x'});            // stray continuation
    CHECK(decodeAll("a\x80\x80z") == std::vector<char32_t>{U'a', kBad, U'z'}); // strays after ASCII: one
    CHECK(decodeAll("\xC0\xAF") == std::vector<char32_t>{kBad});               // overlong '/'
    CHECK(decodeAll("\xED\xA0\x80") == std::vector<char32_t>{kBad});           // a surrogate
    CHECK(decodeAll("\xF4\x90\x80\x80") == std::vector<char32_t>{kBad});       // past U+10FFFF
    CHECK(decodeAll("\xE2\x80") == std::vector<char32_t>{kBad});               // two of three bytes
}
