#pragma once

// Keyboard and mouse: the player's input in player mode, the free camera otherwise.

#include "ow/world/camera.hpp"
#include "ow/world/player.hpp"

#include <string_view>

struct SDL_Window;

namespace ow::app {

// W/S forward/back, A/D turn (strafe while steering), Q/E strafe, Space jump, / walk, left drag
// orbits the camera, right drag steers (both buttons run), wheel zooms, Ctrl/C swims down.
// --autorun/--autojump/--autosink hold the keys for automated tests.
// Keys held by automation (--autorun, --keys), on top of the keyboard's.
struct HeldKeys {
    bool forward = false, jump = false, sink = false;
    bool backward = false, turnLeft = false, turnRight = false, strafeLeft = false, strafeRight = false, walk = false;

    // The key a --keys name stands for (parseKeyScript accepts only these); nullptr for another name.
    bool* named(std::string_view name);
};
// `live` false (--no-input): only `held` counts, the keyboard and mouse are not read.
world::PlayerInput playerInput(SDL_Window* window, HeldKeys held, float wheel, bool live = true);

// The free camera: WASD/QE fly, right mouse looks, Shift is fast.
void updateFreeCamera(world::Camera& camera, float dt, SDL_Window* window, bool live = true);

} // namespace ow::app
