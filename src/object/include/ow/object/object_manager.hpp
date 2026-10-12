#pragma once

// Client-side object store fed by SMSG_UPDATE_OBJECT. Original counterpart: ClntObjMgr
// and the CGObject_C hierarchy. This is the headless core; rendering and gameplay
// systems will observe it.

#include "ow/net/movement.hpp"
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

    // A MSG_MOVE_* packet carries a bare MovementInfo with no enclosing movement block, so it
    // needs its own entry point. `now` is our clock in milliseconds, used for interpolation.
    void applyMovement(const net::MovementInfo& movement, std::uint32_t now);

    // Estimated position now. The server sends remote objects sparsely - about ten monster moves
    // a second in Northshire - so this interpolates between the last two updates instead of
    // reporting the newest one, which would make everything jump.
    [[nodiscard]] net::Vec3 estimatedPosition(std::uint32_t now) const;

private:
    std::uint64_t m_guid;
    ObjectTypeId m_type;
    std::vector<std::uint32_t> m_fields;
    net::Vec3 m_position;
    float m_orientation = 0;
    std::optional<net::MovementInfo> m_movement;
    net::MoveInterpolator m_interpolator;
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

    // Applies a MSG_MOVE_*: a packed GUID plus a MovementInfo. Returns false when the GUID is
    // not an object we know about, which is what the client's own handler sees when the reader
    // finds nothing - it seeks to the end and discards the packet.
    bool applyMove(std::uint64_t guid, const net::MovementInfo& movement, std::uint32_t now);

    // Applies a SMSG_MONSTER_MOVE_*: the same plus the nine speeds and the spline.
    bool applyMonsterMove(std::uint64_t guid, const net::MovementInfo& movement,
                          std::array<float, 9> speeds, std::optional<net::SplineInfo> spline,
                          std::uint32_t now);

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
