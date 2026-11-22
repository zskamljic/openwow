#pragma once

// Passenger placement on a vehicle seat. The client maps VehicleSeat.dbc's attachment id through a
// 22-entry attachment-id table (DAT_00A2D3F0), then builds a seat-local matrix from the seat's passenger yaw,
// pitch and roll (FUN_007490F0 0x007490F0). These are the pure parts of that calculation; the M2
// renderer applies the result to the existing parent/child attachment path (docs/re/vehicles.md).

#include <array>
#include <cstdint>
#include <optional>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace ow::world {

// DAT_00A2D3F0, 22 dwords read at 0x007493E8 and 0x0074ABF8. This maps VehicleSeat +8 to the M2
// attachment id on the vehicle model (it is not a bone index). An id outside the table maps to -1 in
// the client and has no vehicle attachment pose.
inline constexpr std::array<std::uint32_t, 22> kVehicleSeatAttachmentIds{
    0x14, 0x22, 0x13, 0x15, 0x16, 0x11, 0x17, 0x18, 0x19, 0x0F, 0x10,
    0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x00,
};

[[nodiscard]] constexpr std::optional<std::uint32_t> vehicleSeatAttachmentId(std::uint32_t attachmentId) noexcept {
    if (attachmentId >= kVehicleSeatAttachmentIds.size()) {
        return std::nullopt;
    }
    return kVehicleSeatAttachmentIds[attachmentId];
}

// VehicleSeat.dbc flags used by the placement and animation code (FUN_00748400 0x00748400,
// FUN_00747B20 0x00747B20, FUN_007485B0 0x007485B0 and the seat flag reads there).
inline constexpr std::uint32_t kSeatFlagLowerEnterAnim = 0x00000001;
inline constexpr std::uint32_t kSeatFlagLowerRideAnim = 0x00000002;
inline constexpr std::uint32_t kSeatFlagUpperRideAnim = 0x00000004;
inline constexpr std::uint32_t kSeatFlagExitOnVoluntaryExit = 0x00000008;
inline constexpr std::uint32_t kSeatFlagHidePassenger = 0x00000200;
inline constexpr std::uint32_t kSeatFlagHasVehicleRideAnim = 0x00008000;
inline constexpr std::uint32_t kSeatFlagMirrorVehicleAnim = 0x00010000;

// The passenger-record flags the animation helpers test (packet state at passenger +0x10).
inline constexpr std::uint32_t kPassengerFlagUseLoopAnim = 0x00000002;
inline constexpr std::uint32_t kPassengerFlagUseUpperLoopAnim = 0x00000004;
inline constexpr std::uint32_t kPassengerFlagAnimatedScale = 0x00001000;
inline constexpr std::uint32_t kPassengerFlagHidden = 0x00000200;

// 0x1FA is CGUnit_C_ChooseAnimation's "no animation" (docs/re/stand-state.md); DBC columns can also
// be -1 (0xFFFFFFFF). Both mean there is nothing to play.
[[nodiscard]] constexpr std::optional<std::uint16_t> seatAnimationId(std::uint32_t id) noexcept {
    if (id == 0xFFFFFFFF || id == 0x1FA || id > 0xFFFF) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>(id);
}

// The DBC columns that decide which of the seat's animations a passenger plays. Byte offsets in
// db::schema::VehicleSeat (wowdev: DB/VehicleSeat, checked against 0x00747B20).
struct VehicleSeatAnimations {
    std::uint32_t enterStart = 0xFFFFFFFF;
    std::uint32_t enterLoop = 0xFFFFFFFF;
    std::uint32_t rideStart = 0xFFFFFFFF;
    std::uint32_t rideLoop = 0xFFFFFFFF;
    std::uint32_t rideUpperStart = 0xFFFFFFFF;
    std::uint32_t rideUpperLoop = 0xFFFFFFFF;
    std::uint32_t exitStart = 0xFFFFFFFF;
    std::uint32_t exitLoop = 0xFFFFFFFF;
    std::uint32_t exitEnd = 0xFFFFFFFF;
};

enum class VehicleSeatPhase : std::uint8_t { Enter, Ride, Exit };

