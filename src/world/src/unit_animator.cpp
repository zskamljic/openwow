#include "ow/world/unit_animator.hpp"

#include "ow/world/player.hpp" // anim:: constants for melee swings

#include <algorithm>
#include <cmath>

namespace ow::world {

bool UnitAnimator::hasAnimation(std::uint16_t animationId) const {
    return m_model != nullptr && m_model->findSequence(animationId).has_value();
}

std::pair<std::uint16_t, std::uint16_t> UnitAnimator::swingAnimations() const {
    // Preferred order: two-handed, one-handed, unarmed. When only one of them is there, both
    // halves are that one, so the unit keeps swinging instead of standing still.
    for (const auto first : {anim::kAttack2, anim::kAttack1, anim::kAttackUnarmed}) {
        if (!hasAnimation(first)) {
            continue;
        }
        const auto second = (first == anim::kAttack2) ? anim::kAttack1 : anim::kAttackUnarmed;
        return {first, hasAnimation(second) ? second : first};
    }
    return {0, 0};
}

SequenceVariation chooseSequenceVariation(const formats::M2Model& model, std::size_t sequence, std::uint32_t roll) {
    // orig: 0x00826E60. Frequencies are unsigned dword weights; HumanMale's Stand chain is 9830/2184/2184/18569,
    // which fills rand()'s whole [0, 0x7FFF] range. A roll past every bucket returns without changing the
    // out sequence (only its link count), so keep the base here too. The count bounds a malformed cycle
    // the client would loop on forever.
    const std::size_t base = sequence;
    std::size_t current = sequence;
    std::uint32_t links = 0;
    while (current < model.sequences.size() && links <= model.sequences.size()) {
        const auto& seq = model.sequences[current];
        const std::uint32_t frequency = seq.frequency;
        if (roll < frequency) {
            return {.sequence = current, .index = static_cast<std::uint16_t>(links)};
        }
        roll -= frequency;
        const auto next = seq.variationNext;
        ++links;
        if (next < 0 || static_cast<std::size_t>(next) >= model.sequences.size()) {
            break;
        }
        current = static_cast<std::size_t>(next);
    }
    return {.sequence = base, .index = static_cast<std::uint16_t>(links)};
}

std::uint32_t UnitAnimator::nextVariationRoll() {
    // orig: MSVC rand @ 0x0088B867 (0x343FD / 0x269EC3, top 15 bits). The client seeds its CRT once;
    // our animators carry their own state so parallel instances cannot race on a shared generator.
    m_variationSeed = m_variationSeed * 0x343FDu + 0x269EC3u;
    return (m_variationSeed >> 16) & 0x7FFFu;
}

bool UnitAnimator::setAnimation(std::uint16_t animationId, bool loop, float rate,
                                std::optional<core::FunctionRef<KeyStatus(std::size_t dataSequence)>> checkKey,
                                std::optional<std::uint32_t> variationRoll) {
    if (m_model == nullptr) {
        return false;
    }
    if (m_anim.has_value() && m_anim->animation == animationId) {
        m_anim->loop = loop;
        m_anim->rate = rate;
        m_pending.reset();
        return true;
    }
    auto index = m_model->findSequence(animationId);
    const bool found = index.has_value();
    if (!index) {
        index = m_model->findSequence(0);
    }
    if (!index) {
        return false;
    }

    // Client order (0x00831FC0): map the animation id, then pick a variationNext member by
    // frequency, then load that sequence's keys (aliases resolved inside the loader).
    const auto variation = chooseSequenceVariation(*m_model, *index, variationRoll.value_or(nextVariationRoll()));

    if (checkKey) {
        const auto status = (*checkKey)(m_model->dataSequence(variation.sequence));
        if (status == KeyStatus::Pending) {
            m_pending = Pending{
                .animation = animationId,
                .index = variation.sequence,
                .variation = variation.index,
                .loop = loop,
                .rate = rate,
            };
            return found;
        }
        if (status == KeyStatus::Failed) {
            return false;
        }
    }

    m_pending.reset();
    startAnimation(animationId, variation.sequence, variation.index, loop, rate);
    return found;
}

void UnitAnimator::startAnimation(std::uint16_t animationId, std::size_t index, std::uint16_t variation, bool loop,
                                  float rate) {
    if (m_model == nullptr) {
        return;
    }
    const std::size_t seq = m_model->dataSequence(index);
    Anim next{
        .animation = animationId,
        .sequence = seq,
        .variation = variation,
        .loop = loop,
        .rate = rate,
    };
    if (m_anim.has_value()) {
        next.fromSequence = m_anim->sequence;
        next.fromTime = m_anim->time;
        next.blendTotal = next.blendLeft =
            index < m_model->sequences.size() ? static_cast<float>(m_model->sequences[index].blendTime) : 0.0f;
    }
    m_anim = next;
    m_pending.reset();
}

bool UnitAnimator::startPending() {
    if (!m_pending.has_value()) {
        return false;
    }
    const auto p = *m_pending;
    m_pending.reset();
    startAnimation(p.animation, p.index, p.variation, p.loop, p.rate);
    return true;
}

void UnitAnimator::freeze(bool on, std::optional<double> atMs) {
    m_frozen = on;
    if (on && m_anim && atMs) {
        m_anim->time = std::min(*atMs, static_cast<double>(duration()));
        m_anim->blendLeft = 0.0f;
    }
}

void UnitAnimator::advance(double dtMs) {
    m_fired.clear();
    if (!m_anim.has_value() || m_frozen) {
        return;
    }
    auto& a = *m_anim;
    const auto durationFor = [this](std::size_t s) {
        return (m_model != nullptr && s < m_model->sequences.size())
                   ? static_cast<double>(m_model->sequences[s].duration)
                   : 0.0;
    };
    const auto step = [&](double& time, std::size_t s, bool loop) {
        time += dtMs * a.rate;
        const double d = durationFor(s);
        if (d <= 0.0) {
            time = 0.0;
        } else if (loop) {
            time = std::fmod(time, d);
        } else {
            time = std::min(time, d);
        }
    };
    const double before = a.time;
    step(a.time, a.sequence, a.loop);
    fireEvents(before, dtMs * a.rate, durationFor(a.sequence));
    if (a.blendLeft > 0.0f) {
        step(a.fromTime, a.fromSequence, true);
        a.blendLeft = std::max(0.0f, a.blendLeft - static_cast<float>(dtMs));
    }
}

// orig: 0x00830FB0 - an event fires when the playing sequence's time passes one of its keys: key + n * duration in
// (before, before + step], over every loop period the step spans; an event on a global sequence uses key array 0.
// Only the primary animation's events: the client filters an animation slot other than 0 by bone (not done, the
// units here play one slot).
void UnitAnimator::fireEvents(double before, double step, double duration) {
    if (m_model == nullptr || step <= 0.0 || !m_anim) {
        return;
    }
    const double after = before + step;
    for (const auto& e : m_model->events) {
        const std::size_t keysAt = e.globalSequence != -1 ? 0 : m_anim->sequence;
        if (keysAt >= e.times.size()) {
            continue;
        }
        const bool loops = m_anim->loop && duration > 0.0;
        for (const auto key : e.times[keysAt]) {
            // Loop period n holds the key at key + n * duration; a sequence that does not loop has only period 0.
            for (std::uint32_t n = 0;; ++n) {
                const double t = key + (n * duration);
                if (t > after) {
                    break;
                }
                if (t > before) {
                    m_fired.push_back(e.id);
                }
                if (!loops) {
                    break;
                }
            }
        }
    }
}

std::uint32_t UnitAnimator::duration() const {
    if (!m_anim.has_value() || m_model == nullptr) {
        return 0;
    }
    const auto& seqs = m_model->sequences;
    return m_anim->sequence < seqs.size() ? seqs[m_anim->sequence].duration : 0;
}

bool UnitAnimator::finished() const {
    if (!m_anim.has_value() || m_anim->loop) {
        return false;
    }
    return m_anim->time >= static_cast<double>(duration());
}

float UnitAnimator::blendWeight() const {
    if (!m_anim.has_value() || m_anim->blendTotal <= 0.0f || m_anim->blendLeft <= 0.0f) {
        return 0.0f;
    }
    return m_anim->blendLeft / m_anim->blendTotal;
}

AnimTime UnitAnimator::animTime(std::uint64_t globalMs) const {
    if (!m_anim.has_value()) {
        return {};
    }
    return AnimTime{
        .sequence = m_anim->sequence,
        .time = static_cast<std::uint32_t>(m_anim->time),
        .global = globalMs,
    };
}

std::optional<AnimBlend> UnitAnimator::animBlend(std::uint64_t globalMs) const {
    const float weight = blendWeight();
    if (weight <= 0.0f || !m_anim.has_value()) {
        return std::nullopt;
    }
    return AnimBlend{
        .from =
            AnimTime{
                .sequence = m_anim->fromSequence,
                .time = static_cast<std::uint32_t>(m_anim->fromTime),
                .global = globalMs,
            },
        .weight = weight,
    };
}

} // namespace ow::world
