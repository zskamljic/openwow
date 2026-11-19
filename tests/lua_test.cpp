#include "test_env.hpp"

#include "ow_lua.h"

// The Lua 5.1 headers have no extern "C" guard; this shim supplies one.
#include "ow_luacpp.h"

#include <doctest/doctest.h>

#include <string>

namespace {

// A stock Lua state with `bit` registered the way the client does. The vendored Lua itself is
// untouched, so these doubles as a regression guard on the vendoring.
struct LuaFixture {
    lua_State* m_l;

    LuaFixture() : m_l(luaL_newstate()) {
        REQUIRE(m_l != nullptr);
        luaL_openlibs(m_l);
        ow_open_bit_lib(m_l);
    }
    ~LuaFixture() { lua_close(m_l); }

    LuaFixture(const LuaFixture&) = delete;
    LuaFixture& operator=(const LuaFixture&) = delete;
    LuaFixture(LuaFixture&&) = delete;
    LuaFixture& operator=(LuaFixture&&) = delete;

    // Evaluates `code`, which must leave exactly one number on the stack.
    double eval(const char* code) const {
        if (luaL_dostring(m_l, code) != 0) {
            const char* msg = lua_tostring(m_l, -1);
            FAIL("lua error in " << std::string(code) << ": " << (msg ? msg : "<unknown>"));
            return 0.0;
        }
        REQUIRE(lua_gettop(m_l) == 1);
        const lua_Number r = lua_tonumber(m_l, -1);
        lua_pop(m_l, 1);
        return static_cast<double>(r);
    }

