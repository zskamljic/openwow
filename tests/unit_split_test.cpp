// CGUnit_C_PlayAnimation 0x007385C0's split of an animation between the whole model and the key bone set, with
// 0x00723E30 and 0x00737BD0 (T-0630). Expected values from the decompiles, docs/re/unit-animation.md.

#include "ow/world/unit_split.hpp"

#include <doctest/doctest.h>

#include <cstdint>

using namespace ow::world;
using Upper = SplitPlay::Upper;
using Whole = SplitPlay::Whole;

namespace {

// AnimationData's BehaviorID equals the id for the rows used here (Stand 0, Run 5, Attack1H 17, ReadySpellDirected
// 51, SpellCastDirected 53, Special1H 57, EmoteEat 61, EmoteWork 62, EmoteWave 67, EmoteDance 69, SwimIdle 41,
// Death 1, JumpEnd 39).
constexpr auto kSameId = [](std::uint32_t animation) { return animation; };

constexpr std::uint32_t kForward = 0x1, kStrafeLeft = 0x4, kTurnLeft = 0x10, kSwimming = 0x200000;
constexpr std::uint32_t kStand = 0, kRun = 5, kAttack = 17, kReadySpell = 51, kCast = 53, kSpecial = 57;
constexpr std::uint32_t kEat = 61, kWork = 62, kWave = 67, kDance = 69, kDeath = 1, kJumpEnd = 39;

SplitUnit running() {
    SplitUnit u;
    u.moveFlags = kForward;
    return u;
}

} // namespace

TEST_CASE("unit split: 0x00723E30 splits off what may play on the upper body while the unit moves") {
    const SplitUnit still;
    CHECK_FALSE(animationSplits(kWave, -1, running(), kSameId)); // no current animation
    CHECK(animationSplits(kWave, kRun, running(), kSameId));
    CHECK_FALSE(animationSplits(kWave, kStand, still, kSameId)); // standing still: the whole model
    auto sitting = still;
    sitting.standState = 1;
    CHECK(animationSplits(kWave, kStand, sitting, kSameId));       // not standing
    CHECK_FALSE(animationSplits(kRun, kCast, running(), kSameId)); // Run may not play on the upper body...
    auto precast = running();
    precast.precast = true;
    CHECK(animationSplits(kRun, kCast, precast, kSameId));          // ... but a precast while moving splits
    CHECK_FALSE(animationSplits(kJumpEnd, kRun, precast, kSameId)); // a jump's end never
    CHECK_FALSE(animationSplits(kDeath, kRun, running(), kSameId));
    // A precast while only turning (0x30) and not strafing (0xC): the whole model.
    auto turning = still;
    turning.precast = true;
    turning.moveFlags = kTurnLeft;
    CHECK_FALSE(animationSplits(kCast, kStand, turning, kSameId));
    turning.moveFlags = kTurnLeft | kStrafeLeft;
    CHECK(animationSplits(kCast, kStand, turning, kSameId));
    // A ready (25..29) splits on its own for a unit with a mount display (0x00723F7C: IsReady(next) and descriptor
    // +0xFC, UNIT_FIELD_MOUNTDISPLAYID, > 0; T-0630 first read it as the off hand's attack time).
    auto riding = still;
    riding.mountDisplay = true;
    CHECK(animationSplits(26, kStand, riding, kSameId));
    CHECK_FALSE(animationSplits(26, kStand, still, kSameId));
}

TEST_CASE("unit split: EmoteEat always, EmoteWork swimming, on the upper body (0x00738B84)") {
    const SplitUnit still;
    CHECK(splitAnimation(kEat, kStand, -1, still, kSameId) == SplitPlay{.upper = Upper::Play, .whole = Whole::Keep});
    auto swimming = still;
    swimming.moveFlags = kSwimming;
    CHECK(splitAnimation(kWork, 41, -1, swimming, kSameId) == SplitPlay{.upper = Upper::Play, .whole = Whole::Keep});
    CHECK(splitAnimation(kWork, kStand, -1, still, kSameId) == SplitPlay{.upper = Upper::Keep, .whole = Whole::Play});
}

TEST_CASE("unit split: an emote or a cast while running plays on the upper body, the legs keep running") {
    CHECK(splitAnimation(kWave, kRun, -1, running(), kSameId) == SplitPlay{.upper = Upper::Play, .whole = Whole::Keep});
    auto precast = running();
    precast.precast = true;
    // Precasting, a cast is no emote: not a movement or ready animation, so the upper body (0x00738C09).
    CHECK(splitAnimation(kCast, kRun, -1, precast, kSameId) == SplitPlay{.upper = Upper::Play, .whole = Whole::Keep});
    // Starting to run while the cast plays on the whole model: the upper body takes it where it is (0x00738C77).
    CHECK(splitAnimation(kRun, kCast, -1, precast, kSameId) ==
          SplitPlay{.upper = Upper::FromWhole, .whole = Whole::Play});
    // ... and with the cast already on the upper body, only the legs change (0x00738C92).
    CHECK(splitAnimation(kRun, kStand, kCast, precast, kSameId) ==
          SplitPlay{.upper = Upper::Keep, .whole = Whole::Play});
    // EmoteDance is not taken as an emote, but with nothing combat-like playing it splits as well.
    CHECK(splitAnimation(kDance, kRun, -1, running(), kSameId) ==
          SplitPlay{.upper = Upper::Play, .whole = Whole::Keep});
}

