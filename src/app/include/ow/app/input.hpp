#pragma once

// Keyboard and mouse: the player's input in player mode, the free camera otherwise.

#include "ow/world/camera.hpp"
#include "ow/world/player.hpp"

#include <string_view>

struct SDL_Window;

namespace ow::app {

class GameUi;

// W/S forward/back, A/D turn (strafe while steering), Q/E strafe, Space jump, / walk, left drag
// orbits the camera, right drag steers (both buttons run), wheel zooms, Ctrl/C swims down.
// A test script's hold()/unhold() hold the keys for automated tests (test_script.hpp).
// Keys held by automation (a test script), on top of the keyboard's.
struct HeldKeys {
    bool forward = false, jump = false, sink = false;
    bool backward = false, turnLeft = false, turnRight = false, strafeLeft = false, strafeRight = false, walk = false;

    // The key a test script's hold() name stands for (TestScript accepts only these); nullptr for another name.
    bool* named(std::string_view name);
};
// `live` false (Options::noInput): only `held` counts, the keyboard and mouse are not read. `frames` (FrameXML, may be
// null): the movement keys are its bindings' (the input control MoveForwardStart and the others set, T-0341), and
// the buttons it holds are not the world's (GameUi::heldButtons); without it the keys are read directly (WASD).
world::PlayerInput playerInput(SDL_Window* window, HeldKeys held, float wheel, bool live = true,
                               GameUi* frames = nullptr);

// The free camera: WASD/QE fly, right mouse looks, Shift is fast.
void updateFreeCamera(world::Camera& camera, float dt, SDL_Window* window, bool live = true);

} // namespace ow::app
