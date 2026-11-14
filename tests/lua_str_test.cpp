#include "test_env.hpp"

#include "ow_lua.h"
#include "ow_luacpp.h"

#include <doctest/doctest.h>

#include <string>

namespace {

// Reuses the Lua fixture shape from lua_test.cpp; kept local so the two files can diverge.
struct StrFixture {
    lua_State* m_l;

    StrFixture() : m_l(luaL_newstate()) {
        REQUIRE(m_l != nullptr);
        luaL_openlibs(m_l);
        ow_open_str_lib(m_l);
    }
    ~StrFixture() { lua_close(m_l); }
    StrFixture(const StrFixture&) = delete;
    StrFixture& operator=(const StrFixture&) = delete;
    StrFixture(StrFixture&&) = delete;
    StrFixture& operator=(StrFixture&&) = delete;

    // Runs `code` and returns its string result.
    std::string str(const char* code) const {
        if (luaL_dostring(m_l, code) != 0) {
            const char* msg = lua_tostring(m_l, -1);
            FAIL("lua error in " << std::string(code) << ": " << (msg ? msg : "<unknown>"));
            return {};
        }
        REQUIRE(lua_gettop(m_l) == 1);
        const char* s = lua_tostring(m_l, -1);
        std::string out = (s != nullptr) ? s : "<not a string>";
        lua_pop(m_l, 1);
        return out;
    }

    // Runs `code` for effect and returns the error message it produced, or "" on success.
    std::string error(const char* code) const {
        if (luaL_dostring(m_l, code) == 0) {
            lua_pop(m_l, 1);
            return {};
        }
        const char* msg = lua_tostring(m_l, -1);
        std::string out = (msg != nullptr) ? msg : "<unknown>";
        lua_pop(m_l, 1);
        return out;
    }
};

} // namespace

TEST_CASE("strsplit: splits on a single delimiter") {
    // The pieces come back as separate values (checked in the original: strsplit(",", "a, b,c") gives "a", " b", "c").
    StrFixture const fx;
    CHECK(fx.str("return table.concat({strsplit(',', 'a,b,c')}, '|')") == "a|b|c");
    CHECK(fx.str("return #{strsplit(',', 'a,b,c')}") == "3");
    CHECK(fx.str("return table.concat({strsplit(',', 'a,,b')}, '|')") == "a||b");
}

TEST_CASE("strsplit: the delimiter is a SET of characters, not a substring") {
    StrFixture const fx;
    // Every '.' and ':' splits, not just the literal pair.
    CHECK(fx.str("return table.concat({strsplit('.:', '1.2:3')}, '|')") == "1|2|3");
    CHECK(fx.str("return table.concat({strsplit('ab', '1a2b3')}, '|')") == "1|2|3");
    // Every delimiter character splits, so "aab" under the set {a,b} is four empty pieces.
    CHECK(fx.str("return table.concat({strsplit('ab', 'aab')}, '|')") == "|||");
    CHECK(fx.str("return #{strsplit('ab', 'aab')}") == "4");
}

TEST_CASE("strsplit: the delimiter is the FIRST argument") {
    StrFixture const fx;
    // strsplit(delim, str). Arguments the other way round do not raise anything - the *second*
    // argument is split using the first as a character set. The set {a, ',', b} applied to ","
    // gives two empty pieces, which is the mistake this documents.
    CHECK(fx.str("return table.concat({strsplit(',', 'a,b')}, '|')") == "a|b");
    CHECK(fx.str("return table.concat({strsplit('a,b', ',')}, '|')") == "|");
}

TEST_CASE("strsplit: handles the ends of the string") {
    StrFixture const fx;
    // An empty string has nothing to split, so it yields a single empty piece - not an empty
    // leading piece plus a remainder.
    CHECK(fx.str("return table.concat({strsplit(',', '')}, '|')") == "");
    CHECK(fx.str("return #{strsplit(',', '')}") == "1");
    CHECK(fx.str("return table.concat({strsplit(',', 'abc')}, '|')") == "abc");
    CHECK(fx.str("return table.concat({strsplit(',', ',abc')}, '|')") == "|abc");
    CHECK(fx.str("return table.concat({strsplit(',', 'abc,')}, '|')") == "abc|");
    CHECK(fx.str("return table.concat({strsplit(',', ',abc,')}, '|')") == "|abc|");
}

