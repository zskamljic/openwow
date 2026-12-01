#pragma once

// Where a transport gameobject is at a given time, worked out the way the client does it. The server
// does not stream a transport's position: the create block gives a time (UPDATEFLAG_TRANSPORT) and
// the client moves the object itself, every frame, from client data (docs/re/transports.md).
//
// - Ships and zeppelins (gameobject type 15, MO_TRANSPORT) follow a TaxiPathNode path: one
//   catmull-rom spline per map, stops where a node has the stop flag, a speed and an acceleration
//   from the gameobject's data. TransportPath.
// - Elevators and other type-11 transports (TRANSPORT) play TransportAnimation.dbc's keyframes (an
//   offset from the gameobject's position) and TransportRotation.dbc's. TransportAnimation.

#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"

#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ow::world {

// The client's ship-path spline (vtable 0x009E2F28 at a path segment's +4): catmull-rom through the
// points, the first and last points only shaping the ends, measured by arc length. Path segments
// always build it smooth (spline +0x1C0 = 1, 0x007F8FA0); the straight-line form is not here.
class CatmullRomSpline {
public:
    struct Sample {
        glm::vec3 position{0.0f};
        glm::vec3 direction{1.0f, 0.0f, 0.0f}; // unit length, or the raw chord when that is zero
    };

    // orig: CatmullRomSpline_SetPoints @ 0x004C4DA0 and CatmullRomSpline_ComputeLengths @ 0x004C41C0
    // (docs/re/transports.md). The span lengths are measured only with 4 or more points: the client
    // computes nothing for fewer and its length stays 0.
    void setPoints(std::vector<glm::vec3> points);

    [[nodiscard]] float length() const { return m_length; }
    [[nodiscard]] std::size_t pointCount() const { return m_points.size(); }
    // orig: CatmullRomSpline_NodeDistance @ 0x004C3720. The arc length from the start to point `node`
    // (the spans before it; span k runs from point k + 1 to point k + 2).
    [[nodiscard]] float nodeDistance(std::size_t node) const;
    // orig: CatmullRomSpline_Evaluate @ 0x004C43B0. The point at `fraction` (clamped to [0, 1]) of the
    // length, and the direction there: the curve's tangent when it is within 60 degrees of the span's
    // chord, else the chord. nullopt with fewer than 4 points (the client would read past them).
    [[nodiscard]] std::optional<Sample> evaluate(float fraction) const;
    // orig: 0x004C42C0 (vtable slot 4). The curve's raw derivative at `fraction` (clamped to [0, 1]),
    // neither normalised nor replaced by the chord. nullopt with fewer than 4 points.
    [[nodiscard]] std::optional<glm::vec3> tangent(float fraction) const;

private:
    // orig: CatmullRomSpline_SpanAt @ 0x004C3BD0. The span and its t at `fraction` (already clamped).
    [[nodiscard]] std::pair<std::size_t, float> spanAt(float fraction) const;

    std::vector<glm::vec3> m_points;
    std::vector<float> m_spanLength; // pointCount() - 3 spans
    float m_length = 0.0f;
};

// One TaxiPathNode.dbc row, as the path builder reads it.
struct TransportPathNode {
    std::uint32_t map = 0;
    glm::vec3 position{0.0f};
    std::uint32_t flags = 0;        // kTransportNodeTeleport, kTransportNodeStop
    std::uint32_t delaySeconds = 0; // how long the transport waits at a stop
};
inline constexpr std::uint32_t kTransportNodeTeleport = 0x1; // the next node starts a new segment
inline constexpr std::uint32_t kTransportNodeStop = 0x2;

