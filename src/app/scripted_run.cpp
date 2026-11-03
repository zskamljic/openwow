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
    due.click = o.click && once(o.click->after, t, m_clicked);
    due.loot = once(o.lootAfter, t, m_looted);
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
