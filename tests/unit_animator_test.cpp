#include "ow/db/database.hpp"
#include "ow/formats/m2.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/animation_map.hpp"
#include "ow/world/equipment.hpp"
#include "ow/world/player.hpp"
#include "ow/world/unit_animator.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <initializer_list>
#include <utility>
#include <vector>

using namespace ow::world;
using namespace ow::formats;

namespace {

M2Model makeTestModel() {
    M2Model m;
    m.sequences.push_back(M2Sequence{.id = 0, .duration = 1000, .blendTime = 150});
    m.sequences.push_back(M2Sequence{.id = 4, .duration = 800, .blendTime = 200});
    m.sequences.push_back(M2Sequence{.id = 17, .duration = 1200, .blendTime = 100});
    m.sequences.push_back(M2Sequence{.id = 18, .duration = 1500, .blendTime = 100});
    return m;
}

} // namespace

TEST_CASE("unit animator: missing animation falls back to Stand") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    const bool found = animator.setAnimation(99);
    CHECK_FALSE(found);
    CHECK(animator.isPlaying());
    CHECK(animator.sequence() == 0);
    CHECK(animator.duration() == 1000);
}

TEST_CASE("unit animator: missing animation without Stand fails") {
    M2Model noStand;
    noStand.sequences.push_back(M2Sequence{.id = 4, .duration = 800});
    UnitAnimator noStandAnim(noStand);

    CHECK_FALSE(noStandAnim.setAnimation(99));
    CHECK_FALSE(noStandAnim.isPlaying());
}

TEST_CASE("unit animator: advance tracks time") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(4, false, 1.0f));
    animator.advance(300.0);
    CHECK(animator.time() == doctest::Approx(300.0));
    CHECK_FALSE(animator.isLooping());
    CHECK(animator.rate() == 1.0f);
}

TEST_CASE("unit animator: model events fire when the sequence's time passes their keys (0x00830FB0)") {
    auto model = makeTestModel();
    // An event keyed at 900 ms of Walk (sequence 1, 800 ms long: never), at 100 ms of Stand (sequence 0, 1000 ms).
    M2Event e;
    e.id = 0x4C534324;
    e.times = {{100}, {900}};
    model.events.push_back(e);
    UnitAnimator animator(model);
    REQUIRE(animator.setAnimation(0, true));
    animator.advance(100.0); // (0, 100]: fires
    CHECK(animator.firedEvents().size() == 1);
    animator.advance(500.0);
    CHECK(animator.firedEvents().empty());
    animator.advance(500.0); // 600 -> 1100 wraps past 1000 + 100
    CHECK(animator.firedEvents().size() == 1);
    animator.advance(2000.0); // two whole loops: twice
    CHECK(animator.firedEvents().size() == 2);
    REQUIRE(animator.setAnimation(4, true));
    animator.advance(800.0);
    CHECK(animator.firedEvents().empty()); // a key past the sequence's end never fires
}

TEST_CASE("unit animator: same id updates loop and rate only") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(4, false, 1.0f));
    animator.advance(300.0);
    CHECK(animator.setAnimation(4, true, 2.5f));
    CHECK(animator.time() == doctest::Approx(300.0));
    CHECK(animator.isLooping());
    CHECK(animator.rate() == 2.5f);
    CHECK(animator.blendWeight() == 0.0f);
}

TEST_CASE("unit animator: one-shot clamps and reports finished") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(4, false, 1.0f));
    CHECK_FALSE(animator.finished());

    animator.advance(1000.0); // duration 800 ms
    CHECK(animator.time() == doctest::Approx(800.0));
    CHECK(animator.finished());

    animator.advance(200.0); // should stay clamped
    CHECK(animator.time() == doctest::Approx(800.0));
    CHECK(animator.finished());
}

TEST_CASE("unit animator: loop wraps and does not finish") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(4, true, 1.0f));
    animator.advance(1000.0); // duration 800 ms
    CHECK(animator.time() == doctest::Approx(200.0));
    CHECK_FALSE(animator.finished());

    animator.advance(800.0);
    CHECK(animator.time() == doctest::Approx(200.0));
    CHECK_FALSE(animator.finished());
}

