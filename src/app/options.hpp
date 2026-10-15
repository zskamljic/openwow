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

namespace ow::app {

// Everything the command line can set. parseOptions fills one in; nothing else touches argv.
struct Options {
    gx::RendererOptions renderer;
    std::optional<std::uint64_t> maxFrames;
    std::string screenshot, mapName, clientDir;
    world::Camera camera;
    int width = 1280, height = 720, radius = 1;
    float timeOfDay = 0.5f;
    std::uint32_t groundDensity = 16; // the client's CVar defaults
    float groundDistance = 70.0f;
    bool specular = true; // the original's `specular` CVar; --no-specular = `specular 0`
    bool stats = false;
    // --bootstrap: the developer smoke test (the gx test triangle) when no map is loaded. Without
    // --map/--login/--bootstrap there is nothing to play, so the app explains that and exits.
    bool bootstrap = false;
    // --fly: yards per second along the view direction (automated streaming tests)
    float flySpeed = 0.0f;
    std::optional<world::CharacterAppearance> character; // --character: preview a character
    world::Equipment equipment;                          // --equip SLOT,DISPLAYID (repeatable): what it wears
    std::optional<std::uint32_t> creatureDisplay;        // --creature: preview a CreatureDisplayInfo id
    std::optional<glm::dvec4> unitAt;                    // --unit-at x y z orientation(deg)
    bool playerMode = false;                             // --player: control the --character in third person
    bool autorun = false;                                // --autorun: hold forward (automated tests)
    bool autojump = false;                               // --autojump: hold jump (automated tests)
    float autoDelay = 0.0f;                              // --autorun-delay: seconds before --autorun/--autojump start
    std::optional<client::LoginOptions> login;           // --login: play online

    bool online() const { return login.has_value(); }
};

// Parses argv into Options. Returns the error to print instead of throwing or aborting.
std::expected<Options, std::string> parseOptions(int argc, char** argv);

// Prints the usage text; returns the exit code for a usage error.
int usage();

} // namespace ow::app
