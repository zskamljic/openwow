#include "ow/app/saved_camera.hpp"

#include <algorithm>
#include <format>
#include <numbers>

namespace ow::app {

namespace {

constexpr float kMaxSavedDistance = 50.0f; // orig: 0x00A1E2FC

} // namespace

void applySavedCamera(const core::CVarRegistry& cvars, world::PlayerController& player) {
    if (const auto distance = cvars.getFloat("cameraSavedDistance")) {
        player.setCameraDistance(std::clamp(*distance, 0.0f, kMaxSavedDistance));
    }
    // The client's pitch looks down when positive (camera +0x120), ours up.
    if (const auto pitch = cvars.getFloat("cameraSavedPitch")) {
        player.setCameraPitch(-*pitch * std::numbers::pi_v<float> / 180.0f); // orig: x 0x009E2B40 (pi/180)
    }
}

void saveCamera(core::CVarRegistry& cvars, const world::PlayerController& player) {
    // orig: VsnprintfBuf("%f") into ConsoleVar_ApplyValue: the wanted distance (+0x1E8) and pitch (+0x230) x 180/pi.
    cvars.set("cameraSavedDistance", std::format("{:f}", player.cameraDistance()));
    cvars.set("cameraSavedPitch", std::format("{:f}", -player.cameraPitch() * 180.0f / std::numbers::pi_v<float>));
}

} // namespace ow::app
