#pragma once

// openwow's command line: everything it can set, parsed in one place.

#include "ow/client/session.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/character.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::app {

// --keys "T+KEY T-KEY ...": KEY pressed (+) or released (-) T seconds into the run (the clock of
// --autorun-delay). Keys: forward backward turnleft turnright strafeleft straferight jump sink walk. For
// replaying a sequence the original client was put through (docs/protocol/movement.md, T-0060).
struct KeyEvent {
    float time = 0.0f;
    std::string key;
    bool down = true;
};
std::expected<std::vector<KeyEvent>, std::string> parseKeyScript(std::string_view text);

// Something an unattended run does once, `after` seconds in the world (--cast-spell-after, --click-after, ...).
template <class T> struct Timed {
    float after = 0.0f;
    T what{};
};

// Everything the command line can set. parseOptions fills one in; nothing else touches argv.
struct Options {
    gx::RendererOptions renderer;
    std::optional<std::uint64_t> maxFrames;
    // The original's maxFPS and maxFPSBk (frame_clock.hpp FrameLimiter): --max-fps N, --max-fps-bk N; 0 caps
    // nothing. Always set once parseOptions returns: 200 and 30 by default, none with --novsync, which is
    // the as-fast-as-it-goes mode unattended runs and --stats use.
    std::optional<unsigned> maxFps, maxFpsBk;
    // --no-input: the window takes no focus and ignores the keyboard and mouse, so a test run is not steered by
    // whatever the user types meanwhile (T-0272). Implied by --frames; --input turns it back off. Always set once
    // parseOptions returns.
    std::optional<bool> noInput;
    std::uint64_t shotEvery = 0; // --shot-every N: also a numbered screenshot every N frames (<screenshot>-NNNNN.ppm)
    float frameMs = 0.0f;        // --frame-ms N: advance the frame clock by exactly N ms each frame
                                 // instead of the wall clock, so captures are reproducible
    std::string screenshot, mapName, clientDir;
    world::Camera camera;
    int width = 1280, height = 720, radius = 1;
    float timeOfDay = 0.5f;
    std::uint32_t groundDensity = 16; // the client's CVar defaults
    float groundDistance = 70.0f;
    bool specular = true; // the original's `specular` CVar; --no-specular = `specular 0`
    bool stats = false;
    // --bootstrap: the developer smoke test (the gx test triangle) when no map is loaded.
    bool bootstrap = false;
    // --ui-step N: run N steps of the front end (login, realm, character) on its own and then hold
    // the frame, for scripted captures. 0 (the default) drives it from the keyboard and mouse, and
    // --map/--login/--bootstrap skip the front end altogether.
    int uiStep = 0;
    // --glue: the login screen drawn from GlueXML (T-0218) instead of the interim front end, which takes the
    // mouse and keyboard and logs in (T-0243; --server, --realm and --char apply, --login is not needed).
    bool glue = false;
    // --glue-type TEXT: typed into --glue's login screen once it shows; key names in braces ({TAB}, {ENTER}).
    std::string glueType;
    // --interim-hud: in the world, draw the interim HUD (hud.hpp) instead of FrameXML (game_ui.hpp, T-0326). Its
    // targeting, keys and the scripted presses (--tab-after, --cast-every, ...) work under FrameXML too.
    bool interimHud = false;
    // --fly: yards per second along the view direction (automated streaming tests)
    float flySpeed = 0.0f;
    std::optional<world::CharacterAppearance> character; // --character: preview a character
    world::Equipment equipment;                          // --equip SLOT,DISPLAYID (repeatable): what it wears
    std::optional<std::uint32_t> creatureDisplay;        // --creature: preview a CreatureDisplayInfo id
    std::optional<glm::dvec4> unitAt;                    // --unit-at x y z orientation(deg)
    std::optional<std::uint16_t> unitAnimation;          // --unit-anim ID: the preview unit plays it (looped)
    bool playerMode = false;                             // --player: control the --character in third person
    bool autorun = false;                                // --autorun: hold forward (automated tests)
    bool autojump = false;                               // --autojump: hold jump (automated tests)
    bool autosink = false;                               // --autosink: hold swim-down (automated tests)
    float autoDelay = 0.0f;                              // --autorun-delay: seconds before --autorun/--autojump start
    std::vector<KeyEvent> keyScript;                     // --keys: movement keys pressed and released on a schedule
    std::optional<client::LoginOptions> login;           // --login: play online
    std::vector<float> tabs;                             // --tab-after (repeatable): press Tab once after S seconds
    std::vector<float> attacks;                          // --attack-after (repeatable): attack the nearest hostile
    std::vector<Timed<std::string>>
        interacts;            // --interact-after S NAME (repeatable): right-click the nearest unit so named
    std::vector<float> loots; // --loot-after (repeatable): right-click the nearest corpse we may loot or skin
    std::optional<Timed<std::string>> commandAfter; // --command-after S TEXT: say TEXT (a GM command) once, later
    std::optional<float> castEvery;                 // --cast-every S: press an action key every S seconds (T-0126)
    int castSlot = 1;                               // --cast-slot N: which one (1..12, the key "1" by default)
    // --cast-spell-after S ID: cast spell ID once, as a click in the spellbook would (T-0196).
    std::optional<Timed<std::uint32_t>> castSpell;
    std::optional<Timed<int>> petAction; // --pet-action-after S N: press pet slot N (1..10) once
    // --click-after S X Y: a left click once, at (X, Y) as fractions of the window (0.5 0.6: below the
    // middle, on the ground ahead): the targeting cursor without a mouse (T-0201). Given again, more clicks, each
    // once at its time (T-0332: open a bag, pick an item up, put it down).
    std::vector<Timed<glm::vec2>> clicks;
    // --right-click-after S X Y: a right click once, likewise (a unit there, else a place to walk to, T-0372).
    std::vector<Timed<glm::vec2>> rightClicks;
    // --press-key-after S KEY: a key pressed and released once, as the keyboard would deliver it (the frames, then
    // the bindings: "1", "SHIFT-2", "CTRL-F1"; T-0328). Given again, more presses.
    std::vector<Timed<std::string>> keyPresses;
    // --type-after S TEXT: the text typed once into the edit box that has the focus (after an ENTER opened chat).
    std::vector<Timed<std::string>> typed;
    // --lua-after S CODE: Lua run once in the game UI's VM (its print writes to stdout).
    std::vector<Timed<std::string>> luaRuns;
    std::optional<float> cameraPitch;    // --camera-pitch DEG: the player camera's pitch (negative looks down)
    std::optional<float> cameraDistance; // --camera-distance N: how far behind the head it wants to be
    std::optional<float> eyeHeight;      // --eye-height N: the camera's pivot above the feet (for comparisons)
    std::optional<float> face;           // --face DEG: point the character that way once; with --autorun it
                                         // then walks that way (the mouse's stand-in, for unattended runs)
    std::optional<float> sitAfter;       // --sit-after: press X (sit down / stand up) S seconds in
    std::optional<float> releaseAfter;   // --release-after: release our spirit S seconds after --attack-after fired
                                         // (the R key's stand-in, for unattended runs)
    // --set-action SLOT TYPE ID: put an action on bar slot SLOT (0..143; type 0 spell, 64 macro, 128 item), once in the
    // world with the chat lines (CMSG_SET_ACTION_BUTTON, unattended).
    std::optional<std::pair<std::uint8_t, std::uint32_t>> setAction;
    std::optional<std::string> sayText;            // --say TEXT: say it once in the world (the box, unattended)
    std::optional<std::string> yellText;           // --yell TEXT: the same, shouted
    std::pair<std::string, std::string> whisperTo; // --whisper NAME TEXT: whisper it to somebody

    bool online() const { return login.has_value(); }
    // The glue screens (screens.hpp): what a bare `openwow` shows. --map, --login and --bootstrap
    // bypass them, and --ui-step forces them for scripted captures.
    [[nodiscard]] bool frontEnd() const { return !glue && (uiStep > 0 || (mapName.empty() && !login && !bootstrap)); }
};

// Parses argv into Options. Returns the error to print instead of throwing or aborting.
std::expected<Options, std::string> parseOptions(int argc, char* const* argv);

// Prints the usage text; returns the exit code for a usage error.
int usage();

} // namespace ow::app
