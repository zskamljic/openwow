#include "test_env.hpp"

#include "ow_lua.h"
#include "ow_luacpp.h"

#include <doctest/doctest.h>

#include <string>

namespace {

// Reuses the Lua fixture shape from lua_test.cpp; kept local so the two files can diverge.
struct StrFixture {
    lua_State* L = nullptr;

    StrFixture() {
        L = luaL_newstate();
        REQUIRE(L != nullptr);
        luaL_openlibs(L);
        ow_open_str_lib(L);
    }
    ~StrFixture() { lua_close(L); }
    StrFixture(const StrFixture&) = delete;
    StrFixture& operator=(const StrFixture&) = delete;

    // Runs `code` and returns its string result.
    std::string str(const char* code) {
        if (luaL_dostring(L, code) != 0) {
            const char* msg = lua_tostring(L, -1);
            FAIL("lua error in " << std::string(code) << ": " << (msg ? msg : "<unknown>"));
            return {};
        }
        REQUIRE(lua_gettop(L) == 1);
        const char* s = lua_tostring(L, -1);
        std::string out = s ? s : "<not a string>";
        lua_pop(L, 1);
        return out;
    }

    // Runs `code` for effect and returns the error message it produced, or "" on success.
    std::string error(const char* code) {
        if (luaL_dostring(L, code) == 0) {
            lua_pop(L, 1);
            return {};
        }
        const char* msg = lua_tostring(L, -1);
        std::string out = msg ? msg : "<unknown>";
        lua_pop(L, 1);
        return out;
    }
};

} // namespace

TEST_CASE("strsplit: splits on a single delimiter") {
    StrFixture fx;
    CHECK(fx.str("return table.concat(strsplit(',', 'a,b,c'), '|')") == "a|b|c");
    CHECK(fx.str("return #strsplit(',', 'a,b,c')") == "3");
    CHECK(fx.str("return table.concat(strsplit(',', 'a,,b'), '|')") == "a||b");
}

TEST_CASE("strsplit: the delimiter is a SET of characters, not a substring") {
    StrFixture fx;
    // Every '.' and ':' splits, not just the literal pair.
    CHECK(fx.str("return table.concat(strsplit('.:', '1.2:3'), '|')") == "1|2|3");
    CHECK(fx.str("return table.concat(strsplit('ab', '1a2b3'), '|')") == "1|2|3");
    // Every delimiter character splits, so "aab" under the set {a,b} is four empty pieces.
    CHECK(fx.str("return table.concat(strsplit('ab', 'aab'), '|')") == "|||");
    CHECK(fx.str("return #strsplit('ab', 'aab')") == "4");
}

TEST_CASE("strsplit: the delimiter is the FIRST argument") {
    StrFixture fx;
    // strsplit(delim, str). Arguments the other way round do not raise anything - the *second*
    // argument is split using the first as a character set. The set {a, ',', b} applied to ","
    // gives two empty pieces, which is the mistake this documents.
    CHECK(fx.str("return table.concat(strsplit(',', 'a,b'), '|')") == "a|b");
    CHECK(fx.str("return table.concat(strsplit('a,b', ','), '|')") == "|");
}

TEST_CASE("strsplit: handles the ends of the string") {
    StrFixture fx;
    // An empty string has nothing to split, so it yields a single empty piece - not an empty
    // leading piece plus a remainder.
    CHECK(fx.str("return table.concat(strsplit(',', ''), '|')") == "");
    CHECK(fx.str("return #strsplit(',', '')") == "1");
    CHECK(fx.str("return table.concat(strsplit(',', 'abc'), '|')") == "abc");
    CHECK(fx.str("return table.concat(strsplit(',', ',abc'), '|')") == "|abc");
    CHECK(fx.str("return table.concat(strsplit(',', 'abc,'), '|')") == "abc|");
    CHECK(fx.str("return table.concat(strsplit(',', ',abc,'), '|')") == "|abc|");
}

TEST_CASE("strsplit: a delimiter absent from the string gives one whole piece") {
    StrFixture fx;
    CHECK(fx.str("return table.concat(strsplit(',', 'abc'), '|')") == "abc");
    CHECK(fx.str("return #strsplit(',', 'abc')") == "1");
}

TEST_CASE("strsplit: maxsplits caps the number of splits") {
    StrFixture fx;
    // Third argument is the cap; the remainder is kept whole in the last element.
    CHECK(fx.str("return table.concat(strsplit(',', 'a,b,c,d', 2), '|')") == "a|b,c,d");
    CHECK(fx.str("return #strsplit(',', 'a,b,c,d', 2)") == "2");
    CHECK(fx.str("return table.concat(strsplit(',', 'a,b,c,d', 0), '|')") == "a|b|c|d");
    // A cap of 1 is degenerate: the original skips the loop entirely.
    CHECK(fx.str("return table.concat(strsplit(',', 'a,b,c', 1), '|')") == "a,b,c");
}

TEST_CASE("strsplit: raises the client's own error rather than growing the stack") {
    StrFixture fx;
    // LUAI_MAXCSTACK is 8000, so a string with more delimiters than that cannot be split: the
    // original raises its own error rather than growing the stack without limit.
    const std::string msg = fx.error("return strsplit(',', string.rep('a,', 20000))");
    CHECK(msg.find("strsplit(): Stack overflow") != std::string::npos);
    // A count that fits is fine. string.rep('a,', 100) has 100 commas and a trailing empty
    // remainder, so the split yields 100 empty pieces plus that remainder.
    CHECK(fx.str("return #strsplit(',', string.rep('a,', 100))") == "101");
}

TEST_CASE("strtrim: strips whitespace by default") {
    StrFixture fx;
    CHECK(fx.str("return '['..strtrim('  hello  ')..']'") == "[hello]");
    CHECK(fx.str("return '['..strtrim('\\t\\r\\nhello\\t')..']'") == "[hello]");
    CHECK(fx.str("return '['..strtrim('hello')..']'") == "[hello]");
}

TEST_CASE("strtrim: the second argument is a SET of characters") {
    StrFixture fx;
    CHECK(fx.str("return '['..strtrim('xxhelloxx', 'x')..']'") == "[hello]");
    // Only characters *in the set* are stripped from the ends, so 'a' and 'b' survive.
    CHECK(fx.str("return '['..strtrim('--hello--', '-')..']'") == "[hello]");
    CHECK(fx.str("return '['..strtrim('a-hello-b', '-')..']'") == "[a-hello-b]");
    CHECK(fx.str("return '['..strtrim('abhello', 'ab')..']'") == "[hello]");
    // Only the ends are touched.
    CHECK(fx.str("return strtrim(' a b ', ' ')") == "a b");
}

TEST_CASE("strtrim: handles edges that would run off the end") {
    StrFixture fx;
    CHECK(fx.str("return '['..strtrim('')..']'") == "[]");
    CHECK(fx.str("return '['..strtrim('     ')..']'") == "[]");
    CHECK(fx.str("return '['..strtrim('xxxx', 'x')..']'") == "[]");
    CHECK(fx.str("return '['..strtrim('  x  ', '')..']'") == "[  x  ]");
}

TEST_CASE("string helpers are globals, and stock string library still works") {
    StrFixture fx;
    CHECK(fx.str("return type(strsplit)") == "function");
    CHECK(fx.str("return type(strtrim)") == "function");
    // Stock Lua string library is untouched.
    // gsub returns the string *and* the substitution count; parenthesise to take only the string.
    CHECK(fx.str("return (('a,b'):gsub(',', ';'))") == "a;b");
    CHECK(fx.str("return string.format('%d-%s', 5, 'x')") == "5-x");
}