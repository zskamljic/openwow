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

// The times in `at` that have come, each once: true when any did.
template <typename Times> bool markDue(const Times& at, std::vector<bool>& done, float t) {
    done.resize(at.size(), false);
    bool any = false;
    for (std::size_t i = 0; i < at.size(); ++i) {
        if (!done[i] && t >= at[i]) {
            done[i] = true;
            any = true;
        }
    }
    return any;
}

// The items whose `after` has come, each once: their `what`, in order.
template <typename Items, typename Out>
void collectDue(const Items& items, std::vector<bool>& done, float t, Out& out) {
    done.resize(items.size(), false);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!done[i] && t >= items[i].after) {
            done[i] = true;
            out.push_back(items[i].what);
        }
    }
}

} // namespace

ScriptedRun::Due ScriptedRun::due(float t) {
    const Options& o = *m_options;
    Due due;
    due.tab = markDue(o.tabs, m_tabbed, t);
    due.attackNearest = markDue(o.attacks, m_attacked, t);
    if (o.castEvery && t >= *o.castEvery && t >= m_nextCast) {
        due.castSlot = true;
        m_nextCast = t + *o.castEvery;
    }
    due.releaseSpirit = once(o.releaseAfter, t, m_released);
    due.sitStand = once(o.sitAfter, t, m_sat);
    due.castSpell = o.castSpell && once(o.castSpell->after, t, m_castSpell);
    due.petAction = o.petAction && once(o.petAction->after, t, m_petAction);
    collectDue(o.rightClicks, m_rightClicked, t, due.rightClicks);
    collectDue(o.clicks, m_clicked, t, due.clicks);
    collectDue(o.hovers, m_hovered, t, due.hovers);
    collectDue(o.keyPresses, m_keyed, t, due.keys);
    collectDue(o.typed, m_typed, t, due.typed);
    collectDue(o.luaRuns, m_luaRan, t, due.lua);
    due.loot = markDue(o.loots, m_looted, t);
    collectDue(o.interacts, m_interacted, t, due.interacts);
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