// One TransportPhysics.dbc row (a ship's data5): how it rocks on the waves and banks into turns
// (docs/re/transports.md "The rock").
struct TransportPhysics {
    float waveAmp = 0.0f, waveTimeScale = 0.0f;   // z bob
    float rollAmp = 0.0f, rollTimeScale = 0.0f;   // about the ship's x axis
    float pitchAmp = 0.0f, pitchTimeScale = 0.0f; // about its y axis
    float maxBank = 0.0f, maxBankTurnSpeed = 0.0f;
    float speedDampThreshold = 0.0f, speedDamp = 0.0f; // slower than the threshold rocks less
};
// The row with this id, as MoTransport_Setup (0x00711B50) looks it up; nullopt for 0 or a missing id.
std::optional<TransportPhysics> transportPhysics(const db::DbcStore<db::schema::TransportPhysics>& rows,
                                                 std::uint32_t id);

// The path of a type-15 transport (the path object at the type handler's +0x40).
class TransportPath {
public:
    // AnimationData ids the path picks for the transport's model.
    static constexpr std::uint32_t kAnimStand = 0;
    static constexpr std::uint32_t kAnimAccelerate = 0xA2;
    static constexpr std::uint32_t kAnimMove = 0xA3;
    static constexpr std::uint32_t kAnimDecelerate = 0xA4;

    struct Stop {
        std::uint32_t time = 0;  // ms on the path when the transport arrives
        float distance = 0.0f;   // along the segment's spline
        std::uint32_t delay = 0; // ms it waits
    };
    struct Segment {
        std::uint32_t map = 0;
        CatmullRomSpline spline;
        std::uint32_t start = 0, end = 0; // ms on the path
        // The stops, then one entry for the segment's end (delay 0).
        std::vector<Stop> stops;
    };
    struct Pose {
        std::uint32_t map = 0;
        glm::vec3 position{0.0f};
        float facing = 0.0f; // radians, the direction of travel turned half way round
        std::uint32_t animation = kAnimStand;
        std::size_t segment = 0;
        float speed = 0.0f; // yards per second along the path (0 at a stop)
        // The TransportPhysics rock (0 without a row): turn about x by `roll`, then about y by `pitch`, then
        // about z by `facing` (MoTransport_Place's matrix order). `position.z` already has the wave in it.
        float pitch = 0.0f, roll = 0.0f;
    };

    // orig: TransportPath_Build @ 0x007F90F0 with TransportPath_BuildSegment @ 0x007F8660
    // (docs/re/transports.md). `nodes` are the path's TaxiPathNode rows in file order; `speed` and
    // `acceleration` are the gameobject's data1 and data2 (yards per second, per second squared).
    // The nodes' arrival and departure events are not kept (the client queues them for scripts).
    TransportPath(std::span<const TransportPathNode> nodes, float speed, float acceleration);

    // The path's length in ms: the segments' sum until setPeriod() replaces it.
    [[nodiscard]] std::uint32_t period() const { return m_period; }
    // orig: TransportPath_SetPeriod @ 0x007F7FC0. The server's period (GAMEOBJECT_LEVEL) replaces the
    // computed one, and becomes the last segment's end.
    void setPeriod(std::uint32_t ms);
    // orig: TransportPath_Init @ 0x007F92F0 keeps the row at path +0.
    void setPhysics(std::optional<TransportPhysics> physics) { m_physics = physics; }

    // orig: TransportPath_LocalTime @ 0x007F7810. The time on the path: `timeMs` plus the offset a stoppable
    // transport's progress set (+0x38), wrapped by the period; while stopped, the stop's time (+0x34).
    [[nodiscard]] std::uint32_t localTime(std::uint32_t timeMs) const;

