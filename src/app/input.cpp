#include "ow/app/input.hpp"
#include "ow/app/game_ui.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <span>
#include <utility>

namespace ow::app {

bool* HeldKeys::named(std::string_view name) {
    static constexpr auto kKeys = std::to_array<std::pair<std::string_view, bool HeldKeys::*>>({
        {"forward", &HeldKeys::forward},
        {"backward", &HeldKeys::backward},
        {"turnleft", &HeldKeys::turnLeft},
        {"turnright", &HeldKeys::turnRight},
        {"strafeleft", &HeldKeys::strafeLeft},
        {"straferight", &HeldKeys::strafeRight},
        {"jump", &HeldKeys::jump},
        {"sink", &HeldKeys::sink},
        {"walk", &HeldKeys::walk},
    });
    for (const auto& [key, member] : kKeys) {
        if (key == name) {
            return &(this->*member);
        }
    }
    return nullptr;
}

world::PlayerInput playerInput(SDL_Window* window, HeldKeys held, float wheel, bool live, const GameUi* frames) {
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    if (live) {
        int count = 0;
        const std::span<const bool> state(SDL_GetKeyboardState(&count), static_cast<std::size_t>(count));
        for (std::size_t key = 0; key < keys.size() && key < state.size(); ++key) {
            keys[key] = state[key] && (frames == nullptr || !frames->holdsKey(key));
        }
    }
    world::PlayerInput in;
    in.forward = keys[SDL_SCANCODE_W] || held.forward;
    in.backward = keys[SDL_SCANCODE_S] || held.backward;
    in.turnLeft = keys[SDL_SCANCODE_A] || held.turnLeft;
    in.turnRight = keys[SDL_SCANCODE_D] || held.turnRight;
    in.strafeLeft = keys[SDL_SCANCODE_Q] || held.strafeLeft;
    in.strafeRight = keys[SDL_SCANCODE_E] || held.strafeRight;
    in.jump = keys[SDL_SCANCODE_SPACE] || held.jump;
    // Swimming down: the client uses the crouch key, so Ctrl and C (its other bound) do, and X, which
    // sits on land (SitStandOrDescendStart, Hud).
    in.sink = keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL] || keys[SDL_SCANCODE_C] || keys[SDL_SCANCODE_X] ||
              held.sink;
    in.walk = keys[SDL_SCANCODE_SLASH] || keys[SDL_SCANCODE_KP_DIVIDE] || held.walk;
    float mx = 0, my = 0;
    const auto buttons = (live ? SDL_GetRelativeMouseState(&mx, &my) : SDL_MouseButtonFlags{0}) &
                         ~(frames != nullptr ? frames->heldButtons() : SDL_MouseButtonFlags{0});
    const bool dragging = (buttons & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK)) != 0;
    SDL_SetWindowRelativeMouseMode(window, dragging);
    in.steer = (buttons & SDL_BUTTON_RMASK) != 0;
    if (in.steer && ((buttons & SDL_BUTTON_LMASK) != 0)) {
        in.forward = true; // both buttons: run
    }
    if (dragging) {
        in.lookX = mx;
        in.lookY = my;
    }
    in.zoom = wheel;
    return in;
}

void updateFreeCamera(world::Camera& cam, float dt, SDL_Window* window, bool live) {
    if (!live) {
        return; // --no-input: the camera stays where the command line put it (--fly still moves it)
    }
    const bool* keys = SDL_GetKeyboardState(nullptr);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic) SDL's key table is indexed like the lines below
    float const speed = keys[SDL_SCANCODE_LSHIFT] ? 120.0f : 25.0f;
    const glm::vec3 fwd = cam.forward(), right = cam.right();
    glm::vec3 move(0.0f);
    if (keys[SDL_SCANCODE_W]) move += fwd;
    if (keys[SDL_SCANCODE_S]) move -= fwd;
    if (keys[SDL_SCANCODE_D]) move += right;
    if (keys[SDL_SCANCODE_A]) move -= right;
    if (keys[SDL_SCANCODE_E]) move.z += 1.0f;
    if (keys[SDL_SCANCODE_Q]) move.z -= 1.0f;
    cam.position += glm::dvec3(move * speed * dt);

    float mx = 0, my = 0;
    const auto buttons = SDL_GetRelativeMouseState(&mx, &my);
    const bool looking = (buttons & SDL_BUTTON_RMASK) != 0;
    SDL_SetWindowRelativeMouseMode(window, looking);
    if (looking) {
        cam.yaw -= mx * 0.003f;
        cam.pitch = glm::clamp(cam.pitch - my * 0.003f, -1.5f, 1.5f);
    }
}

} // namespace ow::app
