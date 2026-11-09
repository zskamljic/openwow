#pragma once

// The command line's stand-ins for a player at the keyboard, for unattended runs: --tab-after,
// --attack-after, --loot-after, --cast-every, --release-after, --sit-after, --say/--yell/--whisper and --face. This
// says what is due when; main.cpp presses the keys.

#include "ow/app/options.hpp"

#include <optional>

namespace ow::app {

class ScriptedRun {
public:
    explicit ScriptedRun(const Options& options) : m_options(&options) {}

    struct Due {
        bool tab = false, attackNearest = false, castSlot = false, releaseSpirit = false, sitStand = false,
             speak = false, castSpell = false, petAction = false, loot = false, command = false, interact = false;
        std::vector<glm::vec2> clicks;  // --click-after: the ones due now, in the order given
        std::vector<std::string> keys;  // --press-key-after: likewise
        std::vector<std::string> typed; // --type-after: likewise
        std::vector<std::string> lua;   // --lua-after: likewise
    };
    // What is due `t` seconds after the HUD came up. Each one fires once, except --cast-every, which
    // fires every S seconds; --release-after counts from the same start as --attack-after; --sit-after
    // presses X once.
    [[nodiscard]] Due due(float t);
    // --face: the heading (degrees) to turn the character to, once.
    [[nodiscard]] std::optional<float> faceOnce();

private:
    const Options* m_options;
    bool m_tabbed = false, m_attacked = false, m_released = false, m_sat = false, m_spoken = false, m_faced = false;
    bool m_castSpell = false, m_petAction = false, m_looted = false, m_commanded = false, m_interacted = false;
    float m_nextCast = 0.0f;
    std::vector<bool> m_clicked; // per --click-after
    std::vector<bool> m_keyed;   // per --press-key-after
    std::vector<bool> m_typed;   // per --type-after
    std::vector<bool> m_luaRan;  // per --lua-after
};

} // namespace ow::app