    // A stoppable transport (gameobject data8; docs/re/transports.md "Stoppable transports"). The client runs
    // these from MoTransport_Update (0x007100D0) each frame and from the type's state-change slot.
    // orig: 0x007F8120. Moves the offset so `timeMs` falls at `fraction` (GAMEOBJECT_DYNAMIC's high u16 /
    // 65535) of the period.
    void followProgress(std::uint32_t timeMs, float fraction);
    // orig: 0x007F8000. `stop` asks the transport to halt at the next stop's departure; clearing it while
    // stopped moves the offset so `timeMs` is that departure. Nothing changes when the request is the same.
    void requestStop(std::uint32_t timeMs, bool stop);
    // orig: 0x007F80A0 (GAMEOBJECT_DYNAMIC flag 0x10). Halts at once at the departure of the stop that
    // `timeMs` - 1 is before, unless already halted.
    void stopNow(std::uint32_t timeMs);
    // orig: TransportPath_WrapTime @ 0x007F7840, the part that halts: with a stop asked for, the transport halts
    // when its local time is in (stop time, stop time + window], or exactly the stop time for a window of 0
    // (MoTransport_Place always passes 0).
    void latchStop(std::uint32_t timeMs, std::uint32_t window);
    [[nodiscard]] bool stopped() const { return m_stopped; }

    // orig: TransportPath_Evaluate @ 0x007F82B0. Where the transport is at `timeMs` (wrapped by the
    // period): the first segment that has not ended, stopped at a stop or on the leg between two,
    // accelerating out of a stop and decelerating into one, with the TransportPhysics rock when there is a row.
    // The time goes through localTime(); call latchStop() first, as Evaluate does. nullopt for a path without
    // segments.
    [[nodiscard]] std::optional<Pose> at(std::uint32_t timeMs) const;

    [[nodiscard]] std::span<const Segment> segments() const { return m_segments; }

private:
    void finishSegment(Segment& segment, std::vector<glm::vec3> points,
                       std::span<const std::pair<std::size_t, std::uint32_t>> stops);
    [[nodiscard]] float rampedLegTime(float distance) const; // from or to a stop: seconds
    [[nodiscard]] float twoRampLegTime(float distance) const;
    [[nodiscard]] float cruiseThenStop(float elapsed, float leg, std::uint32_t& animation, float& speed) const;
    [[nodiscard]] float startCruiseStop(float elapsed, float leg, std::uint32_t& animation, float& speed) const;
    [[nodiscard]] float startThenCruise(float elapsed, float leg, std::uint32_t& animation, float& speed) const;
    // orig: 0x007F7D30. The departure time (arrival + delay) of the first stop `local` is before.
    [[nodiscard]] std::uint32_t departureAfter(std::uint32_t local) const;
    // orig: 0x007F78C0. The offset that puts `timeMs` at `local`.
    void alignTo(std::uint32_t timeMs, std::uint32_t local);
    // orig: TransportPath_Physics @ 0x007F7DD0 and 0x007F7B30.
    static void rock(const TransportPhysics& ph, const Segment& segment, float distance, std::uint32_t local,
                     Pose& pose);

    std::vector<Segment> m_segments;
    float m_speed = 0.0f, m_acceleration = 0.0f;
    std::uint32_t m_period = 0;
    std::optional<TransportPhysics> m_physics; // +0
    std::uint32_t m_stopTime = 0;              // +0x34
    std::uint32_t m_offset = 0;                // +0x38
    bool m_stopRequested = false;              // +0x3C
    bool m_stopped = false;                    // +0x3D
};

// The path's TaxiPathNode rows: the run of rows with this path id starting at the first one the
// client's lower-bound search finds (0x007F7AD0, rows sorted by path id). Empty for an unknown path.
std::vector<TransportPathNode> transportPathNodes(const db::DbcStore<db::schema::TaxiPathNode>& nodes,
                                                  std::uint32_t pathId);

// The keyframes of a type-11 transport.
struct TransportAnimationKey {
    std::uint32_t time = 0; // ms
    glm::vec3 offset{0.0f}; // from the gameobject's position, before its parent rotation
    std::uint32_t sequence = 0;
};
struct TransportRotationKey {
    std::uint32_t time = 0;
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

class TransportAnimation {
public:
    struct Pose {
        glm::vec3 offset{0.0f};            // world space: add the gameobject's position
        std::optional<glm::quat> rotation; // nullopt: the gameobject's own
        std::uint32_t sequence = 0;
    };

