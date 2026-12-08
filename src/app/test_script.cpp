#include "ow/app/test_script.hpp"

#include "ow/core/log.hpp"
#include "ow/net/spell.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>

// The Lua callbacks below raise errors with luaL_error/luaL_check*, which longjmp (Lua is built as C): each reads
// and checks all its arguments before it makes any C++ object, so no destructor is skipped.

namespace ow::app {

struct TestScript::State {
    Actions actions;
    std::set<std::string, std::less<>> held;
    float now = 0.0f;             // the time step() was called with
    float wake = 0.0f;            // sleep()'s end
    std::uint64_t frame = 0;      // the frame step() was called on
    std::uint64_t wakeFrame = 0;  // wait_frames()'s end
    std::uint64_t instructions{}; // since the last resume, in kHookEvery steps
    bool finished = false;
    bool awaitingWorld = false; // login() waits for worldUp()
    bool loggedIn = false;      // login() was called: once per run
    std::optional<std::string> error;
    lua_State* thread = nullptr; // the coroutine (kept alive by a registry reference)
};

namespace {

// A script that runs this long without sleep() is stuck in a loop: an error rather than a hung test.
constexpr int kHookEvery = 1'000'000;
constexpr std::uint64_t kMaxInstructions = 50'000'000; // the message in countHook says 50

// The movement keys hold() takes: HeldKeys::named's names (input.cpp).
constexpr std::array<std::string_view, 9> kMovementKeys{
    "forward", "backward", "turnleft", "turnright", "strafeleft", "straferight", "jump", "sink", "walk",
};

TestScript::State& state(lua_State* L) {
    return *static_cast<TestScript::State*>(lua_touserdata(L, lua_upvalueindex(1)));
}
TestScript::Actions& actions(lua_State* L) { return state(L).actions; }

float checkFloat(lua_State* L, int arg) { return static_cast<float>(luaL_checknumber(L, arg)); }

// An integer argument in [low, high].
int checkInt(lua_State* L, int arg, lua_Integer low, lua_Integer high) {
    const lua_Integer v = luaL_checkinteger(L, arg);
    luaL_argcheck(L, v >= low && v <= high, arg, "out of range");
    return static_cast<int>(v);
}

glm::vec2 checkPoint(lua_State* L) {
    const float x = checkFloat(L, 1);
    const float y = checkFloat(L, 2);
    return {x, y};
}

int luaSleep(lua_State* L) {
    const float seconds = checkFloat(L, 1);
    luaL_argcheck(L, seconds >= 0.0f, 1, "negative");
    auto& s = state(L);
    s.wake = s.now + seconds;
    return lua_yield(L, 0);
}

int luaWaitFrames(lua_State* L) {
    const lua_Integer n = luaL_checkinteger(L, 1);
    luaL_argcheck(L, n >= 0, 1, "negative");
    auto& s = state(L);
    s.wake = s.now;
    s.wakeFrame = s.frame + static_cast<std::uint64_t>(n);
    return lua_yield(L, 0);
}

int luaFrame(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(state(L).frame));
    return 1;
}

int luaTime(lua_State* L) {
    lua_pushnumber(L, state(L).now);
    return 1;
}

int luaClick(lua_State* L) {
    const auto at = checkPoint(L);
    actions(L).calls.emplace_back(TestScript::Click{at});
    return 0;
}

int luaRightClick(lua_State* L) {
    const auto at = checkPoint(L);
    actions(L).calls.emplace_back(TestScript::RightClick{at});
    return 0;
}

int luaHover(lua_State* L) {
    const auto at = checkPoint(L);
    actions(L).calls.emplace_back(TestScript::Hover{at});
    return 0;
}

int luaWheel(lua_State* L) {
    actions(L).calls.emplace_back(TestScript::Wheel{static_cast<float>(luaL_checknumber(L, 1))});
    return 0;
}

// The calls taking one string: key, type, ui, say, yell, interact.
template <class Call> int luaText(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    actions(L).calls.emplace_back(Call{text});
    return 0;
}

int luaInteractGuid(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    char* rest = nullptr;
    const auto guid = static_cast<std::uint64_t>(std::strtoull(text, &rest, 0));
    luaL_argcheck(L, rest != text && *rest == '\0', 1, "expected a numeric guid");
    actions(L).calls.emplace_back(TestScript::InteractGuid{guid});
    return 0;
}

int luaShotEvery(lua_State* L) {
    const lua_Integer n = luaL_checkinteger(L, 1);
    luaL_argcheck(L, n >= 0, 1, "negative");
    const char* path = n == 0 ? "" : luaL_checkstring(L, 2);
    actions(L).shotEvery = std::pair{static_cast<std::uint64_t>(n), std::string(path)};
    return 0;
}

int luaScreenshot(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    actions(L).screenshots.emplace_back(path);
    return 0;
}

int luaWhisper(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* text = luaL_checkstring(L, 2);
    actions(L).calls.emplace_back(TestScript::Whisper{.name = name, .text = text});
    return 0;
}

int luaCast(lua_State* L) {
    const int spell = checkInt(L, 1, 1, 0x7FFFFFFF);
    actions(L).calls.emplace_back(TestScript::Cast{static_cast<std::uint32_t>(spell)});
    return 0;
}

int luaSlot(lua_State* L) {
    const int n = checkInt(L, 1, 1, static_cast<lua_Integer>(net::kSlotsPerBar));
    actions(L).calls.emplace_back(TestScript::Slot{n});
    return 0;
}

int luaPet(lua_State* L) {
    const int n = checkInt(L, 1, 1, 10);
    actions(L).calls.emplace_back(TestScript::Pet{n});
    return 0;
}

int luaSetAction(lua_State* L) {
    const int slot = checkInt(L, 1, 0, static_cast<lua_Integer>(net::kActionButtons) - 1);
    const int type = checkInt(L, 2, 0, 0xFF);
    const int id = checkInt(L, 3, 0, 0xFFFFFF);
    actions(L).calls.emplace_back(TestScript::SetAction{
        .slot = static_cast<std::uint8_t>(slot),
        .action = net::makeAction(static_cast<std::uint8_t>(type), static_cast<std::uint32_t>(id)),
    });
    return 0;
}

// tab(), attack(), loot(), release(), sit().
template <TestScript::Press Which> int luaPress(lua_State* L) {
    actions(L).calls.emplace_back(Which);
    return 0;
}

int luaFace(lua_State* L) {
    const float degrees = checkFloat(L, 1);
    actions(L).face = degrees;
    return 0;
}

// hold(key) / unhold(key).
template <bool Down> int luaHold(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    const std::string_view name(key);
    luaL_argcheck(L, std::ranges::find(kMovementKeys, name) != kMovementKeys.end(), 1,
                  "not a movement key (forward backward turnleft turnright strafeleft straferight jump sink walk)");
    if constexpr (Down) {
        state(L).held.emplace(name);
    } else {
        auto& held = state(L).held;
        if (const auto it = held.find(name); it != held.end()) {
            held.erase(it);
        }
    }
    return 0;
}

int luaLogin(lua_State* L) {
    const char* user = luaL_checkstring(L, 1);
    const char* password = luaL_checkstring(L, 2);
    const char* character = luaL_optstring(L, 3, "");
    auto& s = state(L);
    if (s.awaitingWorld || s.loggedIn) {
        lua_pushliteral(L, "login(): already logged in");
        return lua_error(L);
    }
    s.actions.login = TestScript::Login{.user = user, .password = password, .character = character};
    s.awaitingWorld = true;
    s.loggedIn = true;
    return lua_yield(L, 0);
}

int luaInput(lua_State* L) {
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    actions(L).input = lua_toboolean(L, 1) != 0;
    return 0;
}

int luaAddOns(lua_State* L) {
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    actions(L).addOns = lua_toboolean(L, 1) != 0;
    return 0;
}

int luaQuit(lua_State* L) {
    actions(L).quit = true;
    return 0;
}

// Ends a resume that has run kMaxInstructions without yielding.
void countHook(lua_State* L, lua_Debug* /*ar*/) {
    lua_getfield(L, LUA_REGISTRYINDEX, "ow.testscript");
    auto* s = static_cast<TestScript::State*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (s == nullptr) {
        return;
    }
    s->instructions += kHookEvery;
    if (s->instructions >= kMaxInstructions) {
        lua_pushliteral(L, "the script ran 50 million instructions without sleep(): a loop that never waits?");
        lua_error(L);
    }
}

void registerFunctions(lua_State* L, TestScript::State* s) {
    using P = TestScript::Press;
    const std::array<std::pair<const char*, lua_CFunction>, 34> functions{
        {
            {"sleep", luaSleep},
            {"time", luaTime},
            {"click", luaClick},
            {"right_click", luaRightClick},
            {"hover", luaHover},
            {"wheel", luaWheel},
            {"key", luaText<TestScript::Key>},
            {"type", luaText<TestScript::Type>},
            {"ui", luaText<TestScript::Ui>},
            {"say", luaText<TestScript::Say>},
            {"yell", luaText<TestScript::Yell>},
            {"whisper", luaWhisper},
            {"interact", luaText<TestScript::Interact>},
            {"interact_guid", luaInteractGuid},
            {"screenshot", luaScreenshot},
            {"shot_every", luaShotEvery},
            {"cast", luaCast},
            {"slot", luaSlot},
            {"pet", luaPet},
            {"set_action", luaSetAction},
            {"tab", luaPress<P::Tab>},
            {"attack", luaPress<P::Attack>},
            {"loot", luaPress<P::Loot>},
            {"release", luaPress<P::Release>},
            {"sit", luaPress<P::Sit>},
            {"face", luaFace},
            {"hold", luaHold<true>},
            {"unhold", luaHold<false>},
            {"quit", luaQuit},
            {"login", luaLogin},
            {"input", luaInput},
            {"addons", luaAddOns},
            {"wait_frames", luaWaitFrames},
            {"frame", luaFrame},
        },
    };
    for (const auto& [name, fn] : functions) {
        lua_pushlightuserdata(L, s);
        lua_pushcclosure(L, fn, 1);
        lua_setglobal(L, name);
    }
    lua_pushlightuserdata(L, s);
    lua_setfield(L, LUA_REGISTRYINDEX, "ow.testscript");
}

} // namespace

