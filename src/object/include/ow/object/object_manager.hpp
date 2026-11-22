#pragma once

// Client-side object store fed by SMSG_UPDATE_OBJECT. Original counterpart: ClntObjMgr
// and the CGObject_C hierarchy. This is the headless core; rendering and gameplay
// systems will observe it.

#include "ow/net/movement.hpp"
#include "ow/net/update_object.hpp"

#include <bit>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace ow::object {

using net::ObjectTypeId;

class Object {
public:
    Object(std::uint64_t guid, ObjectTypeId type);

    [[nodiscard]] std::uint64_t guid() const { return m_guid; }
    [[nodiscard]] ObjectTypeId type() const { return m_type; }

    [[nodiscard]] std::uint32_t u32(std::uint16_t index) const { return index < m_fields.size() ? m_fields[index] : 0; }
    [[nodiscard]] float f32(std::uint16_t index) const {
        const auto v = u32(index);
        return std::bit_cast<float>(v);
    }
    [[nodiscard]] std::uint64_t u64(std::uint16_t index) const {
        return u32(index) | (static_cast<std::uint64_t>(u32(static_cast<std::uint16_t>(index + 1))) << 32);
    }
    [[nodiscard]] std::uint8_t byte(std::uint16_t index, int which) const {
        return static_cast<std::uint8_t>(u32(index) >> (8 * which));
    }
    [[nodiscard]] std::span<const std::uint32_t> fields() const { return m_fields; }
    // Bumped by every applyValues(): observers that derive state from the update fields (the
    // model a unit is drawn with) recompute only when this changed.
    [[nodiscard]] std::uint32_t valuesVersion() const { return m_valuesVersion; }

    // Last known movement state (create/movement blocks).
    [[nodiscard]] const net::Vec3& position() const { return m_position; }
    [[nodiscard]] float orientation() const { return m_orientation; }
    [[nodiscard]] const std::optional<net::MovementInfo>& movement() const { return m_movement; }
    // The vehicle and seat a unit was last moved on (SMSG_MONSTER_MOVE_TRANSPORT, or a MovementInfo
    // transport block). Cleared by any later movement off a transport, like the client's passenger record.
    struct VehicleSeatState {
        std::uint64_t vehicle = 0;
        std::uint8_t seat = 0;
    };
    [[nodiscard]] const std::optional<VehicleSeatState>& vehicleSeat() const { return m_vehicleSeat; }
    // Gameobjects: the full rotation from the create block (UPDATEFLAG_ROTATION), if it had one.
    [[nodiscard]] const std::optional<net::Quaternion>& rotation() const { return m_rotation; }
    // Transports (types 11 and 15): the time base from UPDATEFLAG_TRANSPORT (GO+0x200, transport time - local receive
    // time).
    [[nodiscard]] std::uint32_t transportTime(std::uint32_t now) const {
        return m_transportTimeBase ? static_cast<std::uint32_t>(*m_transportTimeBase + static_cast<std::int32_t>(now))
                                   : now;
    }
    [[nodiscard]] std::optional<std::int32_t> transportTimeBase() const { return m_transportTimeBase; }
    // Only set on LIVING objects; the client defaults otherwise (ow/net/move_speeds.hpp).
    [[nodiscard]] const net::MoveSpeeds& speeds() const { return m_speeds; }
    // Takes a member pointer (see speedChange in client/session.cpp), so the caller names the
    // field it means: `o->setSpeed(&net::MoveSpeeds::run, 7.0f)`.
    void setSpeed(float net::MoveSpeeds::* field, float value) { m_speeds.*field = value; }

