#include "ow/app/mount_rig.hpp"

#include "ow/app/look.hpp"
#include "ow/core/log.hpp"
#include "ow/world/world.hpp"

namespace ow::app {

void MountRig::setDisplay(world::World& world, std::uint32_t display, std::uint32_t rider) {
    if (display == m_display) {
        return;
    }
    clear(world, rider);
    m_display = display;
    if (display == 0 || world.characters() == nullptr) {
        return;
    }
    // orig: 0x0073D5D0 reads CreatureDisplayInfo -> CreatureModelData's model and the display's textures, as a
    // creature's own model is built: the same look here.
    Look look;
    look.kind = Look::Kind::Creature;
    look.displayId = display;
    auto resolved = LookResolver::resolve(look, *world.characters());
    if (!resolved) {
        log::debug("mount {}: {}", display, resolved.error());
        return;
    }
    m_scale = resolved->scale > 0.0f ? resolved->scale : 1.0f;
    log::debug("mount {}: {} at scale {}", display, resolved->model, m_scale);
    m_ticket = world.requestUnit(std::move(*resolved));
}

std::uint32_t MountRig::update(world::World& world) {
    if (m_ticket != 0) {
        if (const auto unit = world.takeUnit(m_ticket)) {
            m_ticket = 0;
            m_unit = *unit;
            m_animation = 0xFFFF;
            m_riderAnimation = 0xFFFF;
        }
    }
    return m_unit;
}

bool MountRig::place(world::World& world, std::uint32_t rider, float riderScale, const glm::dvec3& position,
                     const glm::quat& rotation, float objectScale, std::uint16_t animation, bool loop) {
    if (m_unit == 0 || rider == 0) {
        return false;
    }
    world.setUnitTransform(m_unit, position, rotation, objectScale * m_scale);
    world.linkMapEntity(m_unit);
    if (rider != m_rider) {
        m_rider = rider;
        m_riderAnimation = 0xFFFF;
        world.setUnitNameAttachment(rider, kRiderNameAttachment);
    }
    world.setUnitRider(m_unit, rider, riderScale / m_scale);
    if (animation != m_animation) {
        world.setUnitAnimation(m_unit, animation, loop);
        m_animation = animation;
    }
    if (m_riderAnimation != kRiderAnimation) {
        world.setUnitAnimation(rider, kRiderAnimation, true);
        m_riderAnimation = kRiderAnimation;
    }
    return true;
}

float MountRig::cameraLift(const world::World& world, std::uint32_t rider, float riderScale) const {
    if (m_unit == 0 || rider == 0) {
        return 0.0f;
    }
    const auto saddle = world.unitAttachmentBind(m_unit, 0);
    const auto stand = world.unitSequenceTop(rider, 0);
    const auto mounted = world.unitSequenceTop(rider, kRiderAnimation);
    if (!saddle) {
        return 0.0f;
    }
    const float lower = stand && mounted ? (*stand - *mounted) * riderScale : 0.0f;
    return saddle->z * m_scale - lower;
}

void MountRig::clear(world::World& world, std::uint32_t rider) {
    if (m_ticket != 0) {
        world.cancelUnit(m_ticket);
        m_ticket = 0;
    }
    if (m_unit != 0) {
        if (rider != 0) {
            world.clearUnitVehicleSeat(rider); // orig: 0x0073D940 puts the rider back in the mount's place
            world.setUnitNameAttachment(rider, kNameAttachment);
        }
        world.removeUnit(m_unit);
        m_unit = 0;
    }
    m_display = 0;
    m_rider = 0;
    m_animation = 0xFFFF;
    m_riderAnimation = 0xFFFF;
}

} // namespace ow::app
