// Wow's Lua taint tracking (T-0083): issecure, issecurevariable, forceinsecure, securecall and
// hooksecurefunc, plus the taint word and copy rule they run on.
//
// Every expectation here was measured in the running original client (Wow.exe 12340) by driving
// it through the hook, and is written up in docs/re/lua.md. Where our behaviour knowingly differs
// from the client's, the case says so.

#include "test_env.hpp"

#include "ow_lua.h"
#include "ow_luacpp.h"

#include <doctest/doctest.h>

#include <string>

namespace {

// Lua + the taint functions, one Lua state per test.
//
// Each chunk runs inside ow_taint_begin()/ow_taint_end(), the bracket the client's
// FrameScript_Execute puts around every script: a chunk starts secure and the context that was
// there before it comes back afterwards. Values a chunk left tainted stay tainted either way.
struct TaintFixture {
    lua_State* m_l;

    TaintFixture() : m_l(luaL_newstate()) {
        REQUIRE(m_l != nullptr);
        luaL_openlibs(m_l);
        ow_open_taint_lib(m_l);
    }
    ~TaintFixture() { lua_close(m_l); }
    TaintFixture(const TaintFixture&) = delete;
    TaintFixture& operator=(const TaintFixture&) = delete;
    TaintFixture(TaintFixture&&) = delete;
    TaintFixture& operator=(TaintFixture&&) = delete;

    // One execution of `code`; returns the single result as a string. A raised error, or a chunk
    // that left the wrong number of results, comes back as a readable marker so one bad
    // expectation cannot leave the stack dirty for the next one.
    std::string str(const char* code) const {
        const ow_TaintScope scope = ow_taint_begin(m_l);
        const int status = luaL_dostring(m_l, code);
        std::string out;
        if (status != 0) {
            const char* msg = lua_tostring(m_l, -1);
            out = std::string("<error: ") + ((msg != nullptr) ? msg : "?") + ">";
        } else if (lua_gettop(m_l) != 1) {
            out = "<" + std::to_string(lua_gettop(m_l)) + " results>";
        } else {
            const char* s = lua_tostring(m_l, -1);
            out = (s != nullptr) ? s : "<not a string>";
        }
        lua_settop(m_l, 0);
        ow_taint_end(m_l, scope);
        return out;
    }

    // One execution of `code`, which is expected to raise; returns the message, or a marker.
    std::string error(const char* code) const {
        const ow_TaintScope scope = ow_taint_begin(m_l);
        std::string out;
        if (luaL_dostring(m_l, code) == 0) {
            out = "<no error>";
        } else {
            const char* msg = lua_tostring(m_l, -1);
            out = (msg != nullptr) ? msg : "<unknown>";
        }
        lua_settop(m_l, 0);
        ow_taint_end(m_l, scope);
        return out;
    }
};

} // namespace

TEST_CASE("lua taint: a fresh execution is secure") {
    TaintFixture const fx;
    CHECK(fx.str("return tostring(issecure())") == "1");
    CHECK(fx.str("return tostring(select('#', issecure()))") == "1");
    // A name that does not exist is never tainted, and the call always answers with two values.
    CHECK(fx.str("return tostring(select('#', issecurevariable('OWNoSuchName')))") == "2");
    CHECK(fx.str("return tostring(issecurevariable('OWNoSuchName'))") == "1");
}

TEST_CASE("lua taint: forceinsecure taints the rest of the execution") {
    TaintFixture const fx;
    CHECK(fx.str("forceinsecure() return tostring(issecure())") == "nil");
    // Nested Lua calls see the same context: it is not per call frame.
    CHECK(fx.str("forceinsecure()\n"
                 "local function inner() return tostring(issecure()) end\n"
                 "return inner()") == "nil");
    // One execution later it is gone again.
    CHECK(fx.str("forceinsecure() return tostring(issecure())") == "nil");
    CHECK(fx.str("return tostring(issecure())") == "1");
    // It reports nothing.
    CHECK(fx.str("return tostring(select('#', forceinsecure()))") == "0");
}

