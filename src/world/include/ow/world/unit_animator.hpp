#pragma once

// A unit's animation clock, apart from the GPU: which sequence plays, its cross-fade from the last one,
// looping, rate, and a request waiting for its .anim keys. M2Renderer owns one per unit (T-0176).

#include "ow/core/function_ref.hpp"
#include "ow/formats/m2.hpp"
#include "ow/world/m2_animation.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ow::world {

// Which member of an animation's variationNext chain plays. `sequence` is the mapped M2 sequence index;
// `index` is the number of links walked, stored as the animation's playback "frame" by the client
// (CM2Model's animation record +0x94). orig: CM2Model_ChooseSequenceVariation @ 0x00826E60.
struct SequenceVariation {
    std::size_t sequence = 0;
    std::uint16_t index = 0;
};

// Weighted pick over `sequence` and its variationNext links: each sequence's frequency is a bucket out
// of the client's 32768-sided rand(). A roll past the last bucket leaves the base sequence selected
// (the client returns without writing its out sequence). orig: 0x00826E60, called from 0x00831FC0
// and 0x00832AB0. `roll` is in [0, 0x7FFF].
[[nodiscard]] SequenceVariation chooseSequenceVariation(const formats::M2Model& model, std::size_t sequence,
                                                        std::uint32_t roll);

// A model event a unit's animation passed (M2Renderer::firedUnitEvents): the world unit and the event's id.
struct FiredUnitEvent {
    std::uint32_t unit = 0;
    std::uint32_t id = 0; // "$CSL" as 0x4C534324
};

