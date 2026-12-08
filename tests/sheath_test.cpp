// The sheath state's animated change (0x00736B60 and its event / layer-end halves), the emote chain (0x0071A260,
// 0x0073ADC0) and CGPlayer_C_DoTextEmote's plan (0x006DD9E0). Expected values from the decompiles,
// docs/re/character.md.

#include "ow/app/online_helpers.hpp"
#include "ow/app/sheath_change.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

using namespace ow::app;
using Ranged = ow::world::HandPose::Ranged;

namespace {

struct Played {
    std::vector<std::pair<std::uint32_t, std::uint16_t>> arms;
    void operator()(std::uint32_t keyBone, std::uint16_t animation) { arms.emplace_back(keyBone, animation); }
};

// A one-hand sword (sheathe type 3: HipSheath) and a shield (type 4: SheathAnim), a bow (inventory type 15).
SheathItems swordShieldBow() {
    return {
        .mainHand = true,
        .offHand = true,
        .mainSheatheType = 3,
        .offSheatheType = 4,
        .rangedInventoryType = 15,
        .rangedSheatheType = 1,
    };
}

constexpr auto kRowOf = [](std::uint32_t emote) -> std::optional<EmoteRow> {
    switch (emote) {
    case 10: return EmoteRow{.animation = 60, .flags = 0, .specProc = 0, .specProcParam = 0};
    case 11: return EmoteRow{.animation = 0, .flags = 0, .specProc = 0, .specProcParam = 0};
    case 12: return EmoteRow{.animation = 70, .flags = 0, .specProc = 1, .specProcParam = 1};
    default: return std::nullopt;
    }
};

} // namespace

TEST_CASE("sheath: the hands at a stored state (0x0072DBC0)") {
    CHECK(handPoseOf(1, std::nullopt) ==
          ow::world::HandPose{.mainDrawn = true, .offDrawn = true, .ranged = Ranged::Hidden});
    CHECK(handPoseOf(1, 0) == ow::world::HandPose{.mainDrawn = true, .offDrawn = false, .ranged = Ranged::Hidden});
    CHECK(handPoseOf(2, std::nullopt) ==
          ow::world::HandPose{.mainDrawn = false, .offDrawn = false, .ranged = Ranged::Drawn});
    CHECK(handPoseOf(0, std::nullopt) == ow::world::HandPose{});
}

TEST_CASE("sheath: drawing from 0 plays both arms and each hand draws at its event (0x007369B0, 0x00732500)") {
    const auto items = swordShieldBow();
    Played played;
    SheathChange change;
    change.start(0, 1, items, handPoseOf(0, std::nullopt), played);
    // HipSheath (mask 0x88 has bit 3) on the right shoulder for the sword, SheathAnim on the left for the shield
    CHECK(played.arms == std::vector<std::pair<std::uint32_t, std::uint16_t>>{{3, kAnimHipSheath}, {2, kAnimSheath}});
    CHECK(change.bits() == (SheathChange::kMainPending | SheathChange::kOffPending));
    REQUIRE(change.hands().has_value());
    CHECK_FALSE(change.hands()->mainDrawn);
    CHECK(change.event(kEventSheathRight, 0, 1, items, {}));
    CHECK(change.hands()->mainDrawn);
    CHECK_FALSE(change.hands()->offDrawn);
    CHECK(change.event(kEventSheathLeft, 0, 1, items, {}));
    CHECK(change.hands()->offDrawn);
    CHECK_FALSE(change.event(0x12345678, 0, 1, items, {}));
}

TEST_CASE("sheath: putting away from 1 clears the bits and each hand sheathes at its event") {
    const auto items = swordShieldBow();
    Played played;
    SheathChange change;
    change.start(1, 0, items, handPoseOf(1, std::nullopt), played);
    CHECK(played.arms.size() == 2);
    CHECK(change.bits() == 0);
    change.event(kEventSheathRight, 1, 0, items, {});
    CHECK_FALSE(change.hands()->mainDrawn);
    CHECK(change.hands()->offDrawn);
    change.event(kEventSheathLeft, 1, 0, items, {});
    CHECK_FALSE(change.hands()->offDrawn);
}

TEST_CASE("sheath: melee to ranged plays the bow's arm again once the first animation ends (0x00737BD0)") {
    const auto items = swordShieldBow();
    Played played;
    SheathChange change;
    change.start(1, 2, items, handPoseOf(1, std::nullopt), played);
    CHECK(played.arms.size() == 2);
    played.arms.clear();
    // A layer end of another animation does nothing.
    change.layerEnded(kKeyBoneShoulderLeft, 4, 1, 2, items, ow::world::HandPose(), played);
    CHECK(played.arms.empty());
    // The bow is held in the left hand (not 25/26): the left arm's end starts 0x007368B0's ranged half.
    change.layerEnded(kKeyBoneShoulderLeft, kAnimSheath, 1, 2, items, ow::world::HandPose(), played);
    CHECK(played.arms == std::vector<std::pair<std::uint32_t, std::uint16_t>>{{2, kAnimSheath}});
    CHECK(change.hands()->ranged == Ranged::Sheathed);
    CHECK((change.bits() & SheathChange::kOffPending) != 0);
    // The right arm's end: no melee to draw at state 2, a bow is not in the right hand.
    played.arms.clear();
    change.layerEnded(kKeyBoneShoulderRight, kAnimHipSheath, 1, 2, items, ow::world::HandPose(), played);
    CHECK(played.arms.empty());
    // $SHL with the off bit set at state 2: the bow comes into the hand.
    change.event(kEventSheathLeft, 1, 2, items, {});
    CHECK(change.hands()->ranged == Ranged::Drawn);
    // A bow skips slot 0's ranged refresh.
    change.event(kEventSheathRight, 1, 2, items, {});
    CHECK(change.hands()->ranged == Ranged::Drawn);
}