TEST_CASE("unit animator: blend weight runs down over blendTime") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    CHECK(animator.setAnimation(0, true, 1.0f));
    animator.advance(300.0);

    // Switch to Walk (blendTime = 200 ms)
    CHECK(animator.setAnimation(4, true, 1.0f));
    CHECK(animator.blendWeight() == doctest::Approx(1.0f));

    const auto blend = animator.animBlend(0);
    CHECK(blend.has_value());
    if (blend.has_value()) {
        CHECK(blend.value().from.sequence == 0);
        CHECK(blend.value().from.time == 300);
        CHECK(blend.value().weight == doctest::Approx(1.0f));
    }

    // 150 of 200 ms left: f = 0.75, the client's smoothstep (3 - 2f) f^2 (0x0082F0F0, record +0xA8) = 0.84375.
    animator.advance(50.0);
    CHECK(animator.blendWeight() == doctest::Approx(0.84375f));

    animator.advance(150.0);
    CHECK(animator.blendWeight() == 0.0f);
    CHECK_FALSE(animator.animBlend(0).has_value());
}

TEST_CASE("unit animator: a new request keeps a source that still weighs over half (0x00826C40)") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);
    CHECK(animator.setAnimation(0, true, 1.0f));
    animator.advance(300.0);
    CHECK(animator.setAnimation(4, true, 1.0f)); // Walk, blendTime 200: Stand is the source
    animator.advance(20.0);                      // f = 0.9: weight (3 - 1.8) 0.81 = 0.972
    CHECK(animator.setAnimation(17, true, 1.0f));
    auto blend = animator.animBlend(0);
    REQUIRE(blend.has_value());
    CHECK(blend->from.sequence == 0); // still Stand, with its timer
    CHECK(blend->weight == doctest::Approx(0.972f));

    animator.advance(150.0); // 30 of 200 ms left: f = 0.15, weight (3 - 0.3) 0.0225 = 0.06075
    CHECK(animator.blendWeight() == doctest::Approx(0.06075f));
    CHECK(animator.setAnimation(18, true, 1.0f)); // the current one (17, sequence 2) becomes the source
    blend = animator.animBlend(0);
    REQUIRE(blend.has_value());
    CHECK(blend->from.sequence == 2);
    CHECK(blend->weight == doctest::Approx(1.0f));
}

TEST_CASE("unit animator: swing animations with dual attacks") {
    M2Model m2;
    m2.sequences.push_back(M2Sequence{.id = anim::kAttack2});
    m2.sequences.push_back(M2Sequence{.id = anim::kAttack1});
    const UnitAnimator a2(m2);
    CHECK(a2.swingAnimations() == std::pair<std::uint16_t, std::uint16_t>{anim::kAttack2, anim::kAttack1});

    M2Model mOnly2;
    mOnly2.sequences.push_back(M2Sequence{.id = anim::kAttack2});
    const UnitAnimator aOnly2(mOnly2);
    CHECK(aOnly2.swingAnimations() == std::pair<std::uint16_t, std::uint16_t>{anim::kAttack2, anim::kAttack2});
}

TEST_CASE("unit animator: swing animations with single attack or none") {
    M2Model m1U;
    m1U.sequences.push_back(M2Sequence{.id = anim::kAttack1});
    m1U.sequences.push_back(M2Sequence{.id = anim::kAttackUnarmed});
    const UnitAnimator a1U(m1U);
    CHECK(a1U.swingAnimations() == std::pair<std::uint16_t, std::uint16_t>{anim::kAttack1, anim::kAttackUnarmed});

    M2Model mOnlyU;
    mOnlyU.sequences.push_back(M2Sequence{.id = anim::kAttackUnarmed});
    const UnitAnimator aOnlyU(mOnlyU);
    CHECK(aOnlyU.swingAnimations() ==
          std::pair<std::uint16_t, std::uint16_t>{anim::kAttackUnarmed, anim::kAttackUnarmed});

    const M2Model mNone;
    const UnitAnimator aNone(mNone);
    CHECK(aNone.swingAnimations() == std::pair<std::uint16_t, std::uint16_t>{0, 0});
}