// FUN_00747B20 0x00747B20 (enter/ride/exit columns) and FUN_007485B0 0x007485B0 (the additional
// upper-body ride animation). The client asks for an animation only when the seat's flag allows that
// column; 0x0074B9C0 then plays it with CGUnit_C_PlayAnimation(animation, 1).
[[nodiscard]] constexpr std::optional<std::uint16_t>
vehicleSeatAnimation(VehicleSeatPhase phase, std::uint32_t seatFlags, std::uint32_t passengerFlags,
                     const VehicleSeatAnimations& animations) noexcept {
    switch (phase) {
    case VehicleSeatPhase::Enter:
        if ((seatFlags & kSeatFlagLowerEnterAnim) == 0) {
            return std::nullopt;
        }
        return seatAnimationId((passengerFlags & kPassengerFlagUseLoopAnim) != 0 ? animations.enterLoop
                                                                                 : animations.enterStart);
    case VehicleSeatPhase::Ride:
        if ((seatFlags & kSeatFlagLowerRideAnim) == 0) {
            return std::nullopt;
        }
        return seatAnimationId((passengerFlags & kPassengerFlagUseLoopAnim) != 0 ? animations.rideLoop
                                                                                 : animations.rideStart);
    case VehicleSeatPhase::Exit:
        // FUN_0074BB60 0x0074BB60: exit columns are used only with 0x8000, and the voluntary-exit flag
        // 0x8 can only add to it, never replace it.
        if ((seatFlags & kSeatFlagHasVehicleRideAnim) == 0 ||
            ((seatFlags & kSeatFlagExitOnVoluntaryExit) != 0 && (seatFlags & 0x8008) != 0x8008)) {
            return std::nullopt;
        }
        return seatAnimationId((passengerFlags & kPassengerFlagUseLoopAnim) != 0 ? animations.exitLoop
                                                                                 : animations.exitStart);
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::optional<std::uint16_t>
vehicleSeatUpperAnimation(std::uint32_t seatFlags, std::uint32_t passengerFlags,
                          const VehicleSeatAnimations& animations) noexcept {
    if ((seatFlags & kSeatFlagUpperRideAnim) == 0) {
        return std::nullopt;
    }
    return seatAnimationId((passengerFlags & kPassengerFlagUseUpperLoopAnim) != 0 ? animations.rideUpperLoop
                                                                                  : animations.rideUpperStart);
}

// What the app reads from the seat DBC row and hands to the renderer. The renderer needs no DBC or
// session state: a passenger hangs on its parent's posed bone in the same frame as its item models.
struct VehicleSeatPose {
    std::uint32_t vehicleAttachmentId = 0;              // VehicleSeat +0x8, through vehicleSeatAttachmentId()
    std::optional<std::uint32_t> passengerAttachmentId; // VehicleSeat +0x80
    glm::vec3 offset{0.0f};                             // VehicleSeat +0xC/+0x10/+0x14
    float yaw = 0.0f;                                   // +0x74, passenger yaw relative to the vehicle
    float pitch = 0.0f;                                 // +0x78
    float roll = 0.0f;                                  // +0x7C
    std::uint32_t flags = 0;                            // +0x4
};

// 0x007490F0 builds Rz(facing - seatYaw), then Rx(seatRoll) and Ry(seatPitch) by right multiplication;
// the parent's transform already holds the vehicle's facing, so the seat-local part is Rz(-yaw).
[[nodiscard]] inline glm::mat4 vehicleSeatRotation(const VehicleSeatPose& pose) {
    // The client starts at identity and right-multiplies Rz, then Rx(roll), then Ry(pitch)
    // (0x007490F0); multiply them here in that same order.
    return glm::rotate(glm::mat4(1.0f), -pose.yaw, glm::vec3(0.0f, 0.0f, 1.0f)) *
           glm::rotate(glm::mat4(1.0f), pose.roll, glm::vec3(1.0f, 0.0f, 0.0f)) *
           glm::rotate(glm::mat4(1.0f), pose.pitch, glm::vec3(0.0f, 1.0f, 0.0f));
}

// 0x00748400 sets flags 0x20|0x40 and stores the negated position of the passenger model's
// passengerAttachmentId; without that attachment it clears 0x40 and stores a zero offset. With both
// flags 0x007490F0 rotates that offset through the seat frame before adding the seat's own offset.
[[nodiscard]] inline glm::vec3 vehicleSeatOffset(const VehicleSeatPose& pose,
                                                 const std::optional<glm::vec3>& passengerAttachmentPosition) {
    const glm::vec3 align = passengerAttachmentPosition
                                ? glm::vec3(vehicleSeatRotation(pose) * glm::vec4(-*passengerAttachmentPosition, 1.0f))
                                : glm::vec3(0.0f);
    return pose.offset + align;
}

} // namespace ow::world
