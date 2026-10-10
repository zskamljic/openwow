#pragma once

// Client-side object store fed by SMSG_UPDATE_OBJECT. Original counterpart: ClntObjMgr
// and the CGObject_C hierarchy. This is the headless core; rendering and gameplay
// systems will observe it.

#include "ow/net/update_object.hpp"

#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace ow::object {

using net::ObjectTypeId;

class Object {
public:
    Object(std::uint64_t guid, ObjectTypeId type);

    std::uint64_t guid() const { return m_guid; }
    ObjectTypeId type() const { return m_type; }

    std::uint32_t u32(std::uint16_t index) const { return index < m_fields.size() ? m_fields[index] : 0; }
    float f32(std::uint16_t index) const {
        const auto v = u32(index);
        float f;
        std::memcpy(&f, &v, sizeof f);
        return f;
    }
    std::uint64_t u64(std::uint16_t index) const {
        return u32(index) | (static_cast<std::uint64_t>(u32(static_cast<std::uint16_t>(index + 1))) << 32);
    }
    std::uint8_t byte(std::uint16_t index, int which) const {
        return static_cast<std::uint8_t>(u32(index) >> (8 * which));
    }
    std::span<const std::uint32_t> fields() const { return m_fields; }

    // Last known movement state (create/movement blocks).
    const net::Vec3& position() const { return m_position; }
    float orientation() const { return m_orientation; }
    const std::optional<net::MovementInfo>& movement() const { return m_movement; }

    void applyValues(const net::ValuesUpdate& values);
    void applyMovement(const net::MovementBlock& block);

private:
    std::uint64_t m_guid;
    ObjectTypeId m_type;
    std::vector<std::uint32_t> m_fields;
    net::Vec3 m_position;
    float m_orientation = 0;
    std::optional<net::MovementInfo> m_movement;
};

// Number of 32-bit update fields an object of `type` has (from the client's descriptor tables).
std::uint16_t fieldCount(ObjectTypeId type);

class ObjectManager {
public:
    struct Stats {
        std::size_t created = 0, updated = 0, moved = 0, destroyed = 0, unknownGuid = 0;
    };

    void apply(const net::UpdateBlock& block);
    void apply(std::span<const net::UpdateBlock> blocks) {
        for (const auto& b : blocks) apply(b);
    }
    void destroy(std::uint64_t guid);

    Object* find(std::uint64_t guid);
    const Object* find(std::uint64_t guid) const;
    std::size_t size() const { return m_objects.size(); }
    std::uint64_t activePlayer() const { return m_activePlayer; }
    const Stats& stats() const { return m_stats; }

    template <typename Fn>
    void forEach(Fn&& fn) const {
        for (const auto& [guid, obj] : m_objects) fn(*obj);
    }

private:
    std::unordered_map<std::uint64_t, std::unique_ptr<Object>> m_objects;
    std::uint64_t m_activePlayer = 0;
    Stats m_stats;
};

} // namespace ow::object