namespace {

constexpr std::uint8_t kWeapon = 2; // Item.dbc class 2 (Weapon)

Equipment weapon(EquipmentSlot slot, std::uint8_t subclass) {
    Equipment equipment;
    equipment.itemClasses[std::to_underlying(slot)] = kWeapon;
    equipment.itemSubclasses[std::to_underlying(slot)] = subclass;
    return equipment;
}

constexpr auto kAllAnimations = [](std::uint16_t id) { return id; }; // a model with every animation

} // namespace

TEST_CASE("melee swings: the weapon chooses the animation, not the model") {
    // FUN_00755130: a two-hander (subclass 1, 5, 8 or 12) is swung two-handed only while the other
    // hand is empty; a dagger (15) uses Attack1HPierce; bare hands use AttackUnarmed.
    CHECK(meleeSwingAnimations(weapon(EquipmentSlot::MainHand, 1), kAllAnimations) ==
          std::pair{anim::kAttack2, anim::kAttackUnarmedOff});

    Equipment twoHandAndOffhand = weapon(EquipmentSlot::MainHand, 8);
    twoHandAndOffhand.itemClasses[std::to_underlying(EquipmentSlot::OffHand)] = 4; // e.g. an off-hand item
    CHECK(meleeSwingAnimations(twoHandAndOffhand, kAllAnimations) ==
          std::pair{anim::kAttack1, anim::kAttackUnarmedOff});

    CHECK(meleeSwingAnimations(weapon(EquipmentSlot::MainHand, 15), kAllAnimations) ==
          std::pair{anim::kAttackPierce, anim::kAttackUnarmedOff});
    CHECK(meleeSwingAnimations(Equipment{}, kAllAnimations) ==
          std::pair{anim::kAttackUnarmed, anim::kAttackUnarmedOff});
}

TEST_CASE("melee swings: off-hand weapons and the model fallback") {
    Equipment dual = weapon(EquipmentSlot::MainHand, 7);
    dual.itemClasses[std::to_underlying(EquipmentSlot::OffHand)] = kWeapon;
    dual.itemSubclasses[std::to_underlying(EquipmentSlot::OffHand)] = 15;
    CHECK(meleeSwingAnimations(dual, kAllAnimations) == std::pair{anim::kAttack1, anim::kAttackOffPierce});

    const Equipment offhandAxe = weapon(EquipmentSlot::OffHand, 0);
    CHECK(meleeSwingAnimations(offhandAxe, kAllAnimations) == std::pair{anim::kAttackUnarmed, anim::kAttackOff});
}

TEST_CASE("ready stance: FUN_00714DD0 reads the main hand's weapon, else the off hand's") {
    // Its one-hand list has fist weapons (13), daggers (15) and fishing poles (20), which the swing's does not.
    for (const std::uint8_t sub : {0, 4, 7, 11, 13, 14, 15, 20}) {
        CHECK(readyAnimation(weapon(EquipmentSlot::MainHand, sub), kAllAnimations) == anim::kReady1H);
    }
    CHECK(readyAnimation(weapon(EquipmentSlot::MainHand, 1), kAllAnimations) == anim::kReady2H);
    // A two-hander with anything in the other hand stands one-handed, as it swings.
    Equipment twoHandAndOffhand = weapon(EquipmentSlot::MainHand, 8);
    twoHandAndOffhand.itemClasses[std::to_underlying(EquipmentSlot::OffHand)] = 4;
    CHECK(readyAnimation(twoHandAndOffhand, kAllAnimations) == anim::kReady1H);
    for (const std::uint8_t sub : {6, 10, 17}) { // polearm, staff, spear
        CHECK(readyAnimation(weapon(EquipmentSlot::MainHand, sub), kAllAnimations) == anim::kReady2HL);
    }
    // Bows, guns, wands and thrown weapons (2, 3, 16, 18, 19) have no case: ReadyUnarmed, as bare hands.
    CHECK(readyAnimation(weapon(EquipmentSlot::MainHand, 2), kAllAnimations) == anim::kReadyUnarmed);
    CHECK(readyAnimation(Equipment{}, kAllAnimations) == anim::kReadyUnarmed);
    // No weapon in the main hand: the off hand's (a shield is no weapon).
    CHECK(readyAnimation(weapon(EquipmentSlot::OffHand, 7), kAllAnimations) == anim::kReady1H);
    // The stance goes through the caller's mapping (CGUnit_C_MapAnimation).
    CHECK(readyAnimation(weapon(EquipmentSlot::MainHand, 7), [](std::uint16_t) { return std::uint16_t{0}; }) == 0);
}

