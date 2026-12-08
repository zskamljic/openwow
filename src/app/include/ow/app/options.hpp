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
    // The original's maxFPS and maxFPSBk (frame_clock.hpp FrameLimiter): --max-fps N, --max-fps-bk N; 0 caps
    // nothing. Always set once parseOptions returns: 200 and 30 by default, none with --novsync, which is
    // the as-fast-as-it-goes mode unattended runs and --stats use.
    std::optional<unsigned> maxFps, maxFpsBk;
    // No keyboard and mouse: the window takes no focus and ignores them, so a test run is not steered by whatever
    // the user types meanwhile (T-0272). Set for a test script, whose input(true) turns them
    // back on while it runs (T-0446).
    bool noInput = false;
    // The add-ons installed beside the client (Interface/AddOns on disk) load in the world: always for a run a person
    // drives (it has a Config.wtf); a test script asks with addons(true) before login() (T-0577), so its recipe does
    // not depend on what the player installed. The archives' Blizzard add-ons load either way.
    bool installedAddOns = false;
    float frameMs = 0.0f; // --frame-ms N: advance the frame clock by exactly N ms each frame
                          // instead of the wall clock, so captures are reproducible
    std::string mapName, clientDir;
    world::Camera camera;
    int width = 1280, height = 720, radius = 1;
    float timeOfDay = 0.5f;
    std::uint32_t groundDensity = 16; // the client's CVar defaults
    float groundDistance = 70.0f;
    bool specular = true; // the original's `specular` CVar; --no-specular = `specular 0`
    bool stats = false;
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
    // The GlueXML login and character screens (glue_screen.hpp): without --map they come up on the first frame, unless
    // a test script's first step logged in (T-0448); --server/--realm say where their login goes.
    [[nodiscard]] bool glueScreens() const { return mapName.empty(); }
};

// Parses argv into Options. Returns the error to print instead of throwing or aborting.
std::expected<Options, std::string> parseOptions(int argc, char* const* argv);

// Prints the usage text; returns the exit code for a usage error.
int usage();

} // namespace ow::app