    // Evaluates `code` and returns it as a string, for the variadic and table-returning cases.
    std::string evalString(const char* code) const {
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
};

} // namespace

TEST_CASE("lua: the vendored interpreter is stock Lua 5.1.5 and works") {
    LuaFixture const fx;
    CHECK(fx.eval("return 1 + 2") == 3.0);
    CHECK(fx.evalString("return ('abc'):upper()") == "ABC");
    CHECK(fx.evalString("return type(_G.setmetatable)") == "function");
    // The base library is present and unmodified: select, the table library, loadstring.
    CHECK(fx.eval("return select('#', 1, 2, 3)") == 3.0);
    CHECK(fx.evalString("return table.concat({'a','b'}, '-')") == "a-b");
    // Lua 5.1 does accept hex integer literals (read_numeral in llex.c handles 0x), so the bit
    // tests can be written the way anyone would actually write them. My first draft assumed
    // otherwise and rewrote every literal in decimal; that assumption was wrong.
    CHECK(fx.evalString("return loadstring('return 0xFF') and 'accepted' or 'rejected'") == "accepted");
    CHECK(fx.eval("return 0xFF") == 255.0);
}

TEST_CASE("bit: basic operations") {
    LuaFixture const fx;
    CHECK(fx.eval("return bit.band(0xF0, 0x3C)") == 0x30);
    CHECK(fx.eval("return bit.bor(0xF0, 0x0F)") == 0xFF);
    CHECK(fx.eval("return bit.bxor(0xFF, 0x0F)") == 0xF0);
    CHECK(fx.eval("return bit.bnot(0)") == 4294967295.0);
    CHECK(fx.eval("return bit.bnot(0xFFFFFFFF)") == 0.0);
    CHECK(fx.eval("return bit.lshift(1, 4)") == 16.0);
    CHECK(fx.eval("return bit.rshift(0x100, 4)") == 16.0);
}

TEST_CASE("bit: results are normalised to [0, 2^32)") {
    // Every function except arshift adds 2^32 when the signed 32-bit result is negative, so a
    // bit pattern with the top bit set comes back as a large positive number and never negative.
    LuaFixture const fx;
    CHECK(fx.eval("return bit.bnot(0)") == 4294967295.0);
    CHECK(fx.eval("return bit.lshift(1, 31)") == 2147483648.0);
    CHECK(fx.eval("return bit.rshift(-1, 1)") == 2147483647.0);
    CHECK(fx.eval("return bit.band(0x80000000, 0x80000000)") == 2147483648.0);
    CHECK(fx.eval("return bit.bxor(0xFFFFFFFF, 0xFFFFFFFF)") == 0.0);
}

TEST_CASE("bit: arshift is the exception and stays signed") {
    // arshift does NOT add 2^32. This is the one asymmetry in the library.
    LuaFixture const fx;
    CHECK(fx.eval("return bit.arshift(-1, 1)") == -1.0);
    CHECK(fx.eval("return bit.arshift(0x40000000, 1)") == 536870912.0);
    // Same input, different answer from rshift - the point of having both.
    CHECK(fx.eval("return bit.arshift(-1, 1)") != fx.eval("return bit.rshift(-1, 1)"));
}

TEST_CASE("bit: shift counts are masked to five bits") {
    // A shift of 32 is a shift of 0, not an undefined or zeroing shift.
    LuaFixture const fx;
    CHECK(fx.eval("return bit.lshift(1, 32)") == 1.0);
    CHECK(fx.eval("return bit.rshift(0x80000000, 32)") == 2147483648.0);
    CHECK(fx.eval("return bit.lshift(1, 33)") == 2.0);
    CHECK(fx.eval("return bit.arshift(-1, 32)") == -1.0);
    // Negative counts wrap the same way.
    CHECK(fx.eval("return bit.lshift(1, -31)") == 2.0);
}

TEST_CASE("bit: band, bor and bxor fold over every argument") {
    LuaFixture const fx;
    CHECK(fx.eval("return bit.band(0xFF, 0x0F, 0x03)") == 0x03);
    CHECK(fx.eval("return bit.bor(1, 2, 4, 8)") == 15.0);
    CHECK(fx.eval("return bit.bxor(1, 2, 3)") == 0.0);
    // With no arguments the identity of each operation: all ones for band, zero for or/xor.
    CHECK(fx.eval("return bit.band()") == 4294967295.0);
    CHECK(fx.eval("return bit.bor()") == 0.0);
    CHECK(fx.eval("return bit.bxor()") == 0.0);
}

TEST_CASE("bit: mod falls back to the reciprocal instead of erroring") {
    LuaFixture const fx;
    CHECK(fx.eval("return bit.mod(7, 3)") == 1.0);
    CHECK(fx.eval("return bit.mod(-7, 3)") == -1.0);
    // The original divides 1 by the divisor, so a zero divisor yields infinity, not an error.
    const double inf = fx.eval("return bit.mod(5, 0)");
    CHECK(inf > 1e308);
    CHECK(fx.evalString("return type(bit.mod(5, 0))") == "number");
}

TEST_CASE("bit: arguments are coerced from Lua numbers") {
    LuaFixture const fx;
    CHECK(fx.eval("return bit.band('12', 0xFF)") == 12.0); // numeric string
    CHECK(fx.eval("return bit.bor(3.7, 1)") == 3.0);       // rounds to nearest
    CHECK(fx.eval("return bit.band(true and 255 or 0, 15)") == 0x0F);
    // Out-of-range values are truncated to 32 bits.
    CHECK(fx.eval("return bit.band(0x1FF, 0xFF)") == 0xFF);
    CHECK(fx.eval("return bit.bnot(-1)") == 0.0);
}

TEST_CASE("bit: usable as a table field and passed around like any value") {
    LuaFixture const fx;
    CHECK(fx.evalString("return type(bit)") == "table");
    CHECK(fx.evalString("return type(bit.band)") == "function");
    CHECK(fx.eval("local f = bit.bor; return f(1, 2, 4)") == 7.0);
    CHECK(fx.eval("local t = {v = bit.lshift(1, 31)}; return t.v") == 2147483648.0);
}

TEST_CASE("tostring: number formatting rounds ties away from zero like the original (T-0455)") {
    // 4.30621337890625 (exact float) is a tie at %.14g: the original's MSVC printf rounds it away from zero,
    // glibc rounds it to even (T-0455, seen in GetDodgeChance's answer for Owtwo).
    LuaFixture const fx;
    CHECK(fx.evalString("return tostring(4.30621337890625)") == "4.3062133789063");
    CHECK(fx.evalString("return tostring(-4.30621337890625)") == "-4.3062133789063");
    CHECK(fx.evalString("return '' .. 4.30621337890625") == "4.3062133789063");
    // Exact ties at the same significand (scaled by powers of two/ten in Lua arithmetic) round the same way.
    CHECK(fx.evalString("return tostring(4.30621337890625 * 10)") == "43.062133789063");
    CHECK(fx.evalString("return tostring(4.30621337890625 * 100)") == "430.62133789063");
}