TEST_CASE("unit split: a swimmer's upper-body cast with the legs still plays SwimIdle") {
    SplitUnit swimming;
    swimming.moveFlags = kSwimming;
    swimming.precast = true;
    CHECK(splitAnimation(kCast, 42, -1, swimming, kSameId) ==
          SplitPlay{.upper = Upper::Play, .whole = Whole::SwimIdle});
}

TEST_CASE("unit split: without a split (0x00738FF0)") {
    const SplitUnit still;
    // Moving off from a swing: the upper body takes the swing, the legs move.
    CHECK(splitAnimation(kRun, kAttack, -1, still, kSameId) ==
          SplitPlay{.upper = Upper::FromWhole, .whole = Whole::Play});
    // Back to Stand from an upper-body cast: the whole model takes the cast where it is, the upper body follows it.
    CHECK(splitAnimation(kStand, kRun, kCast, still, kSameId) ==
          SplitPlay{.upper = Upper::Stop, .whole = Whole::FromUpper});
    CHECK(splitAnimation(kReadySpell, kRun, kCast, still, kSameId) ==
          SplitPlay{.upper = Upper::Stop, .whole = Whole::FromUpper});
    // Anything else: the whole model.
    CHECK(splitAnimation(kWave, kStand, -1, still, kSameId) == SplitPlay{.upper = Upper::Keep, .whole = Whole::Play});
}

TEST_CASE("unit split: special attacks and death play on the whole model; a kit's animation on every part") {
    CHECK(splitAnimation(kSpecial, kRun, -1, running(), kSameId) ==
          SplitPlay{.upper = Upper::Keep, .whole = Whole::Play});
    CHECK(splitAnimation(kDeath, kRun, kWave, running(), kSameId) ==
          SplitPlay{.upper = Upper::Stop, .whole = Whole::Play});
    // FUN_0071E400: the kit's animation, on the key bone set only when it plays its own.
    CHECK(splitAnimation(kRun, kStand, -1, running(), kSameId, 50U) ==
          SplitPlay{.upper = Upper::Keep, .whole = Whole::Kit});
    CHECK(splitAnimation(kRun, kStand, kWave, running(), kSameId, 50U) ==
          SplitPlay{.upper = Upper::Kit, .whole = Whole::Kit});
    // ... but not over a death-like animation.
    CHECK(splitAnimation(kDeath, kStand, -1, running(), kSameId, 50U).whole == Whole::Play);
}

TEST_CASE("unit split: a rider's upper body takes what is not a mount behaviour (0x00738AC0)") {
    SplitUnit mounted;
    mounted.mounted = true;
    CHECK(splitAnimation(kCast, -1, -1, mounted, kSameId) == SplitPlay{.upper = Upper::Play, .whole = Whole::Keep});
    CHECK(splitAnimation(kRun, -1, -1, mounted, kSameId) == SplitPlay{.upper = Upper::Keep, .whole = Whole::Keep});
    CHECK(splitAnimation(kEat, -1, -1, mounted, kSameId) == SplitPlay{.upper = Upper::Play, .whole = Whole::Keep});
}

TEST_CASE("unit split: the key bone set's end plays the unit's choice when it still splits (0x00737BD0)") {
    auto precast = running();
    precast.precast = true;
    CHECK(upperAfterEnd(kCast, kRun, precast, kSameId) == std::optional<std::uint32_t>(kCast));
    CHECK_FALSE(upperAfterEnd(kRun, kRun, running(), kSameId).has_value());      // Run may not play there
    CHECK_FALSE(upperAfterEnd(kCast, kCast, precast, kSameId).has_value());      // the whole model plays it already
    CHECK_FALSE(upperAfterEnd(kWave, kStand, SplitUnit{}, kSameId).has_value()); // standing still: no split
}

TEST_CASE("unit split: the behaviour lists") {
    CHECK(isMovementAnimation(kRun));
    CHECK_FALSE(isMovementAnimation(kWave));
    CHECK(behavior::isEmote(kWave));
    CHECK_FALSE(behavior::isEmote(0x4B)); // 75 is not in AnimationData_IsEmote's list
    CHECK(behavior::upperAllowed(kCast));
    CHECK_FALSE(behavior::upperAllowed(kRun));
    CHECK(behavior::isMountBehavior(kRun));
    CHECK_FALSE(behavior::isMountBehavior(kCast));
    CHECK(behavior::isDeathLike(0x1D8));
}
