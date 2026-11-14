// Click-to-move as the client runs it (docs/re/click-to-move.md).

#include "ow/app/click_to_move.hpp"

#include "ow/app/targeting.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace ow::app {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;      // 0x009E8D34
constexpr float kTwoPi = 2.0f * kPi;                  // 0x009F193C
constexpr float kFacingTolerance = 0.001f;            // 0x009E1134 (also the ms -> s factor)
constexpr float kDegrees = 0.017453292f;              // 0x009E2B40
constexpr float kTurnRate = 800.0f * kDegrees;        // 0x00A1DF2C
constexpr float kTurnRateBehind = 1200.0f * kDegrees; // 0x00A34CE8: the target is behind us
constexpr float kBehindFrom = 2.0943952f;             // 0x00A0FF40, 120 degrees
constexpr float kBehindTo = 4.1887903f;               // 0x00A34CEC, 240 degrees
constexpr float kStoodStillSq = 7.7159e-6f;           // 0x00ADAA74 (bits 0x3701742E)
constexpr int kStuckUpdates = 4;                      // more than this many in a row: give up
constexpr float kPerRunSpeed = 1.0f / 7.0f;           // 0x00A1E90C: a speed as a multiple of the run speed
constexpr float kFollowRestart = 4.5f;                // 0x00A34CF0: a follow runs again this far away (x speed)

// orig: 0x004C5090 - into [0, 2pi).
float wrap(float angle) {
    angle = std::fmod(angle, kTwoPi);
    return angle < 0.0f ? angle + kTwoPi : angle;
}

float distanceSq(const glm::vec3& a, const glm::vec3& b) {
    const glm::vec3 d = a - b;
    return glm::dot(d, d);
}

const ClickToMoveRule& rule(ClickToMoveAction action) { return kClickToMoveRules.at(std::to_underlying(action)); }

} // namespace

float clickToMoveNpcArrival(float targetCombatReach) { return targetCombatReach * 0.5f + 2.0f; }

float clickToMoveLootArrival(float meleeRange) { return meleeRange - 4.0f / 3.0f; }

float clickToMoveSkinArrival(float spellMaxRange) { return spellMaxRange * 0.9f; }

void ClickToMove::stop() {
    if (m_action == ClickToMoveAction::Follow) {
        m_followEnded = true;
    }
    m_action = ClickToMoveAction::None;
}

bool ClickToMove::start(ClickToMoveAction action, std::uint64_t guid, const glm::vec3& targetPosition, float arrival,
                        const Mover& mover, std::uint32_t nowMs, float facing) {
    stop();
    if (action == ClickToMoveAction::None) {
        return false;
    }
    const auto& r = rule(action);
    // orig: 0x00715C70 - always the 3D distance here, whatever we are doing.
    if (r.moves && r.maxDistanceSq != 0.0f && r.maxDistanceSq <= distanceSq(targetPosition, mover.position)) {
        return false;
    }
    m_action = action;
    m_guid = guid;
    m_destination = targetPosition;
    m_facing = facing;
    m_lastMs = nowMs;
    m_lastPosition = mover.position;
    m_turnRate = kPi;
    m_arrival = arrival;
    m_stuck = 0;
    m_faced = false;
    return true;
}

std::optional<float> ClickToMove::turn(float facing, float wanted, float maxStep) {
    const float diff = wrap(wanted - facing);
    if (std::abs(diff) < kFacingTolerance || std::abs(diff - kTwoPi) < kFacingTolerance) {
        return std::nullopt;
    }
    if (m_turnRate == kPi) { // the first turn chooses the rate
        m_turnRate = (diff <= kBehindFrom || diff >= kBehindTo) ? kTurnRate : kTurnRateBehind;
    }
    const bool left = diff <= kPi;
    const float step = std::min(left ? diff : kTwoPi - diff, maxStep);
    return wrap(left ? facing + step : facing - step);
}

// orig: 0x007317A0's end - a follow that stopped runs again only once the leader is further than 4.5 yards
// (at the run speed of 7; scaled by our speed, at least 1x), in 3D; the other actions run at once.
bool ClickToMove::runs(const Mover& mover, float away3) const {
    if (m_action == ClickToMoveAction::Follow && !mover.moving) {
        const float restart = std::max(1.0f, mover.speed * kPerRunSpeed) * kFollowRestart;
        return restart * restart < away3;
    }
    return true;
}

