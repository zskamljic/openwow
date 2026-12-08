#include "ow/world/unit_split.hpp"

#include "ow/world/equipment.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ow::world {

namespace behavior {

bool upperAllowed(std::uint32_t b) {
    // orig: 0x0071D800's switch
    static constexpr auto kList = std::to_array<std::uint16_t>({
        0x02, 0x08, 0x09, 0x0A, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19,
        0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x2E, 0x2F, 0x30, 0x31, 0x33,
        0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43,
        0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4C, 0x4D, 0x4E, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55,
        0x56, 0x57, 0x58, 0x59, 0x5A, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F, 0x70, 0x71, 0x75, 0x76,
        0x7A, 0x7B, 0x7C, 0x7D, 0x80, 0x81, 0x82, 0x85, 0x86, 0x88, 0x89, 0x8A, 0x99, 0x9A, 0x9B, 0x9C,
        0xB9, 0xBA, 0xC3, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xE1,
    });
    return std::ranges::find(kList, b) != kList.end();
}

bool isEmote(std::uint32_t b) {
    // orig: AnimationData_IsEmote 0x0071D940
    return (b >= 0x3C && b <= 0x4A) || (b >= 0x4C && b <= 0x4E) || (b >= 0x50 && b <= 0x54) || b == 0x71 ||
           (b >= 0x88 && b <= 0x8A) || b == 0xB2 || b == 0xB9 || b == 0xBA || b == 0xC3;
}

bool isSpellCast(std::uint32_t b) {
    // orig: AnimationData_IsSpellCast 0x0071D380
    return b == 2 || b == 0x20 || b == 0x21 || b == 0x35 || b == 0x36;
}

bool isReady(std::uint32_t b) { return b >= 0x19 && b <= 0x1D; }

bool isCombatOrReady(std::uint32_t b) { return isCombatBehavior(b) || isReady(b); }

bool isSpellCastOrPrep(std::uint32_t b) { return isSpellCast(b) || b == 0x33 || b == 0x34; }

bool isSpecialAttack(std::uint32_t b) { return b == 0x39 || b == 0x3A || b == 0x76; }

bool isDeathLike(std::uint32_t b) {
    // orig: 0x0071DDE0
    return b == 1 || b == 6 || b == 0x83 || b == 0x84 || (b >= 0x1D2 && b <= 0x1D4) || b == 0x1D8;
}

bool isMountBehavior(std::uint32_t b) {
    // orig: 0x0071D6B0's switch
    static constexpr auto kList = std::to_array<std::uint16_t>({
        0x00, 0x01, 0x03, 0x04, 0x05, 0x06, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x25, 0x26, 0x27, 0x28, 0x29,
        0x2A, 0x2B, 0x2C, 0x2D, 0x5C, 0x5D, 0x5E, 0x5F, 0x77, 0x78, 0x7F, 0x83, 0x84, 0x87, 0x8F, 0xBB, 0xC1,
    });
    return std::ranges::find(kList, b) != kList.end();
}

} // namespace behavior

bool isMovementAnimation(std::uint32_t animation) {
    // orig: 0x00714E80 (on the animation id itself)
    switch (animation) {
    case 0x04: // Walk
    case 0x05: // Run
    case 0x0B: // ShuffleLeft
    case 0x0C: // ShuffleRight
    case 0x0D: // Walkbackwards
    case 0x25: // JumpStart
    case 0x26: // Jump
    case 0x27: // JumpEnd
    case 0x2A: // Swim
    case 0x2B: // SwimLeft
    case 0x2C: // SwimRight
    case 0x2D: // SwimBackwards
    case 0x77: // StealthWalk
    case 0x87: // Fly
    case 0x8F: // Sprint
    case 0xBB: // JumpLandRun
    case 0xDF: return true;
    default: return false;
    }
}

bool animationSplits(std::uint32_t next, std::int32_t current, const SplitUnit& unit, BehaviorOf behavior) {
    // orig: 0x00723E30
    using namespace behavior;
    if (current == -1) {
        return false;
    }
    const auto bNext = behavior(next);
    const auto bCurrent = behavior(static_cast<std::uint32_t>(current));
    if (isDeathLike(bNext)) {
        return false;
    }
    const auto flags = unit.moveFlags;
    const bool strafingOrTurning = (flags & 0x30) != 0 || unit.turning;
    bool splits = (upperAllowed(bNext) && (unit.turning || (flags & 0x2E000FF) != 0 || unit.airborne ||
                                           unit.standState != 0 || (isReady(bNext) && unit.mountDisplay))) ||
                  (((bNext >= 0x25 && bNext <= 0x27) || bNext == 0xBB) && isCombatOrReady(bCurrent)) || // 0x0071D7C0
                  (isCombatBehavior(bNext) && (flags & 0x1000) != 0) || (unit.precast && (flags & 0x2E0000F) != 0);
    if (bNext == 0x27 || bNext == 0xBB) { // 0x0071D2A0: a jump's end
        splits = false;
    }
    // 0x0071DE50 / 0x00715880: sitting down or standing up outside the standing states
    const bool standing = unit.standState <= 1 || (unit.standState >= 4 && unit.standState <= 6);
    if ((bNext == 0x85 || bNext == 0x86) && !standing) {
        splits = false;
    }
    if ((unit.precast || unit.channeling || unit.meleeTarget) && strafingOrTurning && (flags & 0xC) == 0) {
        splits = false;
    }
    return splits;
}

// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per CGUnit_C_PlayAnimation path, in its order
SplitPlay splitAnimation(std::uint32_t next, std::int32_t whole, std::int32_t upper, const SplitUnit& unit,
                         BehaviorOf behavior, std::optional<std::uint32_t> kitAnimation) {
    // orig: CGUnit_C_PlayAnimation 0x007385C0, after the mapping (local_14)
    using namespace behavior;
    constexpr std::uint32_t kEmoteEat = 0x3D;
    constexpr std::uint32_t kEmoteWork = 0x3E;
    constexpr std::uint32_t kEmoteDance = 0x45;
    constexpr std::uint32_t kSwimmingOrFlying = 0x2200000;
    const auto bNext = behavior(next);
    const std::int32_t current = upper != -1 ? upper : whole; // local_1c
    const bool upperActive = upper != -1;                     // local_8
    bool splits = animationSplits(next, current, unit, behavior);
    // 0x00738A8D: a special attack, a death-like animation or +0xA38 0x20000 play on the whole model only.
    const bool wholeOnly = isSpecialAttack(bNext) || isDeathLike(bNext) || unit.deathLock;
    if (wholeOnly) {
        splits = false;
    }
    SplitPlay play;
    if (unit.mounted) {
        // 0x00738AC0: the rider's upper body takes what may play there but is not a mount behaviour (local_70).
        if (!isMountBehavior(bNext) && upperAllowed(bNext)) {
            play.upper = SplitPlay::Upper::Play;
        }
    } else if (next == kEmoteEat || (next == kEmoteWork && (unit.moveFlags & kSwimmingOrFlying) != 0)) {
        // 0x00738B84 for EmoteEat; EmoteWork of a swimmer or flier too, and the whole model starts nothing (local_28)
        play.upper = SplitPlay::Upper::Play;
    } else if (splits) {
        const auto bCurrent = behavior(static_cast<std::uint32_t>(current));
        if ((isEmote(bNext) && next != kEmoteDance) ||
            (!unit.precast && !isCombatOrReady(bCurrent) && !isSpellCastOrPrep(bCurrent) && unit.stored != 2)) {
            play.upper = SplitPlay::Upper::Play;
        } else if (!isMovementAnimation(next) && !isReady(bNext) && next != 0) {
            play.upper = SplitPlay::Upper::Play;
            if ((unit.moveFlags & kSwimmingOrFlying) != 0 && (unit.moveFlags & 0xF) == 0) {
                play.whole = SplitPlay::Whole::SwimIdle;
            }
        } else if (upperActive) {
            play.whole = SplitPlay::Whole::Play; // 0x00738C92
        } else {
            play.upper = SplitPlay::Upper::FromWhole; // 0x00738C77
            play.whole = SplitPlay::Whole::Play;
        }
    } else {
        // 0x00738FF0
        const auto bWhole = whole != -1 ? behavior(static_cast<std::uint32_t>(whole)) : 0x1FAU;
        const auto bCurrent = current != -1 ? behavior(static_cast<std::uint32_t>(current)) : 0x1FAU;
        if (isMovementAnimation(next) && (isCombatBehavior(bWhole) || isSpellCast(bWhole))) {
            play.upper = SplitPlay::Upper::FromWhole;
            play.whole = SplitPlay::Whole::Play;
        } else if (((isCombatOrReady(bCurrent) && (isReady(bNext) || next == 0)) ||
                    (isSpellCastOrPrep(bCurrent) &&
                     ((bNext == 0x33 || bNext == 0x34) || isReady(bNext) || next == 0))) &&
                   upperActive) {
            // 0x00739067: the whole model takes the key bone set's animation, and the key bone set no longer plays
            // its own (its record -1, which CGUnit_C_StartAnimation does not start: it follows the whole model).
            play.whole = SplitPlay::Whole::FromUpper;
            play.upper = SplitPlay::Upper::Stop;
        } else {
            play.whole = SplitPlay::Whole::Play;
        }
    }
    if (wholeOnly) { // 0x00738D1A
        play.whole = SplitPlay::Whole::Play;
        play.upper = SplitPlay::Upper::Keep;
    }
    if (kitAnimation && !isDeathLike(bNext)) {
        // FUN_0071E400 (not for a death-like one): every part plays the kit's animation, the key bone set only when
        // it plays its own (local_8).
        play.whole = SplitPlay::Whole::Kit;
        play.upper = upperActive ? SplitPlay::Upper::Kit : SplitPlay::Upper::Keep;
    }
    if (isDeathLike(bNext) && upperActive) {
        play.upper = SplitPlay::Upper::Stop; // 0x00832840 on the key bone
    }
    return play;
}
// NOLINTEND(readability-function-cognitive-complexity)

std::optional<std::uint32_t> upperAfterEnd(std::uint32_t chosen, std::int32_t whole, const SplitUnit& unit,
                                           BehaviorOf behavior) {
    // orig: 0x00737BD0 (the unit's own key bone; the vehicle seat parts not modelled)
    if (!behavior::upperAllowed(behavior(chosen)) || !animationSplits(chosen, whole, unit, behavior) ||
        std::cmp_equal(chosen, whole)) {
        return std::nullopt;
    }
    return chosen;
}

} // namespace ow::world