    void applyValues(const net::ValuesUpdate& values);
    // A single field, for a packet that carries one (SMSG_POWER_UPDATE). Keeps valuesVersion
    // monotonic only for a real change, the way applyValues bumps it for every block it takes.
    void setField(std::uint16_t index, std::uint32_t value);
    // `now` is our clock in milliseconds; movement is extrapolated from the time it arrived.
    void applyMovement(const net::MovementBlock& block, std::uint32_t now);
    // A MSG_MOVE_* packet carries a bare MovementInfo with no enclosing movement block.
    void applyMovement(const net::MovementInfo& movement, std::uint32_t now);
    // A server spline (SMSG_MONSTER_MOVE): followed from `now` for its duration.
    void applyMonsterMove(const net::MonsterMove& move, std::uint32_t now);
    // A movement state the server imposed (SMSG_SPLINE_MOVE_*): the MovementInfo flags change as the
    // client's CMovement setter changes them (net::splineMoveFlags).
    void applySplineMoveState(std::uint32_t opcode);

    struct Estimate {
        net::Vec3 position;
        float orientation = 0;
        bool moving = false;   // following a spline or moving by its movement flags
        bool backward = false; // moving backwards (animation)
        bool walking = false;
        std::uint32_t flags = 0; // the MovementInfo flags it moves by; 0 on a spline
    };
    // Where the object is now. Remote units are sent sparsely - a player heartbeat every 0.5 s, a
    // creature path once - so the client extrapolates: along the current spline, or from the last
    // MovementInfo by its direction flags and the unit's speeds (dead reckoning, at most kMaxExtrapolationMs).
    [[nodiscard]] Estimate estimate(std::uint32_t now) const;
    [[nodiscard]] net::Vec3 estimatedPosition(std::uint32_t now) const { return estimate(now).position; }
    static constexpr std::uint32_t kMaxExtrapolationMs = 2000;

private:
    std::uint64_t m_guid;
    ObjectTypeId m_type;
    std::vector<std::uint32_t> m_fields;
    std::uint32_t m_valuesVersion = 0;
    net::Vec3 m_position;
    float m_orientation = 0;
    std::optional<net::MovementInfo> m_movement;
    std::optional<VehicleSeatState> m_vehicleSeat;
    std::optional<net::Quaternion> m_rotation;
    std::uint32_t m_movementTime = 0; // our clock when m_movement arrived
    net::MoveSpeeds m_speeds = net::kDefaultMoveSpeeds;
    std::optional<net::MonsterMove> m_spline;
    std::uint32_t m_splineStart = 0;
    std::optional<std::int32_t> m_transportTimeBase;
};

// Number of 32-bit update fields an object of `type` has (from the client's descriptor tables).
std::uint16_t fieldCount(ObjectTypeId type);

class ObjectManager {
public:
    struct Stats {
        std::size_t created = 0, updated = 0, moved = 0, destroyed = 0, unknownGuid = 0;
    };

    // `now` is our clock in milliseconds (for extrapolating movement).
    void apply(const net::UpdateBlock& block, std::uint32_t now = 0);
    void apply(std::span<const net::UpdateBlock> blocks, std::uint32_t now = 0) {
        for (const auto& b : blocks) {
            apply(b, now);
        }
    }
    void destroy(std::uint64_t guid);

    // Applies a MSG_MOVE_*: a packed GUID plus a MovementInfo. Returns false when the GUID is
    // not an object we know about, which is what the client's own handler sees when the reader
    // finds nothing - it seeks to the end and discards the packet.
    bool applyMove(std::uint64_t guid, const net::MovementInfo& movement, std::uint32_t now);

    // Applies a SMSG_MONSTER_MOVE(_TRANSPORT). False for an unknown GUID.
    bool applyMonsterMove(const net::MonsterMove& move, std::uint32_t now);

    Object* find(std::uint64_t guid);
    const Object* find(std::uint64_t guid) const;
    std::size_t size() const { return m_objects.size(); }
    void clear() { m_objects.clear(); }
    std::uint64_t activePlayer() const { return m_activePlayer; }
    const Stats& stats() const { return m_stats; }

    template <typename Fn> void forEach(Fn fn) const {
        for (const auto& [guid, obj] : m_objects) {
            fn(*obj);
        }
    }

private:
    std::unordered_map<std::uint64_t, std::unique_ptr<Object>> m_objects;
    std::uint64_t m_activePlayer = 0;
    Stats m_stats;
};

} // namespace ow::object