bool ClickToMove::tooStuck() { return ++m_stuck > kStuckUpdates; }

glm::vec3 ClickToMove::destination(bool towardFacing, const std::optional<glm::vec3>& targetPosition) const {
    if (fixedDestination()) {
        return m_destination;
    }
    if (!towardFacing && targetPosition) {
        return *targetPosition;
    }
    return {};
}

ClickToMove::Step ClickToMove::arrive(Step step, const Mover& mover, const std::optional<glm::vec3>& targetPosition) {
    if (m_action == ClickToMoveAction::Follow) {
        // orig: 0x0072B3A0's default - only the run stops (0x0071AEE0); the follow goes on.
        return step;
    }
    // orig: 0x0072B3A0 - the guid goes to the action's "do it when we stand" slot, and 0x007272C0(1, 1) turns
    // us at once to the object, when there is one (not for a place), and stops.
    step.arrival = Arrival{.action = m_action, .guid = m_guid};
    step.facing = targetPosition ? std::optional(angleTo(mover.position, *targetPosition)) : std::nullopt;
    stop();
    return step;
}

ClickToMove::Step ClickToMove::update(const Mover& mover, const std::optional<glm::vec3>& targetPosition,
                                      std::uint32_t nowMs) {
    Step step;
    if (!active()) {
        return step;
    }
    // orig: 0x007317A0's first switch - 2 and 8 have no place (it stays 0, 0, 0) and turn to the stored facing; 4
    // and 10 go to the stored place; the others need their object.
    const bool towardFacing = m_action == ClickToMoveAction::TurnOnly || m_action == ClickToMoveAction::Action8;
    if (!towardFacing && !fixedDestination() && !targetPosition) {
        stop();
        return step;
    }
    const auto& r = rule(m_action);
    const glm::vec3 target = destination(towardFacing, targetPosition);
    const glm::vec3 last = std::exchange(m_lastPosition, mover.position);
    const float away3 = distanceSq(mover.position, target);
    const glm::vec2 flat{mover.position.x - target.x, mover.position.y - target.y};
    const float away = mover.swimsOrFlies ? away3 : glm::dot(flat, flat);
    if (r.moves && r.maxDistanceSq != 0.0f && r.maxDistanceSq <= away) {
        stop();
        return step;
    }
    // Facing it and still getting further away: something carries us off, or the way is blocked.
    bool stuck = false;
    const bool noAwayCheck = m_action == ClickToMoveAction::TurnOnly || m_action == ClickToMoveAction::Follow ||
                             m_action == ClickToMoveAction::Npc || m_action == ClickToMoveAction::Action8;
    if (r.moves && m_faced && !noAwayCheck && distanceSq(last, target) < away3) {
        stuck = true;
        if (tooStuck()) {
            stop();
            return step;
        }
    }
    const float dt = static_cast<float>(nowMs - m_lastMs) * kFacingTolerance;
    m_lastMs = nowMs;
    const float wanted = wrap(towardFacing ? m_facing : angleTo(mover.position, target));
    step.facing = turn(mover.facing, wanted, std::fmod(m_turnRate * dt, kTwoPi));
    const bool turning = step.facing.has_value();
    if (!turning) {
        if (m_action == ClickToMoveAction::TurnOnly) {
            stop(); // orig: 0x007317A0 - turned: 0x007272C0(0, 1)
            return step;
        }
        m_faced = true;
    }
    if (!r.moves) {
        return step;
    }
    if (mover.moving && !turning && r.stuckCheck && distanceSq(mover.position, last) < kStoodStillSq) {
        stuck = true;
        if (tooStuck()) {
            stop();
            return step;
        }
    }
    // A place's half yard grows with our speed, at least 1x the run speed of 7 (0x00A1E90C).
    const float arrival =
        m_action == ClickToMoveAction::Point ? m_arrival * std::max(1.0f, mover.speed * kPerRunSpeed) : m_arrival;
    if (!r.noArrival && away <= arrival * arrival) {
        return arrive(step, mover, targetPosition);
    }
    if (!stuck) {
        m_stuck = 0;
    }
    step.forward = runs(mover, away3);
    return step;
}

} // namespace ow::app
