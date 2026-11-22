#include "ow/object/object_manager.hpp"

#include "ow/core/log.hpp"
#include "ow/net/update_fields.hpp"

#include <algorithm>
#include <cmath>

namespace ow::object {

std::uint16_t fieldCount(ObjectTypeId type) {
    namespace uf = net::uf;
    switch (type) {
    case ObjectTypeId::Object: return uf::OBJECT_END;
    case ObjectTypeId::Item: return uf::ITEM_END;
    case ObjectTypeId::Container: return uf::CONTAINER_END;
    case ObjectTypeId::Unit: return uf::UNIT_END;
    case ObjectTypeId::Player: return uf::PLAYER_END;
    case ObjectTypeId::GameObject: return uf::GAMEOBJECT_END;
    case ObjectTypeId::DynamicObject: return uf::DYNAMICOBJECT_END;
    case ObjectTypeId::Corpse: return uf::CORPSE_END;
    }
    return uf::OBJECT_END;
}

Object::Object(std::uint64_t guid, ObjectTypeId type) : m_guid(guid), m_type(type), m_fields(fieldCount(type), 0) {}

void Object::applyValues(const net::ValuesUpdate& values) {
    ++m_valuesVersion;
    for (const auto& [index, value] : values) {
        if (index >= m_fields.size()) {
            log::warn("object {:#x}: field {:#x} beyond {} fields of type {}", m_guid, index, m_fields.size(),
                      std::to_underlying(m_type));
            continue;
        }
        m_fields[index] = value;
    }
}

void Object::setField(std::uint16_t index, std::uint32_t value) {
    if (index >= m_fields.size()) {
        log::warn("object {:#x}: field {:#x} beyond {} fields of type {}", m_guid, index, m_fields.size(),
                  std::to_underlying(m_type));
        return;
    }
    if (m_fields[index] == value) {
        return;
    }
    m_fields[index] = value;
    ++m_valuesVersion;
}

void Object::applyMovement(const net::MovementBlock& block, std::uint32_t now) {
    if (block.transportTime) {
        m_transportTimeBase = static_cast<std::int32_t>(*block.transportTime - now);
    }
    if (block.rotation) {
        m_rotation = net::unpackRotation(*block.rotation);
    }
    if (block.movement) {
        m_speeds = block.speeds;
        applyMovement(*block.movement, now);
        // A LIVING block may carry the spline the unit is following right now.
        if (block.spline && block.spline->points.size() >= 2 && block.spline->duration > block.spline->timePassed) {
            // The block carries the whole spline (start included) and how far along it is.
            net::MonsterMove move;
            move.guid = m_guid;
            move.start = block.spline->points.front();
            move.flags = block.spline->flags;
            move.duration = block.spline->duration;
            move.path = block.spline->points;
            m_spline = std::move(move);
            m_splineStart = now - block.spline->timePassed;
        }
    } else if (block.position) {
        m_position = *block.position;
        m_orientation = block.orientation;
        m_movementTime = now;
    }
}

void Object::applyMovement(const net::MovementInfo& movement, std::uint32_t now) {
    m_movement = movement;
    m_vehicleSeat = movement.transport && movement.transport->guid != 0
                        ? std::optional<VehicleSeatState>{VehicleSeatState{
                              .vehicle = movement.transport->guid,
                              .seat = movement.transport->seat,
                          }}
                        : std::nullopt;
    m_movementTime = now;
    m_position = movement.position;
    m_orientation = movement.orientation;
    m_spline.reset();
}

void Object::applySplineMoveState(std::uint32_t opcode) {
    if (!m_movement) {
        // A unit the server never sent a movement block for: the flags are still its movement state,
        // built from where the object stands (as the client's CMovement always exists).
        net::MovementInfo m;
        m.position = m_position;
        m.orientation = m_orientation;
        m_movement = m;
    }
    m_movement->flags = net::splineMoveFlags(opcode, m_movement->flags, m_movement->flags2);
}

void Object::applyMonsterMove(const net::MonsterMove& move, std::uint32_t now) {
    m_position = move.start;
    m_vehicleSeat = move.transport && *move.transport != 0 ? std::optional<VehicleSeatState>{VehicleSeatState{
                                                                 .vehicle = *move.transport,
                                                                 .seat = move.seat,
                                                             }}
                                                           : std::nullopt;
    m_movementTime = now;
    if (m_movement) {
        m_movement->position = move.start;
        m_movement->flags &= ~(net::movement_flag::MoveMask | net::movement_flag::TurnMask);
    }
    if (move.type == net::MonsterMoveType::Stop || move.path.size() < 2) {
        m_spline.reset();
    } else {
        m_spline = move;
        m_splineStart = now;
    }
    if (move.facingAngle) {
        m_orientation = *move.facingAngle;
    }
}

namespace {

// Milliseconds from `then` to `now` on the client clock, 0 when `now` is earlier (a caller with a stale clock):
// read as signed, so a time just before `then` does not wrap to ~49 days, and the clock's own wrap still works.
std::uint32_t elapsedSince(std::uint32_t now, std::uint32_t then) {
    const auto d = static_cast<std::int32_t>(now - then);
    return d > 0 ? static_cast<std::uint32_t>(d) : 0;
}

} // namespace

Object::Estimate Object::estimate(std::uint32_t now) const {
    using namespace net::movement_flag;
    Estimate e{.position = m_position, .orientation = m_orientation};
    if (m_spline) {
        const auto at = net::evaluatePath(*m_spline, elapsedSince(now, m_splineStart));
        e.position = at.position;
        e.moving = !at.finished;
        e.walking = ((m_spline->flags & net::spline_flag::Flying) == 0u) && m_spline->duration > 0 &&
                    [&] { // slower than half the run speed: the server sent a walk
                        float length = 0;
                        for (std::size_t i = 1; i < m_spline->path.size(); ++i) {
                            const auto& a = m_spline->path[i - 1];
                            const auto& b = m_spline->path[i];
                            length += std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
                        }
                        return length / (static_cast<float>(m_spline->duration) / 1000.0f) < m_speeds.run * 0.6f;
                    }();
        if (m_spline->facingAngle && at.finished) {
            e.orientation = *m_spline->facingAngle;
        } else if (e.moving || !m_spline->facingAngle) {
            e.orientation = at.facing;
        }
        return e;
    }
    if (!m_movement) {
        return e;
    }
    const auto flags = m_movement->flags;
    e.flags = flags;
    const float dt = static_cast<float>(std::min(elapsedSince(now, m_movementTime), kMaxExtrapolationMs)) / 1000.0f;
    if ((flags & TurnMask) != 0u) {
        e.orientation += (((flags & TurnLeft) != 0u) ? 1.0f : -1.0f) * m_speeds.turnRate * dt;
    }
    if (((flags & MoveMask) == 0u) || ((flags & Root) != 0u)) {
        return e;
    }
    // Direction relative to the facing: forward +x, strafe left +y (as the player controller).
    // +1 for the positive flag, else -1 for the negative one, else 0.
    const auto axis = [flags](std::uint32_t positive, std::uint32_t negative) {
        if ((flags & positive) != 0u) {
            return 1.0f;
        }
        return (flags & negative) != 0u ? -1.0f : 0.0f;
    };
    float fwd = axis(Forward, Backward);
    float side = axis(StrafeLeft, StrafeRight);
    const float len = std::hypot(fwd, side);
    fwd /= len;
    side /= len;
    const bool swimming = (flags & Swimming) != 0;
    float speed = swimming ? m_speeds.swim : m_speeds.run;
    if ((flags & Walking) != 0u) {
        speed = m_speeds.walk;
    }
    if ((flags & Backward) != 0u) {
        speed = swimming ? m_speeds.swimBack : m_speeds.runBack;
    }
    // Use the facing at the start of the interval (turning while moving curves slightly; ignored).
    const float c = std::cos(m_orientation);
    const float s = std::sin(m_orientation);
    e.position.x += (c * fwd - s * side) * speed * dt;
    e.position.y += (s * fwd + c * side) * speed * dt;
    e.moving = true;
    e.backward = (flags & Backward) != 0;
    e.walking = (flags & Walking) != 0;
    return e;
}

bool ObjectManager::applyMove(std::uint64_t guid, const net::MovementInfo& movement, std::uint32_t now) {
    Object* obj = find(guid);
    if (obj == nullptr) {
        ++m_stats.unknownGuid;
        return false;
    }
    obj->applyMovement(movement, now);
    ++m_stats.moved;
    return true;
}

bool ObjectManager::applyMonsterMove(const net::MonsterMove& move, std::uint32_t now) {
    Object* obj = find(move.guid);
    if (obj == nullptr) {
        ++m_stats.unknownGuid;
        return false;
    }
    obj->applyMonsterMove(move, now);
    ++m_stats.moved;
    return true;
}

void ObjectManager::apply(const net::UpdateBlock& block, std::uint32_t now) {
    using net::UpdateType;
    switch (block.type) {
    case UpdateType::CreateObject:
    case UpdateType::CreateObject2: {
        auto& slot = m_objects[block.guid];
        // A re-create replaces the object (the server re-sends it after e.g. a teleport).
        slot = std::make_unique<Object>(block.guid, block.objectType);
        if (block.movement) {
            slot->applyMovement(*block.movement, now);
            if ((block.movement->updateFlags & net::update_flag::Self) != 0) {
                m_activePlayer = block.guid;
            }
        }
        slot->applyValues(block.values);
        ++m_stats.created;
        break;
    }
    case UpdateType::Values:
        if (auto* o = find(block.guid)) {
            o->applyValues(block.values);
            ++m_stats.updated;
        } else {
            ++m_stats.unknownGuid;
        }
        break;
    case UpdateType::Movement:
        if (auto* o = find(block.guid); (o != nullptr) && block.movement) {
            o->applyMovement(*block.movement, now);
            ++m_stats.moved;
        } else {
            ++m_stats.unknownGuid;
        }
        break;
    case UpdateType::OutOfRange:
        for (auto const guid : block.guids) {
            destroy(guid);
        }
        break;
    case UpdateType::NearObjects: break; // the objects follow as create blocks
    }
}

void ObjectManager::destroy(std::uint64_t guid) {
    if (m_objects.erase(guid) != 0u) {
        ++m_stats.destroyed;
    }
}

Object* ObjectManager::find(std::uint64_t guid) {
    auto const it = m_objects.find(guid);
    return it == m_objects.end() ? nullptr : it->second.get();
}

const Object* ObjectManager::find(std::uint64_t guid) const {
    auto const it = m_objects.find(guid);
    return it == m_objects.end() ? nullptr : it->second.get();
}

} // namespace ow::object
