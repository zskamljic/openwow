#pragma once

// A test script (T-0444): `--script FILE` or `--script-string CODE` runs Lua 5.1 in a state of its own (not
// FrameXML's) as a coroutine from the first frame. Its functions do what a player at the keyboard would, on the
// frame they are called; sleep(s) waits. main.cpp delivers each frame's actions. The functions, as the script sees
// them (docs/TESTING.md "Test scripts"):
//
//   login(user, password[, character])  log in straight to the world (--server/--realm say where; the character by
//                          name, else the first) and return once the world UI is up (T-0445)
//   sleep(s)               wait s seconds of frame time (sleep(0): the next frame)
//   time()                 seconds since the script started
//   frame()                the run's frame count (at the glue screens counted only while no login step runs)
//   wait_frames(n)         wait until frame() reaches frame() + n (at least to the next frame) (T-0447)
//   click(x, y)            a left click at fractions of the window (the frames first, then the world)
//   right_click(x, y)      a right click there (a unit, else a place to walk to)
//   hover(x, y)            the mouse moved there and left there
//   key(name)              a key pressed and released through the frames and the bindings ("1", "SHIFT-2")
//   type(text)             typed into the edit box that has the focus
//   ui(code)               Lua run in the game UI's VM (FrameXML)
//   say(text)              a chat line as the box sends it (a GM command too: say(".revive"))
//   yell(text), whisper(name, text)
//   cast(spell)            cast a spell by id, as the spellbook would
//   slot(n)                press action button n (1..12)
//   pet(n)                 press pet action n (1..10)
//   set_action(slot, type, id)  CMSG_SET_ACTION_BUTTON: slot 0..143, type 0 spell, 64 macro, 128 item
//   tab(), attack(), loot(), release(), sit()    Tab, attack the nearest, loot the nearest, release, sit/stand
//   interact(name)         right-click the nearest unit so named (teleporting next to it when out of reach)
//   face(deg)              turn the character to that heading
//   hold(key), unhold(key) movement keys: forward backward turnleft turnright strafeleft straferight jump sink walk
//   input(on)              the keyboard and mouse on (true) or off (false, how a script starts); the window takes
//                          the focus with them (T-0446)
//   screenshot(path)       write this frame to path (binary PPM)
//   quit()                 end the run after this frame
//
// An error (a bad argument, a Lua error) ends the run with exit code 1.

#include <glm/vec2.hpp>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct lua_State;

namespace ow::app {

class TestScript {
public:
    // What the script asked for since the last step, in call order within each kind.
    // login()'s request: main.cpp logs in, then calls worldUp() (or fail()).
    struct Login {
        std::string user, password, character;
    };
    struct Actions {
        std::vector<glm::vec2> clicks, rightClicks, hovers;
        std::vector<std::string> keys, typed, ui, says, yells, interacts, screenshots;
        std::vector<std::pair<std::string, std::string>> whispers;
        std::vector<std::uint32_t> casts;
        std::vector<int> slots, pets;
        std::vector<std::pair<std::uint8_t, std::uint32_t>> setActions;
        int tabs = 0, attacks = 0, loots = 0, releases = 0, sits = 0;
        std::optional<float> face;
        std::optional<bool> input; // input(on): the last call this frame
        std::optional<Login> login;
        bool quit = false;
    };

    // Compiles `code` (named `chunkName` in error messages); the error message when it does not compile.
    [[nodiscard]] static std::expected<TestScript, std::string> load(std::string_view code, std::string_view chunkName);
    // --script FILE: the file's text, compiled as above.
    [[nodiscard]] static std::expected<TestScript, std::string> loadFile(const std::string& path);

    TestScript(TestScript&&) noexcept;
    TestScript& operator=(TestScript&&) noexcept;
    TestScript(const TestScript&) = delete;
    TestScript& operator=(const TestScript&) = delete;
    ~TestScript();

    // Runs the script `t` seconds after it started, on the run's frame `frame`, until it sleeps or ends, and hands
    // over what it asked for. Nothing once it has ended or failed, or while it sleeps.
    [[nodiscard]] Actions step(float t, std::uint64_t frame = 0);
    // The movement keys held now (hold/unhold), by the names HeldKeys::named takes.
    [[nodiscard]] const std::set<std::string, std::less<>>& held() const;
    [[nodiscard]] bool finished() const;
    // login() is done: the world UI is up, the script goes on with the next step.
    void worldUp();
    // Something the script asked for failed (a login): it ends with `message` as its error.
    void fail(std::string message);
    // The Lua error that ended it, if one did.
    [[nodiscard]] const std::optional<std::string>& error() const;

    struct State; // the coroutine's view of the script (public for the Lua callbacks)

private:
    TestScript();
    struct Closer {
        void operator()(lua_State* L) const noexcept;
    };
    // Declared before the state: the callbacks point into it, so it outlives lua_close.
    std::unique_ptr<State> m_state;
    std::unique_ptr<lua_State, Closer> m_lua;
};

} // namespace ow::app
