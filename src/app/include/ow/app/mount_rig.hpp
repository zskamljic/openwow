#pragma once

// A unit on its mount (T-0517, docs/re/mounts.md).
//
// The client gives a mounted unit a second model (orig: 0x0073D5D0, from UNIT_FIELD_MOUNTDISPLAYID's callback
// 0x007419C0 -> 0x00740450): the mount's CreatureDisplayInfo model becomes the unit's model (CGObject_C_SetModel,
// +0x98C), the unit's own model hangs on the mount's attachment 0 as the rider, scaled by 1 / CreatureModelScale in
// the mount's frame (0x004E26F0) so it keeps its size, and the unit's animations go to the mount while the rider
// plays its mounted animation (+0xB7C, 91 Mount; CGUnit_C_PlayAnimation 0x007385C0). MountRig keeps that second model
// beside the unit's own: what the scene places for the unit goes to the mount once it is loaded.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>

namespace ow::world {
class World;
}

namespace ow::app {

// AnimationData.dbc 91 "Mount": the rider's animation (orig: the unit's +0xB7C, 0x5B from CGUnit_C_Ctor @ 0x0073F660
// and CGUnit_C_OnAuraRemoved 0x0071E9F4; an aura's own one from CGUnit_C_OnAuraApplied 0x00724ACF is not read yet).
inline constexpr std::uint16_t kRiderAnimation = 91;
// The name attachments (orig: CGUnit_C_GetNamePosition 0x0071FEF0 on the unit's own model, +0xB4): 0x1D while it
// rides (+0x9C0 > 0), when the model has one; 0x12 otherwise.
inline constexpr std::uint32_t kRiderNameAttachment = 0x1D;
inline constexpr std::uint32_t kNameAttachment = 0x12;

class MountRig {
public:
    // The unit's mount display (Session::mountDisplay): a change drops the old mount, taking the rider off first, and
    // asks for the new one's model (a creature look of that display); 0 takes it off.
    void setDisplay(world::World& world, std::uint32_t display, std::uint32_t rider);
    // The mount's model once loaded (0: none, or still loading). Call once a frame before place().
    std::uint32_t update(world::World& world);
    [[nodiscard]] std::uint32_t display() const { return m_display; }
    [[nodiscard]] std::uint32_t unit() const { return m_unit; }

    // The unit's pose on the mount: the mount stands where the unit is, at the unit's scale times its own, and plays
    // `animation`; `rider` (drawn at `riderScale`) rides it and plays kRiderAnimation. False without a loaded mount:
    // the caller places the rider itself.
    bool place(world::World& world, std::uint32_t rider, float riderScale, const glm::dvec3& position,
               const glm::quat& rotation, float objectScale, std::uint16_t animation, bool loop);
    // How much higher the camera's pivot goes for the rider on its mount (orig: 0x00604E00, the camera's heights from
    // its target, for a unit with a mount model): the rider's top over the Mount animation instead of Stand (both
    // sequence bounds, times `riderScale`), plus the mount's attachment 0 height times its scale. 0 without a loaded
    // mount or the data.
    [[nodiscard]] float cameraLift(const world::World& world, std::uint32_t rider, float riderScale) const;
    // The rider's animation was set by someone else (it was off the mount or its model is new): set it again.
    void riderChanged() { m_riderAnimation = 0xFFFF; }
    // Drops the mount, the rider taken off first (removing the mount would remove what hangs on it).
    void clear(world::World& world, std::uint32_t rider);

private:
    std::uint32_t m_display = 0; // the CreatureDisplayInfo id asked for
    std::uint32_t m_ticket = 0;  // World::requestUnit while it loads
    std::uint32_t m_unit = 0;    // the loaded mount
    float m_scale = 1.0f;        // its look scale (CharacterLook::scale)
    std::uint16_t m_animation = 0xFFFF, m_riderAnimation = 0xFFFF;
    std::uint32_t m_rider = 0; // the unit last seated on it
};

} // namespace ow::app