// A key bone's one-shot that played out (M2Renderer::endedUnitLayers): the world unit, the key bone, the animation.
struct UnitLayerEnd {
    std::uint32_t unit = 0;
    std::uint32_t keyBone = 0;
    std::uint16_t animation = 0;
};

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
        std::uint16_t variation = 0;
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
    // time or blend. Falls back to Stand (0) if animationId is missing from the model. A new request picks
    // a variationNext member by frequency (orig: 0x00826E60); tests can supply the exact rand() roll.
    // If checkKey is supplied, it is called with the resolved data sequence. If checkKey returns Pending,
    // the request is kept in pending until startPending() is called. If checkKey returns Failed, returns false.
    // Returns true if animationId was found in the model; false if fallback was used or neither was found.
    bool setAnimation(std::uint16_t animationId, bool loop = true, float rate = 1.0f,
                      std::optional<core::FunctionRef<KeyStatus(std::size_t dataSequence)>> checkKey = std::nullopt,
                      std::optional<std::uint32_t> variationRoll = std::nullopt);

    // A looping animation has finished a cycle in the last advance(). The client then re-plays the unit's animation
    // (CM2Model tick 0x00832260 -> 0x0082E790 queues the unit's end callback 0x0073C090 -> 0x0073BBD0 ->
    // CGUnit_C_OnAnimationEnded 0x0073B510 -> CGUnit_C_RefreshAnimation -> CM2Model_SetAnimation), so every cycle
    // of an idle Stand picks its variation anew; replay() does that. Models without a unit callback (doodads) keep
    // their variation.
    [[nodiscard]] bool cycleEnded() const { return m_cycleEnded; }
    // Re-requests the playing animation after a cycle end: a new variation pick and a cross-fade, as setAnimation
    // for a different animation. Does nothing unless cycleEnded().
    bool replay(std::optional<core::FunctionRef<KeyStatus(std::size_t dataSequence)>> checkKey = std::nullopt,
                std::optional<std::uint32_t> variationRoll = std::nullopt);

    [[nodiscard]] bool hasPending() const { return m_pending.has_value(); }
    [[nodiscard]] const std::optional<Pending>& pending() const { return m_pending; }
    void clearPending() { m_pending.reset(); }
    bool startPending();

    // Moves the clock on; units animate also off screen, so they stay in step.
    void advance(double dtMs);
    // Holds the playing animation (at `atMs`, at most its length, when given) until unfrozen (orig: a kit's
    // CharProc 11, 0x006F80B0 -> 0x00735BB0 sets the time, 0x00735DD0 stops the model).
    void freeze(bool on, std::optional<double> atMs = std::nullopt);
    [[nodiscard]] bool frozen() const { return m_frozen; }
    // The ids of the model events ("$CSL" as 0x4C534324) the last advance() passed, in key order per event.
    [[nodiscard]] std::span<const std::uint32_t> firedEvents() const { return m_fired; }

    // A one-shot on one key bone and the bones under it (orig: the CM2Model animation record of that bone's slot, set
    // by CM2Model_SetAnimation with the key bone, 0x00735820), while the rest keeps its animation: the upper body's
    // emote on key bone 4 (SpineLow; CGUnit_C_PlayAnimation 0x007385C0 at 0x00738B84 plays EmoteEat there), the arms'
    // sheath animations on key bones 3 and 2 (0x00736B60). A bone takes the layer of its nearest key-bone ancestor.
    // It plays once from its start, without a cross-fade (not modelled: the slot's own blend), and ends with its
    // sequence (layerEnds), when that part follows the whole body again. `countsAsStart`: a PlayAnimation start
    // (starts()). With its keys still loading (checkKey Pending) it waits for them (startLayerPending). Returns
    // false (nothing changes) when the model lacks it or its keys failed, or for a key bone past kMaxKeyBone.
    static constexpr std::uint32_t kMaxKeyBone = 7;
    // `loop`, `startMs`: the key bone set taking the whole model's looping animation where it is
    // (CGUnit_C_PlayAnimation copies the record with its time, T-0630); a loop never ends.
    bool playLayer(std::uint32_t keyBone, std::uint16_t animationId, bool countsAsStart,
                   std::optional<core::FunctionRef<KeyStatus(std::size_t dataSequence)>> checkKey = std::nullopt,
                   bool loop = false, double startMs = 0.0);
    // The key bone set follows the whole model again, without an end report (orig: 0x00832840 on the key bone).
    void stopLayer(std::uint32_t keyBone);
    [[nodiscard]] bool layerLoops(std::uint32_t keyBone) const;
    [[nodiscard]] double layerTime(std::uint32_t keyBone) const;
    // Moves the whole model's animation to `ms` (the whole model taking the key bone set's animation where it is).
    void seek(double ms);
    [[nodiscard]] std::optional<std::size_t> layerPendingSequence(std::uint32_t keyBone) const;
    void startLayerPending(std::uint32_t keyBone);
    void clearLayerPending(std::uint32_t keyBone);
    [[nodiscard]] std::optional<std::uint16_t> layerAnimation(std::uint32_t keyBone) const;
    // The animation the layer was last started with: the one waiting for its keys, else layerAnimation (the client's
    // record of the part, which a start sets whether or not the keys are there).
    [[nodiscard]] std::optional<std::uint16_t> layerStarted(std::uint32_t keyBone) const;
    // The layer's sequence time, nullopt when that part follows the whole body.
    [[nodiscard]] std::optional<AnimTime> layerAnimTime(std::uint32_t keyBone, std::uint64_t globalMs) const;
    [[nodiscard]] std::uint32_t layerDuration(std::uint32_t keyBone) const;
    // The layers that played out in the last advance() (orig: the end callback CGUnit_C_OnModelAnimationEnd 0x0073BBD0
    // with that slot's bone and stillPlaying 0).
    struct LayerEnd {
        std::uint32_t keyBone = 0;
        std::uint16_t animation = 0;
    };
    [[nodiscard]] std::span<const LayerEnd> layerEnds() const { return m_layerEnds; }

    // The upper body's (key bone 4) one-shot, a PlayAnimation start.
    bool playUpper(std::uint16_t animationId,
                   std::optional<core::FunctionRef<KeyStatus(std::size_t dataSequence)>> checkKey = std::nullopt) {
        return playLayer(kUpperKeyBone, animationId, true, checkKey);
    }
    [[nodiscard]] std::optional<std::size_t> upperPendingSequence() const {
        return layerPendingSequence(kUpperKeyBone);
    }
    void startUpperPending() { startLayerPending(kUpperKeyBone); }
    void clearUpperPending() { clearLayerPending(kUpperKeyBone); }
    [[nodiscard]] std::optional<std::uint16_t> upperAnimation() const { return layerAnimation(kUpperKeyBone); }
    [[nodiscard]] std::optional<AnimTime> upperAnimTime(std::uint64_t globalMs) const {
        return layerAnimTime(kUpperKeyBone, globalMs);
    }
    [[nodiscard]] std::uint32_t upperDuration() const { return layerDuration(kUpperKeyBone); }
    // What the key bone plays: the upper body's animation, else the whole body's (orig: CGUnit_C_CurrentAnimation
    // 0x00717260 reads the key bone's animation record, bone 0's without the key bone).
    [[nodiscard]] std::optional<std::uint16_t> currentAnimation() const {
        const auto upper = upperAnimation();
        return upper ? upper : animation();
    }

    [[nodiscard]] bool isPlaying() const { return m_anim.has_value(); }
    // How many animations have started (each start of a sequence: a new animation, a replay, a pending one once its
    // keys are in), so a caller can act once per start, as CGUnit_C_PlayAnimation's end does (FUN_00738180).
    [[nodiscard]] std::uint32_t starts() const { return m_starts; }
    // The animation it plays (the mapped one), nullopt before the first.
    [[nodiscard]] std::optional<std::uint16_t> animation() const {
        return m_anim ? std::optional(m_anim->animation) : std::nullopt;
    }
    [[nodiscard]] std::size_t sequence() const { return m_anim ? m_anim->sequence : 0; }
    [[nodiscard]] std::uint16_t variation() const { return m_anim ? m_anim->variation : 0; }
    [[nodiscard]] double time() const { return m_anim ? m_anim->time : 0.0; }
    [[nodiscard]] bool isLooping() const { return m_anim && m_anim->loop; }
    [[nodiscard]] float rate() const { return m_anim ? m_anim->rate : 1.0f; }

    [[nodiscard]] std::uint32_t duration() const;
    // The length of `animationId`'s first sequence in the model (0 without it).
    [[nodiscard]] std::uint32_t durationOf(std::uint16_t animationId) const;
    [[nodiscard]] bool finished() const;
    [[nodiscard]] float blendWeight() const;

    [[nodiscard]] AnimTime animTime(std::uint64_t globalMs) const;
    [[nodiscard]] std::optional<AnimBlend> animBlend(std::uint64_t globalMs) const;