TEST_CASE("sheath: an instant change resets the animated one") {
    const auto items = swordShieldBow();
    Played played;
    SheathChange change;
    change.start(0, 1, items, ow::world::HandPose(), played);
    change.reset();
    CHECK_FALSE(change.hands().has_value());
    CHECK(change.bits() == 0);
}

TEST_CASE(
    "emote chain: keeps EmoteType 0 rows, plays them in turn 500 ms past each animation (0x0071A260, 0x0073ADC0)") {
    EmoteChain chain;
    CHECK_FALSE(chain.active());
    const std::vector<ow::net::QuestEmote> pairs{
        {.emote = 10, .delay = 500},
        {.emote = 12, .delay = 0},
        {.emote = 13, .delay = 0},
        {.emote = 11, .delay = 1000},
    };
    // Slot 0 (emote 10) has an animation: the sheath state is saved.
    CHECK(chain.set(pairs, 100, kRowOf));
    CHECK(chain.active());
    const auto duration = [](std::uint32_t animation) { return animation == 60 ? 1500U : 0U; };
    CHECK_FALSE(chain.step(599, kRowOf, duration).has_value());
    CHECK(chain.step(600, kRowOf, duration) == 60U);
    // The next is due at its delay + now + 500 + the animation's length: 1000 + 600 + 500 + 1500.
    CHECK_FALSE(chain.step(3599, kRowOf, duration).has_value());
    CHECK_FALSE(chain.restorePending());
    CHECK(chain.step(3600, kRowOf, duration) == 0U); // emote 11 plays animation 0, the last: the chain ends
    CHECK(chain.restorePending());
    CHECK_FALSE(chain.active());
    chain.restored();
    CHECK_FALSE(chain.restorePending());
}

TEST_CASE("emote chain: nothing kept ends at the next step, and saves nothing") {
    EmoteChain chain;
    const std::vector<ow::net::QuestEmote> pairs{{.emote = 12, .delay = 0}};
    CHECK_FALSE(chain.set(pairs, 0, kRowOf));
    CHECK(chain.active()); // +0xA00 is the terminator 0, not -1
    const auto duration = [](std::uint32_t) { return 0U; };
    CHECK_FALSE(chain.step(0, kRowOf, duration).has_value());
    CHECK(chain.restorePending());
    CHECK_FALSE(chain.active());
    CHECK_FALSE(chain.set({}, 0, kRowOf)); // no pairs: idle
    CHECK_FALSE(chain.active());
}

TEST_CASE("text emote: the plan of 0x006DD9E0") {
    const TextEmoteSelf standing{};
    SUBCASE("no Emotes row or flag 0x01000000: nothing") {
        CHECK_FALSE(planTextEmote(std::nullopt, standing).send);
        auto self = standing;
        self.unitFlags = 0x01000000;
        CHECK_FALSE(planTextEmote(kRowOf(10), self).send);
    }
    SUBCASE("an animation emote goes out and plays") {
        const auto plan = planTextEmote(kRowOf(10), standing);
        CHECK(plan.send);
        CHECK(plan.playAnimation);
        CHECK_FALSE(plan.standState.has_value());
    }
    SUBCASE("EmoteType 1 with a stand state in 0x10B asks for it") {
        const auto plan = planTextEmote(kRowOf(12), standing);
        CHECK(plan.send);
        CHECK(plan.standState == std::optional<std::uint8_t>(1));
        CHECK_FALSE(plan.playAnimation);
    }
    SUBCASE("flag 0x4000 while running: ERR_NOEMOTEWHILERUNNING when we control the unit") {
        const EmoteRow row{.animation = 60, .flags = 0x4000, .specProc = 0, .specProcParam = 0};
        auto self = standing;
        self.moveFlags = 0x1; // forward
        const auto plan = planTextEmote(row, self);
        CHECK(plan.runningError);
        CHECK_FALSE(plan.send);
    }
    SUBCASE("flag 1 refuses while not standing, flag 0x80 while swimming") {
        auto self = standing;
        self.standState = 1;
        CHECK_FALSE(planTextEmote(EmoteRow{.animation = 60, .flags = 1, .specProc = 0, .specProcParam = 0}, self).send);
        self = standing;
        self.moveFlags = 0x200000;
        CHECK_FALSE(
            planTextEmote(EmoteRow{.animation = 60, .flags = 0x80, .specProc = 0, .specProcParam = 0}, self).send);
    }
    SUBCASE("asleep: only flag 0x200 passes the check, and only EmoteType 1 goes out") {
        auto self = standing;
        self.standState = 3;
        CHECK_FALSE(planTextEmote(kRowOf(10), self).send);
        const EmoteRow wake{.animation = 0, .flags = 0x200, .specProc = 1, .specProcParam = 0};
        const auto plan = planTextEmote(wake, self);
        CHECK(plan.send);
        CHECK(plan.standState == std::optional<std::uint8_t>(0));
    }
}