TEST_CASE("lua taint: issecurevariable reports the value, not the context") {
    TaintFixture const fx;
    // A value stored while secure stays secure, one stored in tainted code does not, and the
    // answer carries the source of the taint.
    CHECK(fx.str("_G.OWSecure = 1\n"
                 "forceinsecure()\n"
                 "_G.OWCopied = _G.OWSecure\n"
                 "return tostring(select(1, issecurevariable('OWCopied'))) .. '/' ..\n"
                 "       tostring(select(2, issecurevariable('OWCopied'))) .. '/' ..\n"
                 "       tostring(select(1, issecurevariable('OWSecure')))") == "nil/*** TaintForced ***/1");
    // The [table,] form, with a field stored while secure and read while tainted.
    CHECK(fx.str("local t = { x = 1 }\n"
                 "forceinsecure()\n"
                 "return tostring(select(1, issecurevariable(t, 'x')))") == "1");
    // A name given as a number is stringified, the way Lua string arguments are.
    CHECK(fx.str("_G['1'] = 5 return tostring(select(1, issecurevariable(1)))") == "1");
}

TEST_CASE("lua taint: taint survives the execution, in the values") {
    TaintFixture const fx;
    // First execution: OWKept is stored from a secure value while tainted, so it is tainted.
    CHECK(fx.str("_G.OWBase = 1\n"
                 "forceinsecure()\n"
                 "_G.OWKept = _G.OWBase\n"
                 "return tostring(select(2, issecurevariable('OWKept')))") == "*** TaintForced ***");
    // The next execution starts secure, but the stored value is still tainted - this is the
    // mechanism that lets a later, secure script notice what insecure code touched.
    CHECK(fx.str("return tostring(issecure())") == "1");
    CHECK(fx.str("return tostring(select(2, issecurevariable('OWKept')))") == "*** TaintForced ***");
    CHECK(fx.str("return tostring(select(1, issecurevariable('OWBase')))") == "1");
    // Reading a tainted value taints the context that read it (measured: the same execution then
    // reports nil with no forceinsecure call in it).
    CHECK(fx.str("local x = OWKept return tostring(issecure())") == "nil");
}

TEST_CASE("lua taint: the C surface and the execution bracket") {
    TaintFixture const fx;
    lua_State* L = fx.m_l;
    // Outside a script there is no taint.
    CHECK(ow_taint_get(L) == OW_TAINT_SECURE);

    const ow_TaintScope scope = ow_taint_begin(L);
    CHECK(ow_taint_get(L) == OW_TAINT_SECURE); // a script always starts secure
    const int source = ow_taint_intern(L, "T-0083 test source");
    CHECK(source != OW_TAINT_SECURE);
    CHECK(ow_taint_intern(L, "T-0083 test source") == source); // interning is idempotent
    ow_taint_set(L, source);
    CHECK(ow_taint_get(L) == source);
    CHECK(std::string(ow_taint_name(L, source)) == "T-0083 test source");
    CHECK(std::string(ow_taint_name(L, 1)) == "*** TaintForced ***");
    CHECK(ow_taint_name(L, OW_TAINT_SECURE) == nullptr);
    // A chunk run inside the bracket is tainted by it, and sees the taint through the Lua API.
    CHECK(fx.str("return tostring(issecure())") == "1"); // str() brackets its own chunk
    CHECK(fx.str("forceinsecure() return tostring(issecure())") == "nil");
    ow_taint_end(L, scope);
    CHECK(ow_taint_get(L) == OW_TAINT_SECURE); // the caller's context is back
}

TEST_CASE("lua taint: every state has its own context and its own source names (T-0090)") {
    TaintFixture const a;
    TaintFixture const b;
    // A source interned in one state is unknown to the other; ids are per state.
    const int source = ow_taint_intern(a.m_l, "only in A");
    CHECK(std::string(ow_taint_name(a.m_l, source)) == "only in A");
    CHECK(ow_taint_name(b.m_l, source) == nullptr);

    // A script of B run in the middle of a tainted script of A sees B's (secure) context, and A's
    // taint is still there when control comes back.
    const ow_TaintScope inA = ow_taint_begin(a.m_l);
    ow_taint_set(a.m_l, source);
    CHECK(b.str("return tostring(issecure())") == "1");
    CHECK(ow_taint_get(a.m_l) == source);
    CHECK(ow_taint_get(b.m_l) == OW_TAINT_SECURE);
    ow_taint_end(a.m_l, inA);

    // A value B stored while tainted is tainted in B only.
    CHECK(b.str("forceinsecure() OWValue = 1 return 'x'") == "x");
    CHECK(b.str("return tostring(select(2, issecurevariable('OWValue')))") == "*** TaintForced ***");
    CHECK(a.str("OWValue = 1 return 'x'") == "x");
    CHECK(a.str("return tostring(issecurevariable('OWValue'))") == "1");
}

