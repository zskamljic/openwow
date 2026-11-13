#include "ow/app/scripted_run.hpp"

namespace ow::app {
namespace {

// Once, the first time `t` reaches `at`.
bool once(const std::optional<float>& at, float t, bool& done) {
    if (!at || done || t < *at) {
        return false;
    }
    done = true;
    return true;
}

} // namespace

ScriptedRun::Due ScriptedRun::due(float t) {
    const Options& o = *m_options;
    Due due;
    m_tabbed.resize(o.tabs.size(), false);
    for (std::size_t i = 0; i < o.tabs.size(); ++i) {
        if (!m_tabbed[i] && t >= o.tabs[i]) {
            m_tabbed[i] = true;
            due.tab = true;
        }
    }
    m_attacked.resize(o.attacks.size(), false);
    for (std::size_t i = 0; i < o.attacks.size(); ++i) {
        if (!m_attacked[i] && t >= o.attacks[i]) {
            m_attacked[i] = true;
            due.attackNearest = true;
        }
    }
    if (o.castEvery && t >= *o.castEvery && t >= m_nextCast) {
        due.castSlot = true;
        m_nextCast = t + *o.castEvery;
    }
    due.releaseSpirit = once(o.releaseAfter, t, m_released);
    due.sitStand = once(o.sitAfter, t, m_sat);
    due.castSpell = o.castSpell && once(o.castSpell->after, t, m_castSpell);
    due.petAction = o.petAction && once(o.petAction->after, t, m_petAction);
    m_rightClicked.resize(o.rightClicks.size(), false);
    for (std::size_t i = 0; i < o.rightClicks.size(); ++i) {
        if (!m_rightClicked[i] && t >= o.rightClicks[i].after) {
            m_rightClicked[i] = true;
            due.rightClicks.push_back(o.rightClicks[i].what);
        }
    }
    m_clicked.resize(o.clicks.size(), false);
    for (std::size_t i = 0; i < o.clicks.size(); ++i) {
        if (!m_clicked[i] && t >= o.clicks[i].after) {
            m_clicked[i] = true;
            due.clicks.push_back(o.clicks[i].what);
        }
    }
    m_keyed.resize(o.keyPresses.size(), false);
    for (std::size_t i = 0; i < o.keyPresses.size(); ++i) {
        if (!m_keyed[i] && t >= o.keyPresses[i].after) {
            m_keyed[i] = true;
            due.keys.push_back(o.keyPresses[i].what);
        }
    }
    m_typed.resize(o.typed.size(), false);
    for (std::size_t i = 0; i < o.typed.size(); ++i) {
        if (!m_typed[i] && t >= o.typed[i].after) {
            m_typed[i] = true;
            due.typed.push_back(o.typed[i].what);
        }
    }
    m_luaRan.resize(o.luaRuns.size(), false);
    for (std::size_t i = 0; i < o.luaRuns.size(); ++i) {
        if (!m_luaRan[i] && t >= o.luaRuns[i].after) {
            m_luaRan[i] = true;
            due.lua.push_back(o.luaRuns[i].what);
        }
    }
    m_looted.resize(o.loots.size(), false);
    for (std::size_t i = 0; i < o.loots.size(); ++i) {
        if (!m_looted[i] && t >= o.loots[i]) {
            m_looted[i] = true;
            due.loot = true;
        }
    }
    m_interacted.resize(o.interacts.size(), false);
    for (std::size_t i = 0; i < o.interacts.size(); ++i) {
        if (!m_interacted[i] && t >= o.interacts[i].after) {
            m_interacted[i] = true;
            due.interacts.push_back(o.interacts[i].what);
        }
    }
    due.command = o.commandAfter && once(o.commandAfter->after, t, m_commanded);
    const bool anythingToSay = o.sayText || o.yellText || !o.whisperTo.first.empty() || o.setAction;
    due.speak = anythingToSay && once(o.autoDelay, t, m_spoken);
    return due;
}

std::optional<float> ScriptedRun::faceOnce() {
    if (!m_options->face || m_faced) {
        return std::nullopt;
    }
    m_faced = true;
    return m_options->face;
}

} // namespace ow::app