// T-0529: a swing the model lacks goes down AnimationData's Fallback chain (CGUnit_C_MapAnimation 0x007176F0), read
// from the client's AnimationData.dbc: Attack2HL 19 -> 18 -> 17 -> 16, AttackOff 87 -> 88 -> 16, AttackUnarmedOff
// 117 -> 87 -> 88 -> 16, Attack1HPierce 85 -> 17. The hand-made list it replaced skipped 18 and sent 87 to 117.
TEST_CASE("melee swings: a missing swing goes down AnimationData's chain" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const auto map = ow::world::AnimationMap::load(db);
    // Own the ids: an initializer_list captured by value is only a view over a temporary array, which dies at
    // the end of `with({...})`; release builds then read a dangling list and the fallback finds nothing.
    const auto with = [&](std::vector<std::uint16_t> has) {
        return [&map, has = std::move(has)](std::uint16_t id) {
            return map.map(id, 0, [&](std::uint16_t a) { return std::ranges::find(has, a) != has.end(); }).value_or(0);
        };
    };
    CHECK(with({18, 17, 16})(anim::kAttack2HL) == 18);
    CHECK(with({17, 16})(anim::kAttack2HL) == 17);
    CHECK(with({16})(anim::kAttack2HL) == 16);
    CHECK(with({88, 16})(anim::kAttackOff) == 88);
    CHECK(with({16, 117})(anim::kAttackOff) == 16);
    CHECK(with({87, 88})(anim::kAttackUnarmedOff) == 87);
    CHECK(with({88})(anim::kAttackUnarmedOff) == 88);
    CHECK(with({17})(anim::kAttackPierce) == 17);
    // Through meleeSwingAnimations: a staff (Attack2HL) on a model with only Attack1H swings Attack1H, the bare off
    // hand nothing (Kobold.m2 has Attack1H but no Attack2H).
    const auto oneHand = with({17});
    CHECK(meleeSwingAnimations(weapon(EquipmentSlot::MainHand, 10), oneHand) == std::pair{anim::kAttack1, 0});
    // Flying (tier 3): Walk is FlyWalk (233) when the model has it, else down to FlyStand (229).
    const auto fly = [&](std::uint16_t id, std::initializer_list<std::uint16_t> has) {
        return map.map(id, 3, [&](std::uint16_t a) { return std::ranges::find(has, a) != has.end(); }).value_or(0);
    };
    CHECK(fly(4, {233, 229, 4}) == 233);
    CHECK(fly(4, {229, 4}) == 229);
    CHECK(fly(4, {4}) == 4); // no flying set at all: the ground tier's own
}

TEST_CASE("unit animator: pending async key loading deferred") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    const bool found =
        animator.setAnimation(4, false, 1.5f, [](std::size_t) { return UnitAnimator::KeyStatus::Pending; });
    CHECK(found);
    CHECK(animator.hasPending());
    const auto& p = animator.pending();
    CHECK(p.has_value());
    if (p.has_value()) {
        CHECK(p.value().animation == 4);
        CHECK(p.value().rate == 1.5f);
        CHECK_FALSE(p.value().loop);
    }
    CHECK_FALSE(animator.isPlaying());

    animator.advance(500.0);
    CHECK_FALSE(animator.isPlaying());
}

TEST_CASE("unit animator: pending async key loading starts on ready") {
    const auto model = makeTestModel();
    UnitAnimator animator(model);

    animator.setAnimation(4, false, 1.5f, [](std::size_t) { return UnitAnimator::KeyStatus::Pending; });
    CHECK(animator.startPending());
    CHECK_FALSE(animator.hasPending());
    CHECK(animator.isPlaying());
    CHECK(animator.sequence() == 1);
    CHECK(animator.rate() == 1.5f);
    CHECK_FALSE(animator.isLooping());
}