TEST_CASE("lua taint: source names are the state's own copies, without a fixed limit (T-0090)") {
    TaintFixture const fx;
    int id = 0;
    {
        std::string temporary = "addon:";
        temporary += "Temporary";
        id = ow_taint_intern(fx.m_l, temporary.c_str());
        temporary.assign(temporary.size(), '#'); // the caller's buffer changes and then goes away
    }
    CHECK(std::string(ow_taint_name(fx.m_l, id)) == "addon:Temporary");

    // More sources than the old fixed table had room for (64), each with its own id and name.
    for (int i = 0; i < 200; ++i) {
        const std::string name = "addon:" + std::to_string(i);
        const int source = ow_taint_intern(fx.m_l, name.c_str());
        REQUIRE(source > 1);
        CHECK(std::string(ow_taint_name(fx.m_l, source)) == name);
    }
}

TEST_CASE("lua taint: securecall protects the caller, not the callee") {
    TaintFixture const fx;
    // A callee that taints itself does not taint us, and the value it returned is secure here.
    CHECK(fx.str("_G.OWResult = securecall(function() forceinsecure() return 'q' end)\n"
                 "return tostring(OWResult) .. '/' .. tostring(issecure()) .. '/' ..\n"
                 "       tostring(select(1, issecurevariable('OWResult')))") == "q/1/1");
    // Without securecall the same body does taint the caller.
    CHECK(fx.str("local function plain() forceinsecure() return 'p' end\n"
                 "local r = plain()\n"
                 "return tostring(r) .. '/' .. tostring(issecure())") == "p/nil");
    // It does not re-secure the callee: issecure() inside is still nil.
    CHECK(fx.str("forceinsecure()\n"
                 "local r = securecall(function() return tostring(issecure()) end)\n"
                 "return r") == "nil");
}

TEST_CASE("lua taint: securecall passes the results through") {
    TaintFixture const fx;
    CHECK(fx.str("return tostring(select('#', securecall(function() return 1, 2, 3 end)))") == "3");
    CHECK(fx.str("local a, b, c = securecall(function() return '-x', '-y', '-z' end)\n"
                 "return a .. b .. c") == "-x-y-z");
    CHECK(fx.str("return tostring(securecall(function() return 'one' end))") == "one");
    // An error is swallowed and there are no results at all.
    CHECK(fx.str("return tostring(select('#', securecall(function() error('boom') end)))") == "0");
    // The "[name,]" form calls a global by name.
    CHECK(fx.str("_G.OWByName = function(s) return 'got:' .. s end\n"
                 "return tostring(securecall('OWByName', 'a'))") == "got:a");
    CHECK(fx.str("return tostring(select('#', securecall('OWNoSuchFunction')))") == "0");
}

TEST_CASE("lua taint: hooksecurefunc runs the original, then the hook") {
    TaintFixture const fx;
    CHECK(fx.str("local order = ''\n"
                 "local t = { f = function(x) order = order .. 'orig' return 'R' .. tostring(x) end }\n"
                 "hooksecurefunc(t, 'f', function(x) order = order .. 'hook' .. tostring(x) end)\n"
                 "local r = t.f('z')\n"
                 "return order .. '/' .. r") == "orighookz/Rz");
    // Two hooks on one function both run, in the order they were installed.
    CHECK(fx.str("local hits = ''\n"
                 "local t = { f = function() return 'r' end }\n"
                 "hooksecurefunc(t, 'f', function() hits = hits .. '1' end)\n"
                 "hooksecurefunc(t, 'f', function() hits = hits .. '2' end)\n"
                 "local r = t.f()\n"
                 "return hits .. '/' .. r") == "12/r");
    // The hook's return value is dropped.
    CHECK(fx.str("local t = { f = function() return 'real' end }\n"
                 "hooksecurefunc(t, 'f', function() return 'ignored' end)\n"
                 "return tostring(t.f())") == "real");
    // The globals form: no table means the globals table.
    CHECK(fx.str("_G.OWHooked = function() return 'g' end\n"
                 "hooksecurefunc('OWHooked', function() end)\n"
                 "return tostring(OWHooked())") == "g");
    // It reports nothing (the client's return 0).
    CHECK(fx.str("local t = { f = function() end }\n"
                 "return tostring(select('#', hooksecurefunc(t, 'f', function() end)))") == "0");
}