TEST_CASE("strsplit: a delimiter absent from the string gives one whole piece") {
    StrFixture const fx;
    CHECK(fx.str("return table.concat({strsplit(',', 'abc')}, '|')") == "abc");
    CHECK(fx.str("return #{strsplit(',', 'abc')}") == "1");
}

TEST_CASE("strsplit: maxsplits caps the number of splits") {
    StrFixture const fx;
    // Third argument is the cap; the remainder is kept whole in the last element.
    CHECK(fx.str("return table.concat({strsplit(',', 'a,b,c,d', 2)}, '|')") == "a|b,c,d");
    CHECK(fx.str("return #{strsplit(',', 'a,b,c,d', 2)}") == "2");
    CHECK(fx.str("return table.concat({strsplit(',', 'a,b,c,d', 0)}, '|')") == "a|b|c|d");
    // A cap of 1 is degenerate: the original skips the loop entirely.
    CHECK(fx.str("return table.concat({strsplit(',', 'a,b,c', 1)}, '|')") == "a,b,c");
}

TEST_CASE("strsplit: raises the client's own error rather than growing the stack") {
    StrFixture const fx;
    // LUAI_MAXCSTACK is 8000, so a string with more delimiters than that cannot be split: the
    // original raises its own error rather than growing the stack without limit.
    const std::string msg = fx.error("return strsplit(',', string.rep('a,', 20000))");
    CHECK(msg.find("strsplit(): Stack overflow") != std::string::npos);
    // A count that fits is fine. string.rep('a,', 100) has 100 commas and a trailing empty
    // remainder, so the split yields 100 empty pieces plus that remainder.
    CHECK(fx.str("return #{strsplit(',', string.rep('a,', 100))}") == "101");
}

TEST_CASE("strtrim: strips whitespace by default") {
    StrFixture const fx;
    CHECK(fx.str("return '['..strtrim('  hello  ')..']'") == "[hello]");
    CHECK(fx.str("return '['..strtrim('\\t\\r\\nhello\\t')..']'") == "[hello]");
    CHECK(fx.str("return '['..strtrim('hello')..']'") == "[hello]");
}

TEST_CASE("strtrim: the second argument is a SET of characters") {
    StrFixture const fx;
    CHECK(fx.str("return '['..strtrim('xxhelloxx', 'x')..']'") == "[hello]");
    // Only characters *in the set* are stripped from the ends, so 'a' and 'b' survive.
    CHECK(fx.str("return '['..strtrim('--hello--', '-')..']'") == "[hello]");
    CHECK(fx.str("return '['..strtrim('a-hello-b', '-')..']'") == "[a-hello-b]");
    CHECK(fx.str("return '['..strtrim('abhello', 'ab')..']'") == "[hello]");
    // Only the ends are touched.
    CHECK(fx.str("return strtrim(' a b ', ' ')") == "a b");
}

TEST_CASE("strtrim: handles edges that would run off the end") {
    StrFixture const fx;
    CHECK(fx.str("return '['..strtrim('')..']'") == "[]");
    CHECK(fx.str("return '['..strtrim('     ')..']'") == "[]");
    CHECK(fx.str("return '['..strtrim('xxxx', 'x')..']'") == "[]");
    CHECK(fx.str("return '['..strtrim('  x  ', '')..']'") == "[  x  ]");
}

TEST_CASE("string helpers are globals, and stock string library still works") {
    StrFixture const fx;
    CHECK(fx.str("return type(strsplit)") == "function");
    CHECK(fx.str("return type(strtrim)") == "function");
    CHECK(fx.str("return type(strjoin)") == "function");
    CHECK(fx.str("return type(strreplace)") == "function");
    CHECK(fx.str("return type(strconcat)") == "function");
    CHECK(fx.str("return type(strlenutf8)") == "function");
    // Stock Lua string library is untouched.
    // gsub returns the string *and* the substitution count; parenthesise to take only the string.
    CHECK(fx.str("return (('a,b'):gsub(',', ';'))") == "a;b");
    CHECK(fx.str("return string.format('%d-%s', 5, 'x')") == "5-x");
}