void TestScript::Closer::operator()(lua_State* L) const noexcept { lua_close(L); }

TestScript::TestScript() : m_state(std::make_unique<State>()) {}
TestScript::TestScript(TestScript&&) noexcept = default;
TestScript& TestScript::operator=(TestScript&&) noexcept = default;
TestScript::~TestScript() = default;

std::expected<TestScript, std::string> TestScript::load(std::string_view code, std::string_view chunkName) {
    TestScript script;
    script.m_lua.reset(luaL_newstate());
    lua_State* L = script.m_lua.get();
    if (L == nullptr) {
        return std::unexpected("test script: no memory for a Lua state");
    }
    luaL_openlibs(L);
    registerFunctions(L, script.m_state.get());
    lua_State* thread = lua_newthread(L);
    luaL_ref(L, LUA_REGISTRYINDEX); // keeps the coroutine alive
    const std::string name = "@" + std::string(chunkName);
    if (luaL_loadbuffer(thread, code.data(), code.size(), name.c_str()) != 0) {
        const std::string message = lua_tostring(thread, -1) != nullptr ? lua_tostring(thread, -1) : "(no message)";
        return std::unexpected("test script: " + message);
    }
    lua_sethook(thread, countHook, LUA_MASKCOUNT, kHookEvery);
    script.m_state->thread = thread;
    return script;
}

