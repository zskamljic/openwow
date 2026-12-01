#include "ow/world/transport_motion.hpp"

#include "ow/db/dbc_schemas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <utility>

namespace ow::world {

namespace {

namespace sc = db::schema;

// The catmull-rom basis (0x00AC37B8) and its derivative (0x00AC37F8): the weight of control point j
// at t is ((b[j][0] t + b[j][1]) t + b[j][2]) t + b[j][3].
constexpr std::array<std::array<float, 4>, 4> kBasis{
    {
        {-0.5f, 1.0f, -0.5f, 0.0f},
        {1.5f, -2.5f, 0.0f, 1.0f},
        {-1.5f, 2.0f, 0.5f, 0.0f},
        {0.5f, -0.5f, 0.0f, 0.0f},
    },
};
constexpr std::array<std::array<float, 3>, 4> kBasisDerivative{
    {
        {-1.5f, 2.0f, -0.5f},
        {4.5f, -5.0f, 0.0f},
        {-4.5f, 4.0f, 0.5f},
        {1.5f, -1.0f, 0.0f},
    },
};
constexpr int kLengthSteps = 20;            // 0x004C3B10
constexpr float kLengthStep = 0.05f;        // 0x009F1958
constexpr float kNormalizeFloor = 0x1p-22f; // kAngleEpsilon 0x009EA27C
constexpr float kTangentFloor = 1e-4f;      // 0x009E8CD0
constexpr float kMsPerSecond = 1000.0f;     // 0x009EA080
constexpr float kTwoPi = 6.2831855f;        // 0x009F193C
constexpr float kTwoPiMs = 6283.1855f;      // 0x00A4204C

glm::vec3 curvePoint(std::span<const glm::vec3, 4> p, float t) {
    glm::vec3 out(0.0f);
    for (std::size_t j = 0; j < 4; ++j) {
        const auto& b = kBasis[j];
        out += (((b[0] * t + b[1]) * t + b[2]) * t + b[3]) * p[j];
    }
    return out;
}

glm::vec3 curveTangent(std::span<const glm::vec3, 4> p, float t) {
    glm::vec3 out(0.0f);
    for (std::size_t j = 0; j < 4; ++j) {
        const auto& b = kBasisDerivative[j];
        out += ((b[0] * t + b[1]) * t + b[2]) * p[j];
    }
    return out;
}

// The client converts a ms difference held in an int to float as unsigned (adding 2^32 when the int is
// negative); the times here never are, so a plain conversion is the same.
float seconds(std::uint32_t ms) { return static_cast<float>(ms) / kMsPerSecond; }

std::uint32_t toMs(float secondsValue) {
    return static_cast<std::uint32_t>(std::lrint(secondsValue * kMsPerSecond)); // FISTP, round to nearest
}

// The first row whose int in the schema's key column is `key`, by the client's lower-bound search over rows it
// assumes are sorted by that field, and the number of rows after it with the same key.
template <class Schema>
std::pair<std::uint32_t, std::uint32_t> keyedRun(const db::DbcStore<Schema>& store, std::int32_t key,
                                                 std::uint32_t keyOffset) {
    const db::DbcFile* file = store.file();
    if (file == nullptr) {
        return {0, 0};
    }
    const std::uint32_t count = file->recordCount();
    std::uint32_t lo = 0;
    std::uint32_t hi = count;
    while (lo < hi) {
        const std::uint32_t mid = (lo + hi) / 2;
        if (file->record(mid).getInt32(keyOffset) < key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    std::uint32_t end = lo;
    while (end < count && file->record(end).getInt32(keyOffset) == key) {
        ++end;
    }
    return {lo, end - lo};
}

} // namespace

// ---- CatmullRomSpline ----------------------------------------------------------------------------

void CatmullRomSpline::setPoints(std::vector<glm::vec3> points) {
    m_points = std::move(points);
    m_spanLength.clear();
    m_length = 0.0f;
    if (m_points.size() <= 3) {
        return;
    }
    const std::size_t spans = m_points.size() - 3;
    m_spanLength.reserve(spans);
    for (std::size_t k = 0; k < spans; ++k) {
        // A 20-step chord sum over the span (0x004C3B10).
        const auto p = std::span<const glm::vec3>(m_points).subspan(k).first<4>();
        glm::vec3 previous = curvePoint(p, 0.0f);
        float sum = 0.0f;
        float t = kLengthStep;
        for (int step = 0; step < kLengthSteps; ++step) {
            const glm::vec3 next = curvePoint(p, t);
            sum += glm::length(next - previous);
            previous = next;
            t += kLengthStep;
        }
        m_spanLength.push_back(sum);
        m_length += sum;
    }
}

float CatmullRomSpline::nodeDistance(std::size_t node) const {
    float sum = 0.0f;
    for (std::size_t k = 0; k + 1 < node && k < m_spanLength.size(); ++k) {
        sum += m_spanLength[k];
    }
    return sum;
}

std::optional<CatmullRomSpline::Sample> CatmullRomSpline::evaluate(float fraction) const {
    if (m_points.size() < 4) {
        return std::nullopt;
    }
    const auto [span, t] = spanAt(std::clamp(fraction, 0.0f, 1.0f));
    const auto p = std::span<const glm::vec3>(m_points).subspan(span).first<4>();
    Sample out;
    out.position = curvePoint(p, t);
    glm::vec3 chord = p[2] - p[1];
    const float chordSq = glm::dot(chord, chord);
    if (chordSq > kNormalizeFloor) {
        chord /= std::sqrt(chordSq);
    }
    out.direction = chord;
    const glm::vec3 tangent = curveTangent(p, t);
    const float tangentSq = glm::dot(tangent, tangent);
    if (tangentSq > kTangentFloor) {
        const glm::vec3 unit = tangent / std::sqrt(tangentSq);
        if (glm::dot(unit, chord) >= 0.5f) {
            out.direction = unit;
        }
    }
    return out;
}

std::pair<std::size_t, float> CatmullRomSpline::spanAt(float fraction) const {
    // Walk the spans while the next one ends at or before the distance, never past the last.
    const std::size_t spans = m_spanLength.size();
    std::size_t span = 0;
    float t = fraction;
    if (spans >= 2) {
        const float distance = m_length * fraction;
        float before = 0.0f;
        while (span + 1 < spans && before + m_spanLength[span] <= distance) {
            before += m_spanLength[span];
            ++span;
        }
        t = (distance - before) / m_spanLength[span];
    }
    return {span, t};
}

std::optional<glm::vec3> CatmullRomSpline::tangent(float fraction) const {
    if (m_points.size() < 4) {
        return std::nullopt;
    }
    const auto [span, t] = spanAt(std::clamp(fraction, 0.0f, 1.0f));
    return curveTangent(std::span<const glm::vec3>(m_points).subspan(span).first<4>(), t);
}

// ---- TransportPath -------------------------------------------------------------------------------

TransportPath::TransportPath(std::span<const TransportPathNode> nodes, float speed, float acceleration)
    : m_speed(speed), m_acceleration(acceleration) {
    std::vector<glm::vec3> points;
    std::vector<std::pair<std::size_t, std::uint32_t>> stops; // point index, delay ms
    bool previousTeleports = false;
    for (const TransportPathNode& node : nodes) {
        if (m_segments.empty() || node.map != m_segments.back().map || previousTeleports) {
            if (!m_segments.empty()) {
                finishSegment(m_segments.back(), std::exchange(points, {}), stops);
            }
            stops.clear();
            m_segments.emplace_back().map = node.map;
        }
        // A stop on a segment's first point is not one.
        if ((node.flags & kTransportNodeStop) != 0 && !points.empty()) {
            stops.emplace_back(points.size(), node.delaySeconds * 1000);
        }
        points.push_back(node.position);
        previousTeleports = (node.flags & kTransportNodeTeleport) != 0;
    }
    if (!m_segments.empty()) {
        finishSegment(m_segments.back(), std::move(points), stops);
    }
}

// Accelerating from a stop to full speed, or the same run backwards into one (0x007F8660's first leg).
float TransportPath::rampedLegTime(float distance) const {
    const float rampTime = m_speed / m_acceleration;
    const float rampDistance = m_speed * 0.5f * rampTime;
    if (distance <= rampDistance) {
        return std::sqrt(2.0f * distance / m_acceleration);
    }
    return (distance - rampDistance) / m_speed + rampTime;
}

// Out of one stop and into the next (0x007F7A60).
float TransportPath::twoRampLegTime(float distance) const {
    const float rampTime = m_speed / m_acceleration;
    const float rampDistance = m_speed * 0.5f * rampTime;
    if (distance * 0.5f <= rampDistance) {
        return 2.0f * std::sqrt(distance / m_acceleration);
    }
    return (distance - 2.0f * rampDistance) / m_speed + 2.0f * rampTime;
}

void TransportPath::finishSegment(Segment& segment, std::vector<glm::vec3> points,
                                  std::span<const std::pair<std::size_t, std::uint32_t>> stops) {
    segment.spline.setPoints(std::move(points));
    const std::size_t pointCount = segment.spline.pointCount();
    // One entry per stop and one for the end; the client sizes it so even when it drops a stop below,
    // and the entries it does not fill stay zero (then get the segment's start added).
    segment.stops.assign(stops.size() + 1, Stop{});
    std::uint32_t duration = 0; // moving time so far
    std::uint32_t waited = 0;   // stop delays so far
    float previous = 0.0f;
    std::size_t j = 0;
    for (; j < stops.size(); ++j) {
        if (stops[j].first + 1 >= pointCount) {
            break; // a stop on the last point: the end is no stop
        }
        const float distance = segment.spline.nodeDistance(stops[j].first);
        const float leg = distance - previous;
        duration += toMs(j == 0 ? rampedLegTime(leg) : twoRampLegTime(leg));
        segment.stops[j] = Stop{.time = duration + waited, .distance = distance, .delay = stops[j].second};
        waited += stops[j].second;
        previous = distance;
    }
    const float leg = segment.spline.length() - previous;
    duration += toMs(j == 0 ? leg / m_speed : rampedLegTime(leg));
    segment.stops[j] = Stop{.time = duration + waited, .distance = segment.spline.length(), .delay = 0};
    segment.start = m_period;
    m_period += segment.stops[j].time;
    for (Stop& stop : segment.stops) {
        stop.time += segment.start;
    }
    segment.end = m_period;
}

void TransportPath::setPeriod(std::uint32_t ms) {
    m_period = ms;
    if (!m_segments.empty()) {
        m_segments.back().end = ms;
    }
}

// The first leg of a segment, into its first stop: at full speed (the transport arrives moving), then
// slowing (0x007F7660).
float TransportPath::cruiseThenStop(float elapsed, float leg, std::uint32_t& animation, float& speed) const {
    const float rampTime = std::min(m_speed / m_acceleration, leg);
    const float cruiseEnd = leg - rampTime;
    if (elapsed <= cruiseEnd) {
        animation = kAnimMove;
        speed = m_speed;
        return elapsed * m_speed;
    }
    const float startSpeed = m_acceleration * rampTime;
    const float slowing = elapsed - cruiseEnd;
    animation = kAnimDecelerate;
    speed = startSpeed - m_acceleration * slowing;
    return cruiseEnd * m_speed + ((startSpeed + startSpeed) - m_acceleration * slowing) * 0.5f * slowing;
}

// Between two stops: speeding up, cruising, slowing down (0x007F76F0). The cruise and the slowing use
// the full ramp time and speed even on a leg too short to reach them, as the client does.
float TransportPath::startCruiseStop(float elapsed, float leg, std::uint32_t& animation, float& speed) const {
    const float fullRamp = m_speed / m_acceleration;
    const float ramp = std::min(fullRamp, leg * 0.5f);
    if (leg - ramp < elapsed) {
        const float topSpeed = m_acceleration * ramp;
        const float slowing = elapsed - (leg - ramp);
        animation = kAnimDecelerate;
        speed = topSpeed - m_acceleration * slowing;
        return (leg - 2.0f * ramp) * m_speed + (topSpeed * 2.0f - m_acceleration * slowing) * 0.5f * slowing +
               topSpeed * 0.5f * ramp;
    }
    if (ramp < elapsed) {
        animation = kAnimMove;
        speed = m_speed;
        return (elapsed - fullRamp) * m_speed + m_speed * 0.5f * fullRamp;
    }
    animation = kAnimAccelerate;
    speed = m_acceleration * elapsed;
    return elapsed * (m_acceleration * elapsed) * 0.5f;
}

// Out of the last stop to the segment's end: speeding up, then full speed (0x007F82B0 inline).
float TransportPath::startThenCruise(float elapsed, float leg, std::uint32_t& animation, float& speed) const {
    const float fullRamp = m_speed / m_acceleration;
    const float ramp = std::min(fullRamp, leg);
    if (elapsed <= ramp) {
        animation = kAnimAccelerate;
        speed = m_acceleration * elapsed;
        return m_acceleration * elapsed * 0.5f * elapsed;
    }
    animation = kAnimMove;
    speed = m_speed;
    return (elapsed - fullRamp) * m_speed + m_speed * 0.5f * fullRamp;
}

std::optional<TransportPath::Pose> TransportPath::at(std::uint32_t timeMs) const {
    if (m_segments.empty()) {
        return std::nullopt;
    }
    const std::uint32_t t = localTime(timeMs);
    std::size_t index = 0;
    while (index < m_segments.size() && t >= m_segments[index].end) {
        ++index;
    }
    if (index == m_segments.size()) {
        return std::nullopt; // the client leaves everything zero
    }
    const Segment& s = m_segments[index];

    Pose pose{.map = s.map, .segment = index};
    std::uint32_t legStart = s.start;
    float before = 0.0f;
    std::size_t i = 0;
    std::optional<float> distance;
    const std::size_t last = s.stops.size() - 1;
    if (s.stops.size() != 1) {
        for (; i < last; ++i) {
            const Stop& stop = s.stops[i];
            if (t < stop.time) {
                break;
            }
            if (t - stop.time < stop.delay) {
                distance = stop.distance; // waiting at the stop
                pose.animation = kAnimStand;
                break;
            }
            before = stop.distance;
            legStart = stop.time + stop.delay;
        }
    }
    if (!distance) {
        const float elapsed = seconds(t - legStart);
        const float leg = seconds(s.stops[i].time - legStart);
        const bool intoStop = i != last;
        float d = 0.0f;
        if (i == 0) {
            if (intoStop) {
                d = cruiseThenStop(elapsed, leg, pose.animation, pose.speed);
            } else {
                pose.animation = kAnimMove;
                pose.speed = m_speed;
                d = elapsed * m_speed;
            }
        } else if (intoStop) {
            d = startCruiseStop(elapsed, leg, pose.animation, pose.speed);
        } else {
            d = startThenCruise(elapsed, leg, pose.animation, pose.speed);
        }
        distance = d + before;
    }
    float fraction = *distance / s.spline.length();
    if (!(fraction >= 0.0f)) {
        fraction = 0.0f; // NaN for an empty spline: the client's clamp gives 0
    }
    auto sample = s.spline.evaluate(fraction);
    if (!sample) {
        return pose;
    }
    pose.position = sample->position;
    pose.facing = std::atan2(-sample->direction.y, -sample->direction.x);
    if (m_physics) {
        rock(*m_physics, s, *distance, t, pose);
    }
    return pose;
}

std::uint32_t TransportPath::localTime(std::uint32_t timeMs) const {
    if (m_period == 0) {
        return 0;
    }
    return m_stopped ? m_stopTime : (m_offset + timeMs) % m_period;
}

void TransportPath::alignTo(std::uint32_t timeMs, std::uint32_t local) {
    const std::uint32_t t = timeMs % m_period;
    m_offset = t < local ? local - t : m_period - t + local;
}

std::uint32_t TransportPath::departureAfter(std::uint32_t local) const {
    // The first segment not yet over that has stops, and its first stop `local` is not past (the end entry is
    // never one); none found: the first segment's first entry, as the client's (0, 0) gives.
    for (const Segment& segment : m_segments) {
        if (local >= segment.end || segment.stops.size() == 1) {
            continue;
        }
        for (std::size_t k = 0; k + 1 < segment.stops.size(); ++k) {
            const Stop& stop = segment.stops[k];
            if (local < stop.time + stop.delay) {
                return stop.time + stop.delay;
            }
        }
    }
    if (m_segments.empty()) {
        return 0; // the client would read through a null segment list; it never has a period without segments
    }
    const Stop& first = m_segments.front().stops.front();
    return first.time + first.delay;
}

void TransportPath::followProgress(std::uint32_t timeMs, float fraction) {
    if (m_period == 0) {
        return;
    }
    // FISTP in the default rounding mode: to nearest, ties to even.
    const auto target = static_cast<std::uint32_t>(std::nearbyint(static_cast<float>(m_period) * fraction));
    alignTo(timeMs, target);
}

void TransportPath::requestStop(std::uint32_t timeMs, bool stop) {
    if (m_period == 0 || m_stopRequested == stop) {
        return;
    }
    const bool wasStopped = m_stopped;
    const std::uint32_t local = wasStopped ? m_stopTime + m_period - 1 : m_offset + timeMs;
    const std::uint32_t departure = departureAfter(local % m_period);
    if (stop) {
        m_stopTime = departure % m_period;
    } else if (wasStopped) {
        alignTo(timeMs, departure);
    }
    m_stopRequested = stop;
    m_stopped = false;
}

void TransportPath::stopNow(std::uint32_t timeMs) {
    if (m_period == 0 || m_stopped) {
        return;
    }
    m_stopTime = departureAfter((m_offset + m_period - 1 + timeMs) % m_period) % m_period;
    m_stopRequested = true;
    m_stopped = true;
}

void TransportPath::latchStop(std::uint32_t timeMs, std::uint32_t window) {
    if (m_period == 0 || !m_stopRequested || m_stopped) {
        return;
    }
    // orig: 0x007F77D0, whether `now` is in (from, to] on the wrapping clock; from == to only matches itself.
    const std::uint32_t from = m_stopTime;
    const std::uint32_t to = (window + m_stopTime) % m_period;
    const std::uint32_t now = (m_offset + timeMs) % m_period;
    bool inside = false;
    if (from == to) {
        inside = now == to;
    } else if (from < to) {
        inside = from < now && now <= to;
    } else {
        inside = now <= to || from < now;
    }
    if (inside) {
        m_stopped = true;
    }
}

void TransportPath::rock(const TransportPhysics& ph, const Segment& segment, float distance, std::uint32_t local,
                         Pose& pose) {
    // orig: TransportPath_Physics @ 0x007F7DD0. Under 15% of the damping threshold the ship counts as still,
    // up to 30% the speed fades in quadratically. Then how fast it turns: the facing at four points behind it
    // (0.45 s of travel apart, from the speed just faded), each change wrapped into [-pi, pi], scaled by 20/9,
    // summed and the sum taken by 0.2.
    float speed = pose.speed;
    float turn = 0.0f;
    if (speed > 0.0f) {
        const float low = ph.speedDampThreshold * 0.15f; // 0x009F23D4
        const float high = ph.speedDampThreshold * 0.3f; // 0x009E2EBC
        if (speed < low) {
            speed = 0.0f;
        } else if (speed < high) {
            const float f = (speed - low) / (high - low);
            speed = f * f * speed;
        }
        float previous = pose.facing;
        for (int i = 1; i < 5; ++i) {
            const float back = std::max(distance - static_cast<float>(i) * speed * 0.45f, 0.0f); // 0x00A24020
            const float raw = back / segment.spline.length();
            const float fraction = raw >= 0.0f ? std::min(raw, 1.0f) : 0.0f; // NaN: 0, as the client's test gives
            // The client normalises the tangent first (when longer than kAngleEpsilon); atan2 does not care.
            const glm::vec3 d = segment.spline.tangent(fraction).value_or(glm::vec3(0.0f));
            const float angle = std::atan2(-d.y, -d.x);
            float change = previous - angle;
            if (change > std::numbers::pi_v<float>) {
                change -= 2.0f * std::numbers::pi_v<float>;
            } else if (change < -std::numbers::pi_v<float>) {
                change += 2.0f * std::numbers::pi_v<float>;
            }
            turn = change * (20.0f / 9.0f) + turn; // 0x00A42050
            previous = angle;
        }
        turn *= 0.2f; // 0x009E8D84
    }

    // orig: 0x007F7B30. Below the threshold everything rocks less: by the speed damping at a standstill, rising
    // to full along sqrt(speed / threshold) squared. Each motion is a sine of the path time with a period of
    // 2000 pi / time scale ms (truncated), the roll a half radian and the pitch 0.2 radian out of phase with the
    // wave; the roll adds the bank, the turn rate clamped to +-maxBankTurnSpeed scaled to maxBank.
    float damp = 1.0f;
    if (speed < ph.speedDampThreshold) {
        const float s = std::sqrt(1.0f / ph.speedDampThreshold * speed);
        damp = (1.0f - ph.speedDamp) * s * s + ph.speedDamp;
    }
    // A time scale above 2000 pi gives a 0 ms period, a division by zero in the client: no motion here.
    const auto phase = [local](float timeScale, float offset) -> std::optional<float> {
        if (std::abs(timeScale) < kNormalizeFloor) {
            return std::nullopt;
        }
        const auto period = static_cast<std::uint32_t>(static_cast<std::int64_t>(kTwoPiMs / timeScale));
        if (period == 0) {
            return std::nullopt;
        }
        return std::sin(static_cast<float>(local % period) * kTwoPi / static_cast<float>(period) + offset);
    };
    if (const auto wave = phase(ph.waveTimeScale, 0.0f)) {
        pose.position.z += *wave * ph.waveAmp * damp;
    }
    turn = std::clamp(turn, -ph.maxBankTurnSpeed, ph.maxBankTurnSpeed);
    const auto roll = phase(ph.rollTimeScale, 0.5f); // 0x009E2EC4
    pose.roll = roll ? (*roll * ph.rollAmp + ph.maxBank / ph.maxBankTurnSpeed * turn) * damp : 0.0f;
    const auto pitch = phase(ph.pitchTimeScale, 0.2f); // 0x009E8D84
    pose.pitch = pitch ? *pitch * ph.pitchAmp * damp : 0.0f;
}

std::optional<TransportPhysics> transportPhysics(const db::DbcStore<sc::TransportPhysics>& rows, std::uint32_t id) {
    const auto r = rows.find(id);
    if (!r) {
        return std::nullopt;
    }
    return TransportPhysics{
        .waveAmp = r->getFloat(sc::TransportPhysics::kWaveAmp),
        .waveTimeScale = r->getFloat(sc::TransportPhysics::kWaveTimeScale),
        .rollAmp = r->getFloat(sc::TransportPhysics::kRollAmp),
        .rollTimeScale = r->getFloat(sc::TransportPhysics::kRollTimeScale),
        .pitchAmp = r->getFloat(sc::TransportPhysics::kPitchAmp),
        .pitchTimeScale = r->getFloat(sc::TransportPhysics::kPitchTimeScale),
        .maxBank = r->getFloat(sc::TransportPhysics::kMaxBank),
        .maxBankTurnSpeed = r->getFloat(sc::TransportPhysics::kMaxBankTurnSpeed),
        .speedDampThreshold = r->getFloat(sc::TransportPhysics::kSpeedDampThreshold),
        .speedDamp = r->getFloat(sc::TransportPhysics::kSpeedDamp),
    };
}

std::vector<TransportPathNode> transportPathNodes(const db::DbcStore<sc::TaxiPathNode>& nodes, std::uint32_t pathId) {
    std::vector<TransportPathNode> out;
    const auto [first, count] = keyedRun(nodes, static_cast<std::int32_t>(pathId), sc::TaxiPathNode::kPath);
    const db::DbcFile* file = nodes.file();
    out.reserve(count);
    for (std::uint32_t i = first; i < first + count; ++i) {
        const db::RecordView r = file->record(i);
        out.push_back(TransportPathNode{
            .map = r.getUInt32(sc::TaxiPathNode::kMap),
            .position =
                {
                    r.getFloat(sc::TaxiPathNode::kX),
                    r.getFloat(sc::TaxiPathNode::kX + 4),
                    r.getFloat(sc::TaxiPathNode::kX + 8),
                },
            .flags = r.getUInt32(sc::TaxiPathNode::kFlags),
            .delaySeconds = r.getUInt32(sc::TaxiPathNode::kDelay),
        });
    }
    return out;
}

// ---- TransportAnimation --------------------------------------------------------------------------

TransportAnimation::TransportAnimation(std::vector<TransportAnimationKey> translation,
                                       std::vector<TransportRotationKey> rotation)
    : m_translation(std::move(translation)), m_rotation(std::move(rotation)) {}

std::uint32_t TransportAnimation::period() const { return m_translation.empty() ? 0 : m_translation.back().time; }

namespace {

// The client adds 2^32 to a negative signed value before feeding it to the x87 (0x009E23AC), keeping
// an unsigned leg length through its float arithmetic.
float unsignedAsFloat(std::uint32_t v) {
    const auto signedV = static_cast<std::int32_t>(v);
    return static_cast<float>(signedV < 0 ? static_cast<double>(v) : static_cast<double>(signedV));
}

std::uint32_t rounded(float v) { return static_cast<std::uint32_t>(std::lround(v)); }

} // namespace

std::uint32_t TransportAnimation::legMs(std::uint8_t state, std::uint32_t level) const {
    if (m_translation.empty()) {
        return 0;
    }
    if (level == 0) {
        return period();
    }
    return state == 0 ? level : period() - level; // 0x00710570: unsigned wrap for a level past the period
}

void TransportAnimation::initStop(std::uint32_t timeMs, std::uint8_t state, std::uint32_t level,
                                  std::uint16_t progress) {
    m_stop.state = state;
    m_stop.resume = 0;
    m_observedState = state;
    if (level == 0 || m_translation.empty()) {
        return;
    }
    // 0x007105D0: progress is the high half of GAMEOBJECT_DYNAMIC, /65535 (0x00A339E0) of the leg.
    const float elapsed = static_cast<float>(progress) * (1.0f / 65535.0f) * unsignedAsFloat(legMs(state, level));
    m_stop.base = timeMs - rounded(elapsed);
}

void TransportAnimation::stateChanged(std::uint32_t now, std::uint8_t oldState, std::uint8_t newState,
                                      std::uint32_t level) {
    if (level == 0 || m_translation.empty() || m_stop.state == newState) {
        return;
    }
    // 0x00710780: how far along its leg the old state was. For the other state its clock was started
    // for, 0x00710640's result starts at `level`; the ratio is over the old state's leg.
    std::uint32_t local = loopTime(now, oldState, level);
    if (oldState != 0) {
        if (local == 0) {
            local = period();
        }
        local -= level;
    }
    const float leg = unsignedAsFloat(legMs(oldState, level));
    const float ratio = unsignedAsFloat(local) / leg;
    m_stop.base = now;
    if (ratio < 0.95f) { // 0x00A0FF44: part way through, so run that part of the leg backwards
        // 0x00710891 stores the product as a float before subtracting 0.5 (0x00ADA96C).
        m_stop.resume = rounded(leg * ratio - 0.5f);
    } else {
        m_stop.state = newState;
        m_stop.resume = 0;
    }
}

std::uint32_t TransportAnimation::loopTime(std::uint32_t timeMs, std::uint8_t state, std::uint32_t level) const {
    if (m_translation.empty()) {
        return timeMs;
    }
    if (level == 0) {
        const std::uint32_t p = period();
        return p == 0 ? 0 : timeMs % p; // the client divides by zero for a single key at time 0
    }
    std::uint32_t t = timeMs - m_stop.base;
    if (state == m_stop.state) {
        t += m_stop.resume;
    } else if (t < m_stop.resume) {
        t = m_stop.resume - t;
    } else {
        t = 0;
    }
    if (m_stop.state == 0) {
        if (level < t) {
            return level; // waiting at the stop until the state changes
        }
    } else {
        t += level;
        if (period() <= t) {
            t = 0;
        }
    }
    return t;
}

std::uint32_t TransportAnimation::poseTime(std::uint32_t timeMs, std::uint8_t state, std::uint32_t level) {
    if (m_observedState == 0xFF) {
        m_observedState = state; // no callback before the first observation (initStop did the work)
    } else if (state != m_observedState) {
        stateChanged(timeMs, m_observedState, state, level);
        m_observedState = state;
    }
    std::uint32_t local = loopTime(timeMs, state, level);
    if (m_stop.resume != 0) {
        // 0x007106D0: a reversed leg ends at the stop in state 0, at key 0 in any other state; then
        // 0x0070DA40 starts the new state's leg at that time.
        const bool finished = m_stop.state == state && state == 0 ? local == level : local == 0;
        if (finished) {
            m_stop.state = state;
            m_stop.resume = 0;
            if (state == 0) {
                m_stop.base = timeMs - level;
                local = level;
            } else {
                m_stop.base = level - period() + timeMs;
                local = 0;
            }
        }
    }
    return local;
}

namespace {

// The key k with keys[k].time <= t < keys[next].time, next = (k + 1) wrapped, `end` giving the time
// a wrapped next ends at; nullopt when no pair spans t.
template <class Key>
std::optional<std::size_t> keyBefore(std::span<const Key> keys, std::uint32_t t, std::uint32_t wrapEnd) {
    for (std::size_t k = 0; k < keys.size(); ++k) {
        const std::size_t next = (k + 1) % keys.size();
        const std::uint32_t end = next == 0 ? wrapEnd : keys[next].time;
        if (keys[k].time <= t && t < end) {
            return k;
        }
    }
    return std::nullopt;
}

float keyFraction(std::uint32_t from, std::uint32_t to, std::uint32_t t) {
    return static_cast<float>(t - from) / static_cast<float>(to - from);
}

} // namespace

TransportAnimation::Pose TransportAnimation::at(std::uint32_t loopedMs, const glm::quat& parentRotation) const {
    Pose pose;
    if (m_translation.size() >= 2) {
        // A wrap from the last key to the first never spans a looped time (the first key's time is 0
        // in the data); the client's search treats it the same way.
        const std::span<const TransportAnimationKey> keys(m_translation);
        const std::size_t k = keyBefore(keys, loopedMs, keys.front().time).value_or(0);
        const auto& a = keys[k];
        const auto& b = keys[(k + 1) % keys.size()];
        const float f = b.time == a.time ? 0.0f : keyFraction(a.time, b.time, loopedMs);
        const glm::vec3 local = a.offset * (1.0f - f) + b.offset * f;
        pose.offset = parentRotation * local;
        pose.sequence = a.sequence;
    }
    if (m_rotation.size() >= 2) {
        // A rotation key wrapping to the first ends at the translation's period (0x0070DC10).
        const std::span<const TransportRotationKey> keys(m_rotation);
        const std::size_t k = keyBefore(keys, loopedMs, period()).value_or(0);
        const std::size_t next = (k + 1) % keys.size();
        const std::uint32_t end = next == 0 ? period() : keys[next].time;
        const float f = end == keys[k].time ? 0.0f : keyFraction(keys[k].time, end, loopedMs);
        // 0x00982460: shortest-arc slerp.
        pose.rotation = glm::slerp(keys[k].rotation, keys[next].rotation, f);
    }
    return pose;
}

TransportAnimation transportAnimation(const db::DbcStore<sc::TransportAnimation>& translation,
                                      const db::DbcStore<sc::TransportRotation>& rotation, std::uint32_t entry) {
    std::vector<TransportAnimationKey> keys;
    {
        const auto [first, count] =
            keyedRun(translation, static_cast<std::int32_t>(entry), sc::TransportAnimation::kTransport);
        keys.reserve(count);
        for (std::uint32_t i = first; i < first + count; ++i) {
            const db::RecordView r = translation.file()->record(i);
            keys.push_back(TransportAnimationKey{
                .time = r.getUInt32(sc::TransportAnimation::kTime),
                .offset =
                    {
                        r.getFloat(sc::TransportAnimation::kPosition),
                        r.getFloat(sc::TransportAnimation::kPosition + 4),
                        r.getFloat(sc::TransportAnimation::kPosition + 8),
                    },
                .sequence = r.getUInt32(sc::TransportAnimation::kSequence),
            });
        }
    }
    std::vector<TransportRotationKey> rotations;
    {
        const auto [first, count] =
            keyedRun(rotation, static_cast<std::int32_t>(entry), sc::TransportRotation::kTransport);
        rotations.reserve(count);
        for (std::uint32_t i = first; i < first + count; ++i) {
            const db::RecordView r = rotation.file()->record(i);
            const std::size_t q = sc::TransportRotation::kRotation;
            // x, y, z, w in the file; glm::quat takes w first.
            rotations.push_back(TransportRotationKey{
                .time = r.getUInt32(sc::TransportRotation::kTime),
                .rotation = glm::quat(r.getFloat(q + 12), r.getFloat(q), r.getFloat(q + 4), r.getFloat(q + 8)),
            });
        }
    }
    return {std::move(keys), std::move(rotations)};
}

} // namespace ow::world
