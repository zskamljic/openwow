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
             speak = false, castSpell = false, petAction = false, loot = false, command = false;
        std::vector<glm::vec2> clicks;      // --click-after: the ones due now, in the order given
        std::vector<glm::vec2> rightClicks; // --right-click-after: likewise
        std::vector<glm::vec2> hovers;      // --hover-after: likewise
        std::vector<std::string> keys;      // --press-key-after: likewise
        std::vector<std::string> typed;     // --type-after: likewise
        std::vector<std::string> lua;       // --lua-after: likewise
        std::vector<std::string> interacts; // --interact-after: likewise
    };
    // What is due `t` seconds after the HUD came up. Each one fires once, except --cast-every, which
    // fires every S seconds; --release-after counts from the same start as --attack-after; --sit-after
    // presses X once.
    [[nodiscard]] Due due(float t);
    // --face: the heading (degrees) to turn the character to, once.
    [[nodiscard]] std::optional<float> faceOnce();

private:
    const Options* m_options;
    bool m_released = false, m_sat = false, m_spoken = false, m_faced = false;
    bool m_castSpell = false, m_petAction = false, m_commanded = false;
    float m_nextCast = 0.0f;
    std::vector<bool> m_clicked;      // per --click-after
    std::vector<bool> m_rightClicked; // per --right-click-after
    std::vector<bool> m_hovered;      // per --hover-after
    std::vector<bool> m_keyed;        // per --press-key-after
    std::vector<bool> m_typed;        // per --type-after
    std::vector<bool> m_luaRan;       // per --lua-after
    std::vector<bool> m_interacted;   // per --interact-after
    std::vector<bool> m_tabbed;       // per --tab-after
    std::vector<bool> m_attacked;     // per --attack-after
    std::vector<bool> m_looted;       // per --loot-after
};

} // namespace ow::app