std::expected<TestScript, std::string> TestScript::loadFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::unexpected(std::format("test script: cannot read {}", path));
    }
    const std::string code{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return load(code, path);
}

TestScript::Actions TestScript::step(float t, std::uint64_t frame) {
    State& s = *m_state;
    s.now = t;
    s.frame = frame;
    s.actions = {};
    if (s.finished || s.awaitingWorld || t < s.wake || frame < s.wakeFrame) {
        return {};
    }
    s.instructions = 0;
    const int status = lua_resume(s.thread, 0);
    if (status == 0) {
        s.finished = true;
        log::info("test script: finished at {:.2f} s", t);
    } else if (status != LUA_YIELD) {
        const char* message = lua_tostring(s.thread, -1);
        s.error = message != nullptr ? message : "(no message)";
        s.finished = true;
        log::error("test script: {}", *s.error);
    }
    return std::exchange(s.actions, {});
}

const std::set<std::string, std::less<>>& TestScript::held() const { return m_state->held; }
bool TestScript::finished() const { return m_state->finished; }

void TestScript::worldUp() {
    m_state->awaitingWorld = false;
    m_state->wake = 0.0f;
    m_state->wakeFrame = 0;
}

void TestScript::fail(std::string message) {
    if (!m_state->finished) {
        log::error("test script: {}", message);
        m_state->error = std::move(message);
        m_state->finished = true;
    }
}
const std::optional<std::string>& TestScript::error() const { return m_state->error; }

} // namespace ow::app