// T-0396: AnimationData_BehaviorId 0x007176B0: a row's +0x18, 0x1FA without one. From the client's table: the
// flying variants answer their ground animation (FlySpellCast 261 -> SpellCast 32, FlyEmoteTalk 289 -> EmoteTalk 60).
TEST_CASE("animation map: the BehaviorID of an animation") {
    const ow::world::AnimationMap rows(
        {{.id = 32, .behaviorId = 32}, {.id = 261, .behaviorId = 32, .behaviorTier = 3}});
    CHECK(rows.behaviorId(32) == 32);
    CHECK(rows.behaviorId(261) == 32);
    CHECK(rows.behaviorId(7) == ow::world::kNoBehavior);
    CHECK(ow::world::AnimationMap().behaviorId(7) == 7); // no table: every animation is its own
}

TEST_CASE("animation map: the client's flying variants keep their behaviour" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const auto map = ow::world::AnimationMap::load(db);
    CHECK(map.behaviorId(261) == 32);  // FlySpellCast
    CHECK(map.behaviorId(289) == 60);  // FlyEmoteTalk
    CHECK(map.behaviorId(119) == 119); // StealthWalk
    CHECK(map.behaviorId(9999) == ow::world::kNoBehavior);
}

namespace {

// HumanMale.M2's Stand chain: indices 0, 22, 23, 136 in the file, compacted here. The weights at +0x10
// (9830, 2184, 2184, 18569) partition rand()'s [0, 0x7FFF] range; +0x3C links them in that order.
M2Model makeStandChain() {
    M2Model m;
    m.sequences.push_back(M2Sequence{.id = 0, .duration = 2667, .frequency = 9830, .variationNext = 1});
    m.sequences.push_back(M2Sequence{.id = 0, .duration = 2667, .frequency = 2184, .variationNext = 2});
    m.sequences.push_back(M2Sequence{.id = 0, .duration = 2500, .frequency = 2184, .variationNext = 3});
    m.sequences.push_back(M2Sequence{.id = 0, .duration = 2667, .frequency = 18569, .variationNext = -1});
    m.sequenceLookup.push_back(0);
    return m;
}

} // namespace

TEST_CASE("stand variations: the client's frequency buckets over HumanMale's chain") {
    // orig: CM2Model_ChooseSequenceVariation @ 0x00826E60. Read from HumanMale.M2 at sequence offset
    // 0x150, 64-byte stride; the same numbers are in docs/re/animation-variations.md.
    const auto m = makeStandChain();
    const auto pick = [&](std::uint32_t roll) { return chooseSequenceVariation(m, 0, roll); };
    CHECK(pick(9829).sequence == 0);
    CHECK(pick(9829).index == 0);
    CHECK(pick(9830).sequence == 1);
    CHECK(pick(9830).index == 1);
    CHECK(pick(12013).sequence == 1);
    CHECK(pick(12014).sequence == 2);
    CHECK(pick(12014).index == 2);
    CHECK(pick(14197).sequence == 2);
    CHECK(pick(14198).sequence == 3);
    CHECK(pick(14198).index == 3);
    CHECK(pick(32766).sequence == 3);
    // rand() can return 0x7FFF, one past the last bucket; the client leaves its out sequence at the base.
    CHECK(pick(32767).sequence == 0);
    CHECK(pick(32767).index == 4);
}

TEST_CASE("stand variations: the selector compares the whole dword at +0x10") {
    M2Model m;
    m.sequences.push_back(M2Sequence{.frequency = 10u + (5u << 16), .variationNext = -1});
    CHECK(chooseSequenceVariation(m, 0, 10).index == 0);
    CHECK(chooseSequenceVariation(m, 0, 0x00050009).index == 0);
    CHECK(chooseSequenceVariation(m, 0, 0x0005000a).index == 1); // no bucket: base, but one link walked

    // A malformed zero-weight self-link would hang the client; our link count bounds it.
    m.sequences[0].frequency = 0;
    m.sequences[0].variationNext = 0;
    CHECK(chooseSequenceVariation(m, 0, 0).index == 2);
}

