#include "test_env.hpp"

#include "ow/core/strings.hpp"

#include <doctest/doctest.h>

#include <compare>
#include <string>
#include <string_view>
#include <unordered_map>

using namespace ow;

TEST_CASE("strings: ASCII case folding") {
    CHECK(core::toLowerAscii('A') == 'a');
    CHECK(core::toLowerAscii('z') == 'z');
    CHECK(core::toUpperAscii('a') == 'A');
    CHECK(core::toUpperAscii('Z') == 'Z');

    // Digits and punctuation are untouched, in both directions.
    for (char c : {'0', '9', '-', '_', '.', '/', '\\', ' '}) {
        CHECK(core::toLowerAscii(c) == c);
        CHECK(core::toUpperAscii(c) == c);
    }

    CHECK(core::toLowerAscii("OPENWOW") == "openwow");
    CHECK(core::toUpperAscii("openwow") == "OPENWOW");

    // Round trip for ASCII letters only.
    const std::string mixed = "Patch-4.MPQ";
    CHECK(core::toUpperAscii(core::toLowerAscii(mixed)) == core::toUpperAscii(mixed));
}

TEST_CASE("strings: bytes >= 0x80 pass through, and are not read as ctype indices") {
    // The old copies called std::tolower(char) directly. For a negative char that indexes
    // the ctype table out of bounds: undefined behaviour, and a real crash on some libc.
    const std::string utf8 = "A\xC3\x84\xFFz"; // 'A', U+00C4 as two bytes, 0xFF, 'z'
    const auto lowered = core::toLowerAscii(utf8);
    CHECK(lowered.size() == utf8.size());
    CHECK(lowered[0] == 'a');
    CHECK(static_cast<unsigned char>(lowered[1]) == 0xC3);
    CHECK(static_cast<unsigned char>(lowered[2]) == 0x84);
    CHECK(static_cast<unsigned char>(lowered[3]) == 0xFF);
    CHECK(lowered[4] == 'z');

    CHECK(core::toLowerAscii('\xC3') == '\xC3');
    CHECK(core::toUpperAscii('\xFF') == '\xFF');
}

TEST_CASE("strings: iendsWith") {
    CHECK(core::iendsWith("World\\Ship\\Transport.WMO", ".wmo"));
    CHECK(core::iendsWith("chest.mdx", ".MDX"));
    CHECK_FALSE(core::iendsWith("chest.mdx", ".wmo"));
    CHECK_FALSE(core::iendsWith("wmo", ".wmo")); // shorter than the suffix
    CHECK(core::iendsWith("anything", ""));
}

TEST_CASE("strings: icontains") {
    CHECK(ow::core::icontains("<html><body>", "<HTML>"));
    CHECK(ow::core::icontains("text then <Html>", "<HTML>"));
    CHECK(ow::core::icontains("abc", ""));
    CHECK_FALSE(ow::core::icontains("<HTM", "<HTML>"));
    CHECK_FALSE(ow::core::icontains("plain text", "<HTML>"));
}

TEST_CASE("strings: iequals and icompare") {
    CHECK(core::iequals("OPENWOW", "openwow"));
    CHECK(core::iequals("", ""));
    CHECK_FALSE(core::iequals("openwow", "openwo"));
    CHECK_FALSE(core::iequals("openwow", "openwos"));
    // Different length, same prefix: must not read past the shorter one.
    CHECK_FALSE(core::iequals("ab", "abc"));
    CHECK_FALSE(core::iequals("abc", "ab"));

    // std::strong_ordering has no operator<, and doctest cannot bind its result, so
    // compare the enum explicitly. Sign() would be friendlier but is not constexpr-safe
    // to print here.
    CHECK(core::icompare("abc", "abd") == std::strong_ordering::less);
    CHECK(core::icompare("ABD", "abc") == std::strong_ordering::greater);
    CHECK(core::icompare("ABC", "abc") == std::strong_ordering::equal);
    CHECK(core::icompare("ab", "abc") == std::strong_ordering::less);
}

TEST_CASE("strings: foldPath normalises separators and case") {
    CHECK(core::foldPath("World/Maps/Azeroth/Azeroth.adt") == "world\\maps\\azeroth\\azeroth.adt");
    CHECK(core::foldPath("WORLD\\Maps\\Azeroth") == "world\\maps\\azeroth");
    CHECK(core::foldPath("") == "");
}

TEST_CASE("strings: case-insensitive map keys") {
    std::unordered_map<std::string, int, core::CaseInsensitiveHash, core::CaseInsensitiveEqual> m;
    m["Azeroth.adt"] = 0;
    CHECK(m.contains("azeroth.adt"));
    CHECK(m.contains("AZEROTH.ADT"));
    CHECK(!m.contains("kalimdor.adt"));

    m["azeroth.adt"] = 1; // must overwrite, not insert a second entry
    CHECK(m.size() == 1);
    CHECK(m["AZEROTH.ADT"] == 1);
}

TEST_CASE("strings: nextLine walks LF and CRLF text alike, with no empty line after a final newline") {
    std::string_view text = "SET a \"1\"\r\n\nlast";
    CHECK(ow::core::nextLine(text) == "SET a \"1\"");
    CHECK(ow::core::nextLine(text).empty()); // a blank line in the middle is one
    CHECK(ow::core::nextLine(text) == "last");
    CHECK(text.empty());

    std::string_view endsInNewline = "one\n";
    CHECK(ow::core::nextLine(endsInNewline) == "one");
    CHECK(endsInNewline.empty());
}

TEST_CASE("strings: parseNumber takes a whole number and nothing else") {
    CHECK(ow::core::parseNumber<std::uint32_t>("530") == 530u);
    CHECK(ow::core::parseNumber<std::uint32_t>("0") == 0u);
    CHECK_FALSE(ow::core::parseNumber<std::uint32_t>("").has_value());
    CHECK_FALSE(ow::core::parseNumber<std::uint32_t>("12a").has_value());
    CHECK_FALSE(ow::core::parseNumber<std::uint32_t>(" 1").has_value());
    CHECK_FALSE(ow::core::parseNumber<std::uint32_t>("-1").has_value());
    CHECK_FALSE(ow::core::parseNumber<std::uint32_t>("99999999999").has_value()); // too big for 32 bits
    CHECK(ow::core::parseNumber<int>("-7") == -7);
}