TEST_CASE("strjoin: joins everything after the separator") {
    StrFixture const fx;
    CHECK(fx.str("return strjoin(',', 'a', 'b', 'c')") == "a,b,c");
    CHECK(fx.str("return strjoin(',', 'a', 'b')") == "a,b");
    CHECK(fx.str("return strjoin('--', 'x', 'y', 'z', 'w', 'v', 'u', 't')") == "x--y--z--w--v--u--t");
    CHECK(fx.str("return strjoin(',', 1, 2, 3)") == "1,2,3"); // numbers convert
    CHECK(fx.str("return strjoin(',', 'a', 1)") == "a,1");
    CHECK(fx.str("return select('#', strjoin(',', 'a', 'b'))") == "1"); // exactly one result
}

TEST_CASE("strjoin: one value comes back verbatim, whatever its type") {
    StrFixture const fx;
    // lua_concat with n == 1 does nothing, so there is no coercion and no type check at all.
    CHECK(fx.str("return type(strjoin(',', 42))") == "number");
    CHECK(fx.str("return strjoin(',', 42)") == "42");
    CHECK(fx.str("return tostring(strjoin(',', nil))") == "nil");
    CHECK(fx.str("return tostring(strjoin(',', true))") == "true");
    CHECK(fx.str("return type(strjoin(',', 42, 43))") == "string"); // two values do convert
}

TEST_CASE("strjoin: no values is an empty string, not an error") {
    StrFixture const fx;
    CHECK(fx.str("return '['..strjoin(',')..']'") == "[]");
    CHECK(fx.str("return '['..strjoin('')..']'") == "[]");
}

TEST_CASE("strjoin: an empty separator concatenates") {
    StrFixture const fx;
    // The decompilation's separate empty-separator path is easy to misread as "return the last
    // argument"; the client returns the concatenation.
    CHECK(fx.str("return strjoin('', 'a', 'b')") == "ab");
    CHECK(fx.str("return strjoin('', 'a', 'b', 'c')") == "abc");
    CHECK(fx.str("return strjoin('', 'a')") == "a");
}

TEST_CASE("strjoin: raises concatenation errors from its values") {
    StrFixture const fx;
    const std::string nilMid = fx.error("return strjoin(',', 'a', nil, 'b')");
    CHECK(nilMid.find("attempt to concatenate a nil value") != std::string::npos);
    const std::string booleanMid = fx.error("return strjoin(',', 'a', true, 'b')");
    CHECK(booleanMid.find("attempt to concatenate a boolean value") != std::string::npos);
    const std::string tableMid = fx.error("return strjoin(',', 'a', {}, 'b')");
    CHECK(tableMid.find("attempt to concatenate a table value") != std::string::npos);
    // A trailing nil fails too: a separator is inserted before it.
    CHECK(fx.error("return strjoin(',', 'a', nil)").find("attempt to concatenate") != std::string::npos);
    // Even with an empty separator, because that path concatenates everything.
    CHECK(fx.error("return strjoin('', nil)").find("attempt to concatenate") != std::string::npos);
    // A non-string separator is the usual argument error.
    CHECK(fx.error("return strjoin(nil, 'a')").find("string expected, got nil") != std::string::npos);
}