TEST_CASE("lua taint: hooksecurefunc's errors") {
    TaintFixture const fx;
    CHECK(fx.error("return hooksecurefunc({})").find("Usage: hooksecurefunc([table,] \"function\", hookfunc)") !=
          std::string::npos);
    // A hook that is not a function is the same usage error.
    CHECK(
        fx.error("return hooksecurefunc({}, 'f', 5)").find("Usage: hooksecurefunc([table,] \"function\", hookfunc)") !=
        std::string::npos);
    // A name that is not a function names itself.
    CHECK(fx.error("return hooksecurefunc({}, 'nope', function() end)")
              .find("hooksecurefunc(): nope is not a function") != std::string::npos);
    // Numbers are accepted as names, and the message shows the stringified name.
    CHECK(fx.error("return hooksecurefunc({}, 7, function() end)").find("hooksecurefunc(): 7 is not a function") !=
          std::string::npos);
}

TEST_CASE("lua taint: issecurevariable's usage errors") {
    TaintFixture const fx;
    CHECK(fx.error("return issecurevariable({}, {})").find("Usage: issecurevariable([table,] \"variable\")") !=
          std::string::npos);
    CHECK(fx.error("return issecurevariable()").find("Usage: issecurevariable([table,] \"variable\")") !=
          std::string::npos);
}

TEST_CASE("lua taint: a hooked function spreads the taint to its caller") {
    TaintFixture const fx;
    // Built while secure, so the original itself carries no taint of its own.
    CHECK(fx.str("_G.OWTT = {}\n"
                 "function _G.OWTT.f(x) return 'R' .. tostring(x) end\n"
                 "return tostring(_G.OWTT.f('a'))") == "Ra");
    // Hooked from tainted code: the hook closure is insecure, and the wrapper remembers that.
    CHECK(fx.str("forceinsecure()\n"
                 "hooksecurefunc(_G.OWTT, 'f', function(x) _G.OWSeen = x end)\n"
                 "return tostring(issecure())") == "nil");
    // A later, fresh execution is secure until it calls the hooked function - measured in the
    // client, and the reason the client stamps the wrapper and its upvalues while hooking.
    CHECK(fx.str("return tostring(issecure())") == "1");
    CHECK(fx.str("_G.OWSeen = nil\n"
                 "local r = _G.OWTT.f('z')\n"
                 "return tostring(r) .. '/' .. tostring(_G.OWSeen) .. '/' .. tostring(issecure())") == "Rz/z/nil");
}

TEST_CASE("lua taint: known divergence - a bare constant written in a tainted context") {
    TaintFixture const fx;
    // Wow.exe leaves this one secure: its constant-load path does not run the value copy rule, and
    // a value copy cannot tell a constant from a value that was read. Ours is tainted, which is the
    // conservative direction (more taint, never less). Measured both ways; see docs/re/lua.md.
    CHECK(fx.str("forceinsecure()\n"
                 "_G.OWConst = 1\n"
                 "return tostring(select(1, issecurevariable('OWConst')))") == "nil");
}

TEST_CASE("lua taint: protected-call kinds and the blocked-action reentry guard (T-0101)") {
    TaintFixture const fx;
    lua_State* L = fx.m_l;
    ow_BlockedAction action{};

    // Script_CheckProtected 0x005191C0: outside a script there is no taint, and nothing is refused.
    CHECK(ow_taint_check_protected(L, 0, 1, 1, &action) == 1);

    const ow_TaintScope scope = ow_taint_begin(L);
    ow_taint_set(L, ow_taint_intern(L, "TestAddon"));

    // Kind 0 is always protected; its source is the taint name and its event is the forbidden one.
    CHECK(ow_taint_check_protected(L, 0, 1, 1, &action) == 0);
    CHECK(std::string(action.source) == "TestAddon");
    CHECK(action.signal == 0);
    // While the event is being signalled another check refuses silently (the client's 0x00BD0C68).
    CHECK(ow_taint_check_protected(L, 0, 1, 1, &action) == -1);
    ow_taint_signal_done(L);
    CHECK(ow_taint_check_protected(L, 0, 1, 1, &action) == 0);
    ow_taint_signal_done(L);

    // The conditional kinds only refuse on the client's blocked side of the game-state words.
    CHECK(ow_taint_check_protected(L, 0xF, 1, 1, &action) == 1);
    CHECK(ow_taint_check_protected(L, 0xF, 0, 1, &action) == 0);
    CHECK(action.signal == 1);
    ow_taint_signal_done(L);
    CHECK(ow_taint_check_protected(L, 0xB, 1, 1, &action) == 1);
    CHECK(ow_taint_check_protected(L, 0xB, 1, 0, &action) == 0);
    CHECK(action.signal == 2);
    ow_taint_signal_done(L);

    // A kind the client's switch does not name falls through to "allowed".
    CHECK(ow_taint_check_protected(L, 0x99, 0, 0, &action) == 1);
    ow_taint_end(L, scope);
}