    // The type-11 handler's clock at +0x38/+0x5C/+0x60, kept per gameobject rather than per entry.
    // `resume` is non-zero while a state change retimes a leg that was already under way.
    struct StopState {
        std::uint8_t state = 0;
        std::uint32_t base = 0;
        std::uint32_t resume = 0;
    };

    TransportAnimation(std::vector<TransportAnimationKey> translation, std::vector<TransportRotationKey> rotation);

    // The last translation key's time, the loop's length (0 without keys).
    [[nodiscard]] std::uint32_t period() const;
    // orig: Transport_Init @ 0x00711F20 and FUN_007105D0 @ 0x007105D0. The client runs this once when
    // the gameobject is created: the stop's level (GAMEOBJECT_LEVEL) and the progress its dynamic field's
    // high half says the server has already reached put the clock part way into the leg.
    void initStop(std::uint32_t timeMs, std::uint8_t state, std::uint32_t level, std::uint16_t progress);
    // orig: FUN_00710820 @ 0x00710820 with FUN_00710780 @ 0x00710780, the type-11 state-change callback
    // (vtable 0x00A34838 slot +0x30). Early in a leg it reverses it and keeps the elapsed fraction;
    // late in it (ratio >= 0.95) it starts the new state's leg now.
    void stateChanged(std::uint32_t now, std::uint8_t oldState, std::uint8_t newState, std::uint32_t level);
    // orig: TransportAnimation_LocalTime @ 0x00710640. `state` is GAMEOBJECT_BYTES_1 byte 0 and `level`
    // GAMEOBJECT_LEVEL: with level 0 the time loops by the period, otherwise state 0 waits at the
    // stop and any other state runs for `level`..lastKeyTime, relative to the clock above.
    [[nodiscard]] std::uint32_t loopTime(std::uint32_t timeMs, std::uint8_t state, std::uint32_t level) const;
    // orig: TransportAnimation_Pose @ 0x007106D0 and FUN_0070DA40 @ 0x0070DA40. Observes the gameobject's
    // current state (the client's callback is event-driven, ours sees the field change on the next
    // frame), then returns the local time for Offset/Rotation, ending a change once it reaches its end.
    std::uint32_t poseTime(std::uint32_t timeMs, std::uint8_t state, std::uint32_t level);
    [[nodiscard]] const StopState& stopState() const { return m_stop; }
    // orig: TransportAnimation_Offset @ 0x0070DAA0 and TransportAnimation_Rotation @ 0x0070DC10 at a
    // looped time: linear between the translation keys, turned by the gameobject's parent rotation
    // (GAMEOBJECT_PARENTROTATION), and a slerp between the rotation keys. The client searches forward
    // from the key it used last; this searches from the first, the same answer for keys in time order.
    // A time no key pair spans (before the first key) gives the first key, where the client would loop
    // for ever.
    [[nodiscard]] Pose at(std::uint32_t loopedMs, const glm::quat& parentRotation) const;

    [[nodiscard]] std::span<const TransportAnimationKey> translation() const { return m_translation; }

private:
    // orig: FUN_00710570 @ 0x00710570: the length of `state`'s leg, in ms.
    [[nodiscard]] std::uint32_t legMs(std::uint8_t state, std::uint32_t level) const;

    std::vector<TransportAnimationKey> m_translation;
    std::vector<TransportRotationKey> m_rotation;
    StopState m_stop;
    std::uint8_t m_observedState = 0xFF; // the GO state the last state-change callback accounted for
};

// The rows of TransportAnimation.dbc and TransportRotation.dbc for a gameobject entry (lower-bound
// searches 0x0070C8C0 and 0x0070C930, rows sorted by entry).
TransportAnimation transportAnimation(const db::DbcStore<db::schema::TransportAnimation>& translation,
                                      const db::DbcStore<db::schema::TransportRotation>& rotation, std::uint32_t entry);

} // namespace ow::world
