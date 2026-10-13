#pragma once

// Keyboard and mouse: the player's input in player mode, the free camera otherwise.

#include "ow/world/camera.hpp"
#include "ow/world/player.hpp"

struct SDL_Window;

namespace ow::app {

// W/S forward/back, A/D turn (strafe while steering), Q/E strafe, Space jump, / walk, left drag
// orbits the camera, right drag steers (both buttons run), wheel zooms. --autorun/--autojump hold
// the keys for automated tests.
world::PlayerInput playerInput(SDL_Window* window, bool autorun, bool autojump, float wheel);

// The free camera: WASD/QE fly, right mouse looks, Shift is fast.
void updateFreeCamera(world::Camera& camera, float dt, SDL_Window* window);

} // namespace ow::app
