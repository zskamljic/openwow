// The unit nameplate colour from a reaction (T-0174): moved out of hud.cpp's anonymous namespace so
// tests/reaction_test.cpp can check every reaction without a device.

#include "ow/app/reaction.hpp"

namespace ow::app {

namespace {

constexpr glm::vec4 kHostile{1.0f, 0.15f, 0.1f, 1.0f};
constexpr glm::vec4 kUnfriendly{1.0f, 0.5f, 0.0f, 1.0f};
constexpr glm::vec4 kNeutral{1.0f, 1.0f, 0.0f, 1.0f};
constexpr glm::vec4 kFriendly{0.25f, 1.0f, 0.25f, 1.0f};
constexpr glm::vec4 kFriendlyPlayer{0.35f, 0.6f, 1.0f, 1.0f};

} // namespace

glm::vec4 reactionColor(int reaction, bool player) {
    if (reaction <= kReactionHostile) {
        return kHostile;
    }
    if (reaction == kReactionUnfriendly) {
        return kUnfriendly;
    }
    if (reaction == kReactionNeutral) {
        return kNeutral;
    }
    return player ? kFriendlyPlayer : kFriendly;
}

} // namespace ow::app
