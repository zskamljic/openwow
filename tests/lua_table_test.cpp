#include "test_env.hpp"

#include "ow_lua.h"
#include "ow_luacpp.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace {

// Lua + the client's table extras. Mirrors the fixture in lua_str_test.cpp.
struct TableFixture {
    lua_State* m_l;

    TableFixture() : m_l(luaL_newstate()) {
        REQUIRE(m_l != nullptr);
        luaL_openlibs(m_l);
        ow_open_table_lib(m_l);
    }
    ~TableFixture() { lua_close(m_l); }
    TableFixture(const TableFixture&) = delete;
    TableFixture& operator=(const TableFixture&) = delete;
    TableFixture(TableFixture&&) = delete;
    TableFixture& operator=(TableFixture&&) = delete;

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

TEST_CASE("table.wipe: clears every key and returns the table") {
    TableFixture const fx;
    CHECK(fx.str("local t = {1, 2, 3, a = 4, b = 'x'} local r = table.wipe(t) "
                 "return tostring(next(t)) .. '/' .. #t .. '/' .. tostring(r == t)") == "nil/0/true");
    CHECK(fx.str("local t = {} return tostring(table.wipe(t) == t)") == "true");
    // Arrays and hash parts both go.
    CHECK(fx.str("local t = {x = 1} table.wipe(t) return tostring(t.x)") == "nil");
    CHECK(fx.str("local t = {1, 2, 3} table.wipe(t) return tostring(t[1])") == "nil");
}

TEST_CASE("table.wipe: leaves the metatable alone") {
    TableFixture const fx;
    CHECK(fx.str("local t = setmetatable({}, {__index = function() return 'default' end}) "
                 "table.wipe(t) return t.missing") == "default");
}

TEST_CASE("table.wipe: a non-table is the usual argument error") {
    TableFixture const fx;
    const std::string msg = fx.error("return table.wipe(5)");
    CHECK(msg.find("bad argument #1 to 'wipe' (table expected, got number)") != std::string::npos);
    CHECK(fx.error("return table.wipe()").find("table expected, got no value") != std::string::npos);
    CHECK(fx.error("return table.wipe('s')").find("table expected, got string") != std::string::npos);
}

TEST_CASE("table.wipe: is registered in the standard table library") {
    TableFixture const fx;
    CHECK(fx.str("return type(table.wipe)") == "function");
    // The other stock entries are untouched.
    CHECK(fx.str("return table.concat({1, 2, 3}, '-')") == "1-2-3");
    CHECK(fx.str("local t = {} table.insert(t, 'a') return table.concat(t)") == "a");
    // The global `wipe` is the client's Lua shim (`wipe = tab.wipe`), not this library, so it is
    // deliberately absent here.
    CHECK(fx.str("return tostring(wipe)") == "nil");
}

TEST_CASE("table.removemulti matches the original client, case by case") {
    // The script was run in the original through the hook's Lua channel (tools/orig-lua.sh -f, T-0084,
    // 2026-10-22); `expected` is what it printed, with the error positions' chunk names left out.
    TableFixture const fx;
    const std::vector<std::string> script = {
        R"lua(local function show(t) local s = {} for i = 1, 8 do s[#s + 1] = tostring(t[i]) end return table.concat(s, ",") end)lua",
        R"lua(local function case(name, f))lua",
        R"lua(  local r = {pcall(f)})lua",
        R"lua(  local ok = table.remove(r, 1))lua",
        R"lua(  local out = {})lua",
        R"lua(  for i = 1, select("#", unpack(r)) do out[#out + 1] = tostring(r[i]) end)lua",
        R"lua(  OwPrint(name, ok and "ok" or "err", table.concat(out, "|")))lua",
        R"lua(end)lua",
        R"lua(local t)lua",
        R"lua(case("default", function() t = {1, 2, 3, 4, 5} local a, b = table.removemulti(t) return a, b, show(t), #t end))lua",
        R"lua(case("mid2", function() t = {1, 2, 3, 4, 5} return table.removemulti(t, 2, 2), show(t) end))lua",
        R"lua(case("mid2vals", function() t = {1, 2, 3, 4, 5} local a, b, c = table.removemulti(t, 2, 2) return a, b, c end))lua",
        R"lua(case("count0", function() t = {1, 2, 3} return select("#", table.removemulti(t, 1, 0)), show(t) end))lua",
        R"lua(case("tail", function() t = {1, 2, 3, 4, 5} local a, b, c, d = table.removemulti(t, 2, 4) return a, d, show(t), #t end))lua",
        R"lua(case("empty", function() return select("#", table.removemulti({}, 5, 5)) end))lua",
        R"lua(case("pos0", function() return table.removemulti({1, 2, 3}, 0) end))lua",
        R"lua(case("past", function() return table.removemulti({1, 2, 3, 4, 5}, 4, 3) end))lua",
        R"lua(case("posbig", function() return table.removemulti({1, 2, 3}, 4) end))lua",
        R"lua(case("negcount", function() return table.removemulti({1, 2, 3}, 1, -1) end))lua",
        R"lua(case("notable", function() return table.removemulti(nil) end))lua",
        R"lua(case("strpos", function() return table.removemulti({1, 2, 3}, "2") end))lua",
        R"lua(case("badpos", function() return table.removemulti({1, 2, 3}, "x") end))lua",
        R"lua(case("holes", function() t = {1, 2, nil, 4} return select("#", table.removemulti(t, 1, 2)), show(t) end))lua",
    };
    const std::vector<std::string> expected = {
        "default\tok\t5",
        "mid2\tok\t2|1,4,5,nil,nil,nil,nil,nil",
        "mid2vals\tok\t2|3",
        "count0\tok\t0|1,2,3,nil,nil,nil,nil,nil",
        "tail\tok\t2|5|1,nil,nil,nil,nil,nil,nil,nil|1",
        "empty\tok\t0",
        "pos0\terr\tparameters out of bounds",
        "past\terr\tparameters out of bounds",
        "posbig\terr\tparameters out of bounds",
        "negcount\terr\tparameters out of bounds",
        "notable\terr\tbad argument #1 to 'removemulti' (table expected, got nil)",
        "strpos\tok\t2",
        "badpos\terr\tbad argument #2 to 'removemulti' (number expected, got string)",
        "holes\tok\t2|nil,4,nil,nil,nil,nil,nil,nil",
    };
    std::string code =
        "local lines = {} local function OwPrint(...) lines[#lines + 1] = table.concat({...}, '\\t') end\n";
    for (const auto& line : script) {
        code += line + "\n";
    }
    code += "return table.concat(lines, '\\n')";
    const std::string got = fx.str(code.c_str());
    std::vector<std::string> lines;
    for (std::size_t start = 0;;) {
        const std::size_t end = got.find('\n', start);
        std::string line = got.substr(start, end - start);
        // drop the chunk name and line of an error position, as for `expected`
        if (const auto at = line.find("[string \""); at != std::string::npos) {
            const auto colon = line.find("]:", at);
            const auto after = line.find(": ", colon + 2);
            line.erase(at, after + 2 - at);
        }
        lines.push_back(line);
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    REQUIRE(lines.size() == expected.size());
    for (std::size_t i = 0; i < lines.size(); ++i) {
        CHECK(lines[i] == expected[i]);
    }
}