TEST_CASE("strconcat: is lua_concat over the arguments") {
    StrFixture const fx;
    CHECK(fx.str("return '['..strconcat()..']'") == "[]"); // n == 0 pushes ""
    CHECK(fx.str("return strconcat('a', 'b', 'c')") == "abc");
    CHECK(fx.str("return strconcat('a', 1, 'b')") == "a1b");
    CHECK(fx.str("return strconcat(42, 43)") == "4243");
    // One argument is returned verbatim, because lua_concat with n == 1 is a no-op.
    CHECK(fx.str("return type(strconcat(42))") == "number");
    CHECK(fx.str("return tostring(strconcat(nil))") == "nil");
    CHECK(fx.str("local t = {} return tostring(tostring(strconcat(t)) == tostring(t))") == "true");
    // Two arguments go through the normal paths, so they do check.
    CHECK(fx.error("return strconcat('a', nil)").find("attempt to concatenate") != std::string::npos);
    CHECK(fx.error("return strconcat('x', {}, 'y')").find("attempt to concatenate a table value") != std::string::npos);
}

TEST_CASE("strlenutf8: counts characters, not bytes") {
    StrFixture const fx;
    // The UTF-8 bytes are written into the *Lua* source as real bytes (a C++ \x escape), because
    // Lua 5.1 has no \x escape of its own - it would turn "\xc3" into the literal text "xc3".
    CHECK(fx.str("return strlenutf8('hello')") == "5");
    CHECK(fx.str("return strlenutf8('')") == "0");
    CHECK(fx.str("return strlenutf8('\xc3\xa9')") == "1");                 // U+00E9, 2 bytes
    CHECK(fx.str("return strlenutf8('h\xc3\xa9llo')") == "5");             // mixed, 6 bytes
    CHECK(fx.str("return strlenutf8('\xe2\x82\xac')") == "1");             // U+20AC, 3 bytes
    CHECK(fx.str("return strlenutf8('\xe4\xbd\xa0\xe5\xa5\xbd')") == "2"); // two 3-byte chars
    CHECK(fx.str("return strlenutf8(12345)") == "5");                      // numbers are accepted
}

TEST_CASE("strlenutf8: malformed bytes follow the client's rules") {
    StrFixture const fx;
    // It counts bytes that are not continuation bytes (0x80..0xBF), so an invalid lead counts and
    // a stray continuation byte does not.
    CHECK(fx.str("return strlenutf8('a\xff b')") == "4");
    CHECK(fx.str("return strlenutf8('\xff\xff')") == "2");
    CHECK(fx.str("return strlenutf8('\x80\x80\x80')") == "0");
    CHECK(fx.str("return strlenutf8('\xa9')") == "0"); // lone continuation byte
    CHECK(fx.str("return strlenutf8('\xc3')") == "1"); // lone lead byte
    CHECK(fx.str("return strlenutf8('\xc3\xc3')") == "2");
    // Split so the C++ hex escape stops at \xe2 and does not swallow "abc".
    CHECK(fx.str("return strlenutf8('\xe2"
                 "abc')") == "4");
    CHECK(fx.str("return strlenutf8('\xc0\x80')") == "1");
    // It walks a C string, so it stops at a NUL (\"\\0\" is Lua's own decimal escape).
    CHECK(fx.str("return strlenutf8('ab\\0cd')") == "2");
}

TEST_CASE("strlenutf8: rejects what is not string-like with the client's message") {
    StrFixture const fx;
    for (const char* code :
         {"return strlenutf8()", "return strlenutf8(nil)", "return strlenutf8({})", "return strlenutf8(true)"}) {
        const std::string msg = fx.error(code);
        CHECK(msg.find("Usage: strlenutf8(string)") != std::string::npos);
        CHECK(msg.find("bad argument") == std::string::npos);
    }
}

TEST_CASE("strreplace: replaces a PLAIN substring and returns the count") {
    StrFixture const fx;
    CHECK(fx.str("return (strreplace('hello world', 'o', '0'))") == "hell0 w0rld");
    CHECK(fx.str("return select(2, strreplace('hello world', 'o', '0'))") == "2");
    CHECK(fx.str("return (strreplace('aXbXc', 'X', '-'))") == "a-b-c");
    CHECK(fx.str("return (strreplace('axbxc', 'x', ''))") == "abc");
    // Nothing to replace still returns both values.
    CHECK(fx.str("return (strreplace('abc', 'z', 'y'))") == "abc");
    CHECK(fx.str("return select(2, strreplace('abc', 'z', 'y'))") == "0");
    CHECK(fx.str("return select('#', strreplace('abc', 'z', 'y'))") == "2");
}

