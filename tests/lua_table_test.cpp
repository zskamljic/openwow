#include "test_env.hpp"

#include "ow_lua.h"
#include "ow_luacpp.h"

#include <doctest/doctest.h>

#include <string>

namespace {

// Lua + the client's table extras. Mirrors the fixture in lua_str_test.cpp.
struct TableFixture {
    lua_State* L = nullptr;

    TableFixture() {
        L = luaL_newstate();
        REQUIRE(L != nullptr);
        luaL_openlibs(L);
        ow_open_table_lib(L);
    }
    ~TableFixture() { lua_close(L); }
    TableFixture(const TableFixture&) = delete;
    TableFixture& operator=(const TableFixture&) = delete;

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

TEST_CASE("table.wipe: clears every key and returns the table") {
    TableFixture fx;
    CHECK(fx.str("local t = {1, 2, 3, a = 4, b = 'x'} local r = table.wipe(t) "
                 "return tostring(next(t)) .. '/' .. #t .. '/' .. tostring(r == t)") ==
          "nil/0/true");
    CHECK(fx.str("local t = {} return tostring(table.wipe(t) == t)") == "true");
    // Arrays and hash parts both go.
    CHECK(fx.str("local t = {x = 1} table.wipe(t) return tostring(t.x)") == "nil");
    CHECK(fx.str("local t = {1, 2, 3} table.wipe(t) return tostring(t[1])") == "nil");
}

TEST_CASE("table.wipe: leaves the metatable alone") {
    TableFixture fx;
    CHECK(fx.str("local t = setmetatable({}, {__index = function() return 'default' end}) "
                 "table.wipe(t) return t.missing") == "default");
}

TEST_CASE("table.wipe: a non-table is the usual argument error") {
    TableFixture fx;
    const std::string msg = fx.error("return table.wipe(5)");
    CHECK(msg.find("bad argument #1 to 'wipe' (table expected, got number)") != std::string::npos);
    CHECK(fx.error("return table.wipe()").find("table expected, got no value") != std::string::npos);
    CHECK(fx.error("return table.wipe('s')").find("table expected, got string") !=
          std::string::npos);
}

TEST_CASE("table.wipe: is registered in the standard table library") {
    TableFixture fx;
    CHECK(fx.str("return type(table.wipe)") == "function");
    // The other stock entries are untouched.
    CHECK(fx.str("return table.concat({1, 2, 3}, '-')") == "1-2-3");
    CHECK(fx.str("local t = {} table.insert(t, 'a') return table.concat(t)") == "a");
    // The global `wipe` is the client's Lua shim (`wipe = tab.wipe`), not this library, so it is
    // deliberately absent here.
    CHECK(fx.str("return tostring(wipe)") == "nil");
}
