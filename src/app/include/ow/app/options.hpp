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

// Everything the command line can set. parseOptions fills one in; nothing else touches argv.
struct Options {
    gx::RendererOptions renderer;
    std::optional<std::uint64_t> maxFrames;
    // The original's maxFPS and maxFPSBk (frame_clock.hpp FrameLimiter): --max-fps N, --max-fps-bk N; 0 caps
    // nothing. Always set once parseOptions returns: 200 and 30 by default, none with --novsync, which is
    // the as-fast-as-it-goes mode unattended runs and --stats use.
    std::optional<unsigned> maxFps, maxFpsBk;
    // No keyboard and mouse: the window takes no focus and ignores them, so a test run is not steered by whatever
    // the user types meanwhile (T-0272). Set for a --frames run and a test script, whose input(true) turns them
    // back on while it runs (T-0446).
    bool noInput = false;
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
    // --glue: the GlueXML screens even with --script (they are the default without it, T-0361), which take the
    // mouse and keyboard and log in (T-0243; --server and --realm apply).
    bool glue = false;
    // --glue-type TEXT: typed into the glue login screen once it shows; key names in braces ({TAB}, {ENTER}).
    std::string glueType;
    // --interim-hud: in the world, draw the interim HUD (hud.hpp) instead of FrameXML (game_ui.hpp, T-0326). Its
    // targeting, keys and a test script's presses (tab(), slot(), ...) work under FrameXML too.
    bool interimHud = false;
    // --fly: yards per second along the view direction (automated streaming tests)
    float flySpeed = 0.0f;
    std::optional<world::CharacterAppearance> character; // --character: preview a character
    world::Equipment equipment;                          // --equip SLOT,DISPLAYID (repeatable): what it wears
    std::optional<std::uint32_t> creatureDisplay;        // --creature: preview a CreatureDisplayInfo id
    std::optional<glm::dvec4> unitAt;                    // --unit-at x y z orientation(deg)
    std::optional<std::uint16_t> unitAnimation;          // --unit-anim ID: the preview unit plays it (looped)
    bool playerMode = false;                             // --player: control the --character in third person
    std::optional<client::LoginOptions> login; // --server/--realm/--capture; a test script's login() adds the rest
    std::optional<float> cameraPitch;          // --camera-pitch DEG: the player camera's pitch (negative looks down)
    std::optional<float> cameraDistance;       // --camera-distance N: how far behind the head it wants to be
    std::optional<float> eyeHeight;            // --eye-height N: the camera's pivot above the feet (for comparisons)
    // --script FILE / --script-string CODE: the Lua test script run once the world is up (test_script.hpp, T-0444).
    // Starts without the keyboard and mouse (noInput; input(true) turns them on).
    std::string scriptPath, scriptCode;

    [[nodiscard]] bool hasScript() const { return !scriptPath.empty() || !scriptCode.empty(); }
    [[nodiscard]] bool online() const { return login.has_value(); }
    // The GlueXML login and character screens (glue_screen.hpp): what a bare `openwow` shows, also with only
    // --server/--realm. --map, --script and --bootstrap bypass them; --glue forces them.
    [[nodiscard]] bool glueScreens() const { return glue || (mapName.empty() && !bootstrap && !hasScript()); }
};

// Parses argv into Options. Returns the error to print instead of throwing or aborting.
std::expected<Options, std::string> parseOptions(int argc, char* const* argv);

// Prints the usage text; returns the exit code for a usage error.
int usage();

} // namespace ow::app
