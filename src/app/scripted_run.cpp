#include "ow/app/scripted_run.hpp"

namespace ow::app {
namespace {

// Once, the first time `t` reaches `at`.
bool once(const std::optional<float>& at, float t, bool& done) {
    if (!at || done || t < *at) return false;
    done = true;
    return true;
}

} // namespace

ScriptedRun::Due ScriptedRun::due(float t) {
    const Options& o = *m_options;
    Due due;
    due.tab = once(o.tabAfter, t, m_tabbed);
    due.attackNearest = once(o.attackAfter, t, m_attacked);
    if (o.castEvery && t >= *o.castEvery && t >= m_nextCast) {
        due.castSlot = true;
        m_nextCast = t + *o.castEvery;
    }
    due.releaseSpirit = once(o.releaseAfter, t, m_released);
    due.sitStand = once(o.sitAfter, t, m_sat);
    due.castSpell = o.castSpell && once(o.castSpell->after, t, m_castSpell);
    due.petAction = o.petAction && once(o.petAction->after, t, m_petAction);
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
    due.loot = once(o.lootAfter, t, m_looted);
    due.interact = o.interactAfter && once(o.interactAfter->after, t, m_interacted);
    due.command = o.commandAfter && once(o.commandAfter->after, t, m_commanded);
    const bool anythingToSay = o.sayText || o.yellText || !o.whisperTo.first.empty() || o.setAction;
    due.speak = anythingToSay && once(o.autoDelay, t, m_spoken);
    return due;
}

std::optional<float> ScriptedRun::faceOnce() {
    if (!m_options->face || m_faced) return std::nullopt;
    m_faced = true;
    return m_options->face;
}

} // namespace ow::app
