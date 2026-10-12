#include "ow/object/object_manager.hpp"

#include "ow/core/log.hpp"
#include "ow/net/update_fields.hpp"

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
    for (const auto& [index, value] : values) {
        if (index >= m_fields.size()) {
            log::warn("object {:#x}: field {:#x} beyond {} fields of type {}", m_guid, index, m_fields.size(),
                      std::to_underlying(m_type));
            continue;
        }
        m_fields[index] = value;
    }
}

void Object::applyMovement(const net::MovementBlock& block) {
    if (block.movement) {
        m_movement = block.movement;
        m_position = block.movement->position;
        m_orientation = block.movement->orientation;
    } else if (block.position) {
        m_position = *block.position;
        m_orientation = block.orientation;
    }
}

void Object::applyMovement(const net::MovementInfo& movement, std::uint32_t now) {
    m_movement = movement;
    m_position = movement.position;
    m_orientation = movement.orientation;
    net::MovePacket p;
    p.guid = m_guid;
    p.movement = movement;
    m_interpolator.update(p, now);
}

net::Vec3 Object::estimatedPosition(std::uint32_t now) const {
    if (m_interpolator.updates() >= 2) return m_interpolator.at(now).position;
    return m_position;
}

bool ObjectManager::applyMove(std::uint64_t guid, const net::MovementInfo& movement, std::uint32_t now) {
    Object* obj = find(guid);
    if (!obj) {
        ++m_stats.unknownGuid;
        return false;
    }
    obj->applyMovement(movement, now);
    ++m_stats.moved;
    return true;
}

bool ObjectManager::applyMonsterMove(std::uint64_t guid, const net::MovementInfo& movement,
                                    std::array<float, 9> speeds, std::optional<net::SplineInfo> spline,
                                    std::uint32_t now) {
    Object* obj = find(guid);
    if (!obj) {
        ++m_stats.unknownGuid;
        return false;
    }
    // Splines are only used for units, which are the only objects the server sends them for.
    (void)speeds;
    (void)spline;
    obj->applyMovement(movement, now);
    ++m_stats.moved;
    return true;
}

void ObjectManager::apply(const net::UpdateBlock& block) {
    using net::UpdateType;
    switch (block.type) {
    case UpdateType::CreateObject:
    case UpdateType::CreateObject2: {
        auto& slot = m_objects[block.guid];
        // A re-create replaces the object (the server re-sends it after e.g. a teleport).
        slot = std::make_unique<Object>(block.guid, block.objectType);
        if (block.movement) {
            slot->applyMovement(*block.movement);
            if (block.movement->updateFlags & net::update_flag::Self) m_activePlayer = block.guid;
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
        if (auto* o = find(block.guid); o && block.movement) {
            o->applyMovement(*block.movement);
            ++m_stats.moved;
        } else {
            ++m_stats.unknownGuid;
        }
        break;
    case UpdateType::OutOfRange:
        for (auto guid : block.guids) destroy(guid);
        break;
    case UpdateType::NearObjects:
        break; // the objects follow as create blocks
    }
}

void ObjectManager::destroy(std::uint64_t guid) {
    if (m_objects.erase(guid)) ++m_stats.destroyed;
}

Object* ObjectManager::find(std::uint64_t guid) {
    auto it = m_objects.find(guid);
    return it == m_objects.end() ? nullptr : it->second.get();
}

const Object* ObjectManager::find(std::uint64_t guid) const {
    auto it = m_objects.find(guid);
    return it == m_objects.end() ? nullptr : it->second.get();
}

} // namespace ow::object