private:
    bool request(std::uint16_t animationId, bool loop, float rate,
                 std::optional<core::FunctionRef<KeyStatus(std::size_t dataSequence)>> checkKey,
                 std::optional<std::uint32_t> variationRoll, bool again);
    void startAnimation(std::uint16_t animationId, std::size_t index, std::uint16_t variation, bool loop, float rate);
    void fireEvents(double before, double step, double duration);

    struct Anim {
        std::uint16_t animation = 0;
        std::size_t sequence = 0;    // data sequence
        std::uint16_t variation = 0; // links walked from the mapped sequence (the client's +0x94 frame)
        double time = 0.0;           // ms into it
        bool loop = true;
        float rate = 1.0f;
        std::size_t fromSequence = 0; // cross-fade source
        double fromTime = 0.0;
        float blendLeft = 0.0f, blendTotal = 0.0f; // ms
    };

    static constexpr std::uint32_t kUpperKeyBone = 4; // SpineLow, the unit's key bone (+0xB84)
    struct Layer {
        std::uint16_t animation = 0;
        std::size_t sequence = 0; // data sequence
        double time = 0.0;        // ms into it
        bool loop = false;
    };
    void fireLayerEvents(std::uint32_t keyBone, const Layer& layer, double before, double step);

    const formats::M2Model* m_model = nullptr;
    std::optional<Anim> m_anim;
    std::array<std::optional<Layer>, kMaxKeyBone + 1> m_layers; // by key bone
    std::array<std::optional<Layer>, kMaxKeyBone + 1> m_pendingLayers;
    std::array<bool, kMaxKeyBone + 1> m_layerCountsStart{}; // playLayer's countsAsStart, for the pending start
    std::vector<LayerEnd> m_layerEnds;                      // advance()
    std::optional<Pending> m_pending;
    bool m_cycleEnded = false;          // see cycleEnded()
    std::uint32_t m_starts = 0;         // see starts()
    std::vector<std::uint32_t> m_fired; // advance()'s events; cleared, not freed, each advance
    bool m_frozen = false;
};

} // namespace ow::world
