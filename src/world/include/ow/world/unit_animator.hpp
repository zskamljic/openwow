#pragma once

// A unit's animation clock, apart from the GPU: which sequence plays, its cross-fade from the last one,
// looping, rate, and a request waiting for its .anim keys. M2Renderer owns one per unit (T-0176).

#include "ow/core/function_ref.hpp"
#include "ow/formats/m2.hpp"
#include "ow/world/m2_animation.hpp"

#include <cstdint>
#include <optional>
#include <utility>

namespace ow::world {

class UnitAnimator {
public:
    enum class KeyStatus : std::uint8_t {
        Ready,
        Pending,
        Failed,
    };

    struct Pending {
        std::uint16_t animation = 0;
        std::size_t index = 0; // the sequence (not the data sequence: its blend time)
        bool loop = true;
        float rate = 1.0f;
    };

    UnitAnimator() = default;
    explicit UnitAnimator(const formats::M2Model& model) : m_model(&model) {}

    [[nodiscard]] bool hasAnimation(std::uint16_t animationId) const;
    // The model-only melee swing fallback: two-handed, one-handed, unarmed, whichever the model has.
    // A player's weapon chooses its swings through meleeSwingAnimations() instead (T-0459).
    [[nodiscard]] std::pair<std::uint16_t, std::uint16_t> swingAnimations() const;

    // Requests an animation. If already playing this animation, updates loop and rate without resetting
    // time or blend. Falls back to Stand (0) if animationId is missing from the model.
    // If checkKey is supplied, it is called with the resolved data sequence. If checkKey returns Pending,
    // the request is kept in pending until startPending() is called. If checkKey returns Failed, returns false.
    // Returns true if animationId was found in the model; false if fallback was used or neither was found.
    bool setAnimation(std::uint16_t animationId, bool loop = true, float rate = 1.0f,
                      std::optional<core::FunctionRef<KeyStatus(std::size_t dataSequence)>> checkKey = std::nullopt);

    [[nodiscard]] bool hasPending() const { return m_pending.has_value(); }
    [[nodiscard]] const std::optional<Pending>& pending() const { return m_pending; }
    void clearPending() { m_pending.reset(); }
    bool startPending();

    // Moves the clock on; units animate also off screen, so they stay in step.
    void advance(double dtMs);

    [[nodiscard]] bool isPlaying() const { return m_anim.has_value(); }
    // The animation it plays (the mapped one), nullopt before the first.
    [[nodiscard]] std::optional<std::uint16_t> animation() const {
        return m_anim ? std::optional(m_anim->animation) : std::nullopt;
    }
    [[nodiscard]] std::size_t sequence() const { return m_anim ? m_anim->sequence : 0; }
    [[nodiscard]] double time() const { return m_anim ? m_anim->time : 0.0; }
    [[nodiscard]] bool isLooping() const { return m_anim && m_anim->loop; }
    [[nodiscard]] float rate() const { return m_anim ? m_anim->rate : 1.0f; }

    [[nodiscard]] std::uint32_t duration() const;
    [[nodiscard]] bool finished() const;
    [[nodiscard]] float blendWeight() const;

    [[nodiscard]] AnimTime animTime(std::uint64_t globalMs) const;
    [[nodiscard]] std::optional<AnimBlend> animBlend(std::uint64_t globalMs) const;

private:
    void startAnimation(std::uint16_t animationId, std::size_t index, bool loop, float rate);

    struct Anim {
        std::uint16_t animation = 0;
        std::size_t sequence = 0; // data sequence
        double time = 0.0;        // ms into it
        bool loop = true;
        float rate = 1.0f;
        std::size_t fromSequence = 0; // cross-fade source
        double fromTime = 0.0;
        float blendLeft = 0.0f, blendTotal = 0.0f; // ms
    };

    const formats::M2Model* m_model = nullptr;
    std::optional<Anim> m_anim;
    std::optional<Pending> m_pending;
};

} // namespace ow::world
