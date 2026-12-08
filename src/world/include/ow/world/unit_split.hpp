#pragma once

// Which part of a unit's model an animation plays on: the whole model, or the key bone set (+0xB84, key bone 4
// SpineLow and the bones under it) while the rest keeps what it plays (T-0630). docs/re/unit-animation.md.

#include "ow/core/function_ref.hpp"

#include <cstdint>
#include <optional>

namespace ow::world {

// The AnimationData BehaviorID of an animation (AnimationMap::behaviorId; 0x1FA without a row).
using BehaviorOf = core::FunctionRef<std::uint32_t(std::uint32_t animation)>;

// What CGUnit_C_PlayAnimation 0x007385C0 and 0x00723E30 read of the unit besides its animations.
struct SplitUnit {
    bool mounted = false;        // +0x98C: it rides a mount model
    bool precast = false;        // +0xA38 0x400 (a precast kit) without UNIT_CHANNEL_SPELL
    bool channeling = false;     // UNIT_CHANNEL_SPELL
    bool meleeTarget = false;    // +0xA20/+0xA24
    std::uint8_t stored = 0;     // +0xB5C: the stored sheath state
    std::uint8_t standState = 0; // vtable +0x138 (UNIT_FIELD_BYTES_1 byte 0)
    std::uint32_t moveFlags = 0; // CMovement +0x44 (+0x7CC)
    bool airborne = false;       // 0x00723350: falling with speed, or on a spline that moves it
    bool turning = false;        // +0xA38 0x800/0x1000: the model catches up with the facing (UnitModelYaw)
    // UNIT_FIELD_MOUNTDISPLAYID > 0: the unit descriptor (+0xD0) starts at the unit fields, so its +0xFC is
    // field 6 + 0x3F (read live: +0xE0 holds BASEATTACKTIME's 1900, +0xFC the 0 after the two display ids).
    bool mountDisplay = false;
    bool deathLock = false; // +0xA38 0x20000
};

// orig: 0x00723E30(next, current): whether `next` plays on the key bone set while the whole model keeps `current`
// (the key bone set's animation, else the whole model's; -1 with neither). Moving, turning, airborne, not standing,
// a ready animation with a mount display, a run-like animation over a combat one, a swing while falling, or a precast
// while moving split; a jump end (39/187), a sit-down/stand-up (133/134) outside the standing states, and a precast,
// channel or melee target while only strafing or turning do not. Not modelled: the vehicle seat parts (+0xF60, +0xF5C)
// and the player's +0x1944.
[[nodiscard]] bool animationSplits(std::uint32_t next, std::int32_t current, const SplitUnit& unit,
                                   BehaviorOf behavior);

// What CGUnit_C_PlayAnimation 0x007385C0 starts for the (mapped) animation `next` (orig: the records local_4c for the
// whole model and local_70 for the key bone set, then CGUnit_C_StartAnimation 0x00737EF0 on each; a start of the
// animation already there only sets its speed, and -1 starts nothing).
struct SplitPlay {
    enum class Upper : std::uint8_t {
        Keep,      // the key bone set plays on (or follows the whole model)
        Play,      // it plays `next`
        FromWhole, // it takes the whole model's animation, where it is (the record copied with its time)
        Stop,      // it follows the whole model again (0x00832840 on the key bone)
        Kit,       // it plays the kit's animation (FUN_0071E400)
    };
    enum class Whole : std::uint8_t {
        Keep,      // the whole model plays on
        Play,      // it plays `next`
        FromUpper, // it takes the key bone set's animation, where it is
        SwimIdle,  // it plays SwimIdle (CGUnit_C_MapAnimation(0x29)): a swimmer's or flier's upper-body animation
        Kit,       // it plays the kit's animation (FUN_0071E400)
    };
    Upper upper = Upper::Keep;
    Whole whole = Whole::Keep;
    bool operator==(const SplitPlay&) const = default;
};
// `whole`, `upper`: the animations the whole model and the key bone set play (-1: none; the key bone set's -1 follows
// the whole model). `kitAnimation`: FUN_0071E400's, the animation of a kit on the unit whose instance has flag 0x1000
// (and not 0x800000), which every part plays instead. The mounted path only splits off the rider's upper body (the
// rest is T-0517's, docs/re/mounts.md).
[[nodiscard]] SplitPlay splitAnimation(std::uint32_t next, std::int32_t whole, std::int32_t upper,
                                       const SplitUnit& unit, BehaviorOf behavior,
                                       std::optional<std::uint32_t> kitAnimation = std::nullopt);

// orig: 0x00737BD0, when the key bone set's animation ends (CGUnit_C_OnModelAnimationEnd 0x0073BBD0 with the key
// bone): it plays `chosen` (CGUnit_C_ChooseAnimation's choice, mapped) when that may play there (0x0071D800), still
// splits from the whole model's `whole`, and differs from it; nullopt: the key bone set follows the whole model again.
[[nodiscard]] std::optional<std::uint32_t> upperAfterEnd(std::uint32_t chosen, std::int32_t whole,
                                                         const SplitUnit& unit, BehaviorOf behavior);

// The BehaviorID lists the split reads (orig: the functions named; each takes the animation and reads its row's
// BehaviorID, 0x1FA without one).
namespace behavior {
[[nodiscard]] bool upperAllowed(std::uint32_t b);      // 0x0071D800
[[nodiscard]] bool isEmote(std::uint32_t b);           // AnimationData_IsEmote 0x0071D940
[[nodiscard]] bool isSpellCast(std::uint32_t b);       // AnimationData_IsSpellCast 0x0071D380
[[nodiscard]] bool isReady(std::uint32_t b);           // 0x0071DAE0: 25..29
[[nodiscard]] bool isCombatOrReady(std::uint32_t b);   // 0x0071DD30
[[nodiscard]] bool isSpellCastOrPrep(std::uint32_t b); // 0x0071DC70: a spell cast or 51..52
[[nodiscard]] bool isSpecialAttack(std::uint32_t b);   // 0x0071D550: 57, 58, 118
[[nodiscard]] bool isDeathLike(std::uint32_t b);       // 0x0071DDE0
[[nodiscard]] bool isMountBehavior(std::uint32_t b);   // 0x0071D6B0
} // namespace behavior
// orig: 0x00714E80: the animation id (not its BehaviorID) is a movement one (walk, run, strafe, swim, fly, ...).
[[nodiscard]] bool isMovementAnimation(std::uint32_t animation);

} // namespace ow::world