TEST_CASE("strreplace: the needle is not a Lua pattern") {
    StrFixture const fx;
    // '.' matches only a literal dot; a pattern would also match any character.
    CHECK(fx.str("return (strreplace('a.b.c', '.', '/'))") == "a/b/c");
    CHECK(fx.str("return select(2, strreplace('a.b.c', '.', '/'))") == "2");
    CHECK(fx.str("return (strreplace('a%%b', '%%', '@'))") == "a@b");
    CHECK(fx.str("return (strreplace('a(b', '(', '['))") == "a[b");
    CHECK(fx.str("return (strreplace('a[b', '[', 'x'))") == "axb");
}

TEST_CASE("strreplace: scans left to right without rescanning") {
    StrFixture const fx;
    // Non-overlapping: "aaa" with needle "aa" consumes the first two characters only.
    CHECK(fx.str("return (strreplace('aaa', 'aa', 'b'))") == "ba");
    CHECK(fx.str("return select(2, strreplace('aaa', 'aa', 'b'))") == "1");
    CHECK(fx.str("return (strreplace('aaaa', 'aa', 'b'))") == "bb");
    CHECK(fx.str("return select(2, strreplace('aaaa', 'aa', 'b'))") == "2");
    // The replacement is not scanned again.
    CHECK(fx.str("return (strreplace('aaa', 'a', 'aa'))") == "aaaaaa");
    CHECK(fx.str("return select(2, strreplace('aaa', 'a', 'aa'))") == "3");
}

TEST_CASE("strreplace: maxcount, where 0 means all and a negative value means none") {
    StrFixture const fx;
    CHECK(fx.str("return (strreplace('aaaa', 'a', 'b', 1))") == "baaa");
    CHECK(fx.str("return (strreplace('aaa', 'a', 'b', 2))") == "bba");
    CHECK(fx.str("return (strreplace('aaaa', 'a', 'b', 99))") == "bbbb");
    CHECK(fx.str("return (strreplace('aaaa', 'a', 'b', 0))") == "bbbb");
    CHECK(fx.str("return (strreplace('aaaa', 'a', 'b', -1))") == "aaaa");
    CHECK(fx.str("return select(2, strreplace('aaaa', 'a', 'b', -1))") == "0");
    // The cap is read as an integer, so a numeric string works.
    CHECK(fx.str("return (strreplace('aaaa', 'a', 'b', '2'))") == "bbaa");
}

TEST_CASE("strreplace: differs from the client where the client is unsafe") {
    StrFixture const fx;
    // The client builds its result in a fixed 4096-byte buffer and truncates silently, while still
    // reporting every replacement. We return the whole thing.
    CHECK(fx.str("return #(strreplace(string.rep('a', 5000), 'a', 'bb'))") == "10000");
    CHECK(fx.str("return select(2, strreplace(string.rep('a', 5000), 'a', 'bb'))") == "5000");
    CHECK(fx.str("return #(strreplace(string.rep('ab', 3000), 'ab', 'c'))") == "3000");
    // An empty needle is undefined behaviour there (it never advances, overruns the buffer and
    // corrupts its own stack: the client was observed returning 4096 filler bytes with a count of
    // 4097). We define it as nothing to replace.
    CHECK(fx.str("return (strreplace('abc', '', 'x'))") == "abc");
    CHECK(fx.str("return select(2, strreplace('abc', '', 'x'))") == "0");
}

TEST_CASE("strreplace: coerces number arguments and checks the required ones") {
    StrFixture const fx;
    CHECK(fx.str("return (strreplace(123, '2', '9'))") == "193");
    const std::string missing = fx.error("return strreplace('abc', 'b')");
    CHECK(missing.find("bad argument #3 to 'strreplace' (string expected, got no value)") != std::string::npos);
    CHECK(fx.error("return strreplace()").find("bad argument #1 to 'strreplace'") != std::string::npos);
}