TEST_CASE("unit animator: the chosen Stand variation plays") {
    const auto m = makeStandChain();
    UnitAnimator animator(m);
    REQUIRE(animator.setAnimation(0, true, 1.0f, std::nullopt, 12014));
    CHECK(animator.sequence() == 2);
    CHECK(animator.variation() == 2);
    CHECK(animator.duration() == 2500);
}

TEST_CASE("unit animator: a pending variation keeps its link count") {
    const auto m = makeStandChain();
    UnitAnimator animator(m);
    const bool found =
        animator.setAnimation(0, true, 1.0f, [](std::size_t) { return UnitAnimator::KeyStatus::Pending; }, 9830);
    CHECK(found);
    REQUIRE(animator.pending().has_value());
    CHECK(animator.pending()->index == 1);
    CHECK(animator.pending()->variation == 1);
    REQUIRE(animator.startPending());
    CHECK(animator.sequence() == 1);
    CHECK(animator.variation() == 1);
}

TEST_CASE("unit animator: every Stand cycle picks its variation anew (0x00832260 -> CGUnit_C_OnAnimationEnded)") {
    // Live in the original (T-0099, hook OW_TRACE_ANIM): an idle Northshire HumanMale NPC re-picked Stand at 40805,
    // 43471, 46144, 48825, 51492, 54174 (variation 2, 2500 ms), 56680 ms: one pick per cycle of the playing variation.
    auto m = makeStandChain();
    for (auto& s : m.sequences) {
        s.blendTime = 150;
    }
    UnitAnimator animator(m);
    REQUIRE(animator.setAnimation(0, true, 1.0f, std::nullopt, 12014)); // variation 2, 2500 ms
    animator.advance(2499.0);
    CHECK_FALSE(animator.cycleEnded());
    CHECK_FALSE(animator.replay(std::nullopt, 0)); // nothing ended yet
    animator.advance(1.0);
    CHECK(animator.cycleEnded());
    CHECK(animator.replay(std::nullopt, 14198)); // the refresh asks for Stand again: variation 3
    CHECK_FALSE(animator.cycleEnded());
    CHECK(animator.sequence() == 3);
    CHECK(animator.time() == 0.0);
    // The old cycle is the cross-fade's source.
    const auto blend = animator.animBlend(0);
    REQUIRE(blend.has_value());
    CHECK(blend->from.sequence == 2);
    // A one-shot never ends a cycle; it finishes instead.
    CHECK_FALSE(animator.setAnimation(5, false, 1.0f)); // missing: Stand plays once instead (false = fallback)
    CHECK_FALSE(animator.isLooping());
    animator.advance(5000.0);
    CHECK_FALSE(animator.cycleEnded());
}

TEST_CASE("unit animator: an upper-body one-shot holds the key bone for its sequence (0x00738B84)") {
    auto model = makeTestModel();
    model.sequences.push_back(M2Sequence{.id = 61, .duration = 2600}); // EmoteEat
    UnitAnimator animator(model);
    CHECK(animator.setAnimation(17));
    const auto starts = animator.starts();
    CHECK_FALSE(animator.playUpper(99)); // not in the model: nothing changes
    CHECK_EQ(animator.starts(), starts);

    CHECK(animator.playUpper(61));
    CHECK_EQ(animator.starts(), starts + 1); // a PlayAnimation start (FUN_00738180 runs after it)
    CHECK_EQ(animator.currentAnimation(), std::optional<std::uint16_t>(61));
    CHECK_EQ(animator.animation(), std::optional<std::uint16_t>(17)); // the whole body keeps its animation
    CHECK_EQ(animator.upperDuration(), 2600u);
    REQUIRE(animator.upperAnimTime(5).has_value());
    CHECK_EQ(animator.upperAnimTime(5)->sequence, 4u);

    // Another start of the whole body leaves the upper body be; the key bone still reads the emote.
    CHECK(animator.setAnimation(18));
    CHECK_EQ(animator.currentAnimation(), std::optional<std::uint16_t>(61));
    animator.advance(2500.0);
    CHECK_EQ(animator.currentAnimation(), std::optional<std::uint16_t>(61));
    animator.advance(100.0); // its sequence is over: the key bone follows the whole body again
    CHECK_FALSE(animator.upperAnimation().has_value());
    CHECK_EQ(animator.currentAnimation(), std::optional<std::uint16_t>(18));
}

TEST_CASE("unit animator: an upper-body one-shot waits for its keys") {
    auto model = makeTestModel();
    model.sequences.push_back(M2Sequence{.id = 61, .duration = 2600});
    UnitAnimator animator(model);
    CHECK(animator.setAnimation(0));
    const auto starts = animator.starts();
    CHECK(animator.playUpper(61, [](std::size_t) { return UnitAnimator::KeyStatus::Pending; }));
    CHECK_EQ(animator.upperPendingSequence(), std::optional<std::size_t>(4));
    CHECK_FALSE(animator.upperAnimation().has_value());
    // The part's record has it already (the client sets it at the start; T-0630's split reads it).
    CHECK_EQ(animator.layerStarted(4), std::optional<std::uint16_t>(61));
    CHECK_EQ(animator.starts(), starts);
    animator.startUpperPending();
    CHECK_EQ(animator.upperAnimation(), std::optional<std::uint16_t>(61));
    CHECK_EQ(animator.starts(), starts + 1);
    CHECK_FALSE(animator.playUpper(61, [](std::size_t) { return UnitAnimator::KeyStatus::Failed; }));
}

TEST_CASE("unit animator: a key bone's layer plays once, fires the events under it and reports its end (0x00830FB0)") {
    M2Model model;
    model.sequences.push_back(M2Sequence{.id = 0, .duration = 1000, .blendTime = 150});
    model.sequences.push_back(M2Sequence{.id = 0x59, .duration = 500, .blendTime = 0}); // SheathAnim
    // Bone 0 the root, bone 1 the left shoulder (key bone 2), bone 2 under it, bone 3 beside it.
    for (const std::int16_t parent : std::array<std::int16_t, 4>{-1, 0, 1, 0}) {
        M2Bone b;
        b.parent = parent;
        model.bones.push_back(b);
    }
    model.keyBoneLookup = {-1, -1, 1};
    // Events keyed at 100 ms of SheathAnim (sequence 1) on each bone: CM2Model_FireEvents counts one whose bone has
    // the slot's bone as a strict ancestor, or has no parent; not the slot's bone itself, nor a bone beside it.
    for (const std::uint16_t bone : {0, 1, 2, 3}) {
        M2Event e;
        e.id = 0x100U + bone;
        e.bone = bone;
        e.times = {{}, {100}};
        model.events.push_back(e);
    }
    UnitAnimator animator(model);
    REQUIRE(animator.setAnimation(0, true));
    REQUIRE(animator.playLayer(2, 0x59, false));
    CHECK(animator.layerAnimation(2) == std::optional<std::uint16_t>(0x59));
    CHECK(animator.durationOf(0x59) == 500);
    CHECK(animator.durationOf(0x5A) == 0);
    animator.advance(150.0);
    std::vector<std::uint32_t> fired(animator.firedEvents().begin(), animator.firedEvents().end());
    std::ranges::sort(fired);
    CHECK(fired == std::vector<std::uint32_t>{0x100, 0x102});
    CHECK(animator.layerEnds().empty());
    animator.advance(400.0);
    REQUIRE(animator.layerEnds().size() == 1);
    CHECK(animator.layerEnds()[0].keyBone == 2);
    CHECK(animator.layerEnds()[0].animation == 0x59);
    CHECK_FALSE(animator.layerAnimation(2).has_value());
    // Past kMaxKeyBone, or an animation the model lacks: refused.
    CHECK_FALSE(animator.playLayer(UnitAnimator::kMaxKeyBone + 1, 0x59, false));
    CHECK_FALSE(animator.playLayer(2, 0x5A, false));
}
