#include "test_env.hpp"

#include "ow/app/spell_visuals.hpp"
#include "ow/client/spells.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <map>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

using namespace ow;
using ow::app::ModelHost;
using ow::app::SpellKitData;
using ow::app::SpellVisualData;
using ow::app::SpellVisuals;
using ow::app::VisualCatalog;

namespace {

// A catalog fed by hand: the maps own the rows, so the pointers SpellVisuals keeps stay valid.
class FakeCatalog final : public VisualCatalog {
public:
    std::unordered_map<std::uint32_t, SpellVisualData> visuals; // by spell id
    std::unordered_map<std::uint32_t, SpellKitData> kits;       // by kit id

    const SpellVisualData* visualOf(std::uint32_t spellId) override {
        const auto it = visuals.find(spellId);
        return it == visuals.end() ? nullptr : &it->second;
    }
    const SpellKitData* kitOf(std::uint32_t kitId) override {
        const auto it = kits.find(kitId);
        return it == kits.end() ? nullptr : &it->second;
    }
};

struct Attachment {
    std::uint32_t id = 0, parentUnit = 0, point = 0;
    std::string model;
};

// The world, faked: nothing loads, nothing reads files, and everything SpellVisuals does (asks,
// adds, attaches, moves, removes) is recorded for the tests to look at.
class FakeModelHost final : public ModelHost {
public:
    // modelReady returns exactly what is in `ready`; the ask is recorded, because in the real host
    // it is the ask that starts the read.
    std::set<std::string> ready;
    std::vector<std::string> asked, added;
    std::vector<Attachment> attached;
    std::vector<std::uint32_t> removed;
    std::map<std::uint32_t, glm::dvec3> chestOfUnit; // by unit id
    std::map<std::uint32_t, glm::dvec3> positionOf;  // setUnitTransform, latest per id
    std::uint32_t next = 0;
    std::uint32_t duration = 700; // unitAnimationDuration, what a kit's model reports

    bool modelReady(const std::string& model) override {
        asked.push_back(model);
        return ready.contains(model);
    }
    std::uint32_t addModel(const std::string& model) override {
        added.push_back(model);
        return ++next;
    }
    std::uint32_t attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model) override {
        attached.push_back({.id = ++next, .parentUnit = parent, .point = attachmentId, .model = model});
        return next;
    }
    void removeUnit(std::uint32_t id) override { removed.push_back(id); }
    void setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat&) override {
        positionOf[id] = position;
    }
    [[nodiscard]] std::uint32_t unitAnimationDuration(std::uint32_t) const override { return duration; }
    [[nodiscard]] std::optional<glm::dvec3> chestOf(std::uint32_t unit) const override {
        const auto it = chestOfUnit.find(unit);
        return it == chestOfUnit.end() ? std::nullopt : std::optional{it->second};
    }

    // How many of `model` ended up on `parentUnit` and were not taken away again.
    [[nodiscard]] int placed(std::uint32_t parentUnit, std::string_view model) const {
        return static_cast<int>(std::ranges::count_if(attached, [&](const Attachment& a) {
            return a.parentUnit == parentUnit && std::string_view(a.model) == model &&
                   std::ranges::find(removed, a.id) == removed.end();
        }));
    }
};

constexpr std::uint64_t kCaster = 1, kTarget = 2;
constexpr std::uint32_t kCasterUnit = 7, kTargetUnit = 9;

const app::SpellVisuals::UnitOf kUnitOf = [](std::uint64_t guid) {
    if (guid == kCaster) {
        return kCasterUnit;
    }
    return guid == kTarget ? kTargetUnit : 0;
};

client::SpellEvent startCast(std::uint64_t caster, std::uint32_t spellId, std::uint32_t castTime) {
    client::SpellEvent e;
    e.kind = client::SpellEvent::Kind::Start;
    e.caster = caster;
    e.spellId = spellId;
    e.castTime = castTime;
    return e;
}

client::SpellEvent goCast(std::uint64_t caster, std::uint64_t target, std::uint32_t spellId) {
    client::SpellEvent e;
    e.kind = client::SpellEvent::Kind::Go;
    e.caster = caster;
    e.target = target;
    e.spellId = spellId;
    return e;
}

client::SpellEvent castFailed(std::uint64_t caster) {
    client::SpellEvent e;
    e.kind = client::SpellEvent::Kind::Failed;
    e.caster = caster;
    return e;
}

bool askedFor(const FakeModelHost& world, std::string_view model) {
    return std::ranges::find(world.asked, model) != world.asked.end();
}

// How many standalone models were added (the world effect, the missile): a lifetime count, since
// removal is separate.
int addedCount(const FakeModelHost& world, std::string_view model) {
    return static_cast<int>(
        std::ranges::count_if(world.added, [&](const std::string& m) { return std::string_view(m) == model; }));
}

// One update with these events; `casting` says who still has a cast running that frame.
void step(SpellVisuals& visuals, ModelHost& world, std::vector<client::SpellEvent> events, std::uint32_t now,
          std::map<std::uint64_t, bool> casting = {}) {
    visuals.update(
        events, world, [&](std::uint64_t guid) { return casting.contains(guid) && casting.at(guid); }, kUnitOf, now);
}

// Every spell in these tests: the fireball shape - precast kit 5, cast kit 6, impact kit 7, a
// missile at 10 yd/s. Tests that want it without a missile set the speed to 0.
struct Setup {
    FakeCatalog catalog;
    FakeModelHost world;
    std::vector<std::uint32_t> sounds; // the kit SoundIds that reached the sound system

    Setup() {
        catalog.visuals[101] = [] {
            SpellVisualData v;
            v.precastKit = 5;
            v.castKit = 6;
            v.impactKit = 7;
            v.missileModel = "FireMissile.m2";
            v.speed = 10.0f;
            return v;
        }();
        catalog.kits[5] = [&] {
            SpellKitData k;
            k.animation = 11; // the precast loop
            k.effects = {{21, "FireHand.m2"}, {22, "FireHand.m2"}};
            k.worldEffect = "FlameBase.m2";
            return k;
        }();
        catalog.kits[6] = [&] {
            SpellKitData k;
            k.animation = 33; // a one-shot cast animation
            k.effects = {{21, "FireHand.m2"}, {22, "FireHand.m2"}};
            k.worldEffect = "FlameBase.m2";
            return k;
        }();
        catalog.kits[7] = [&] {
            SpellKitData k;
            k.effects = {{34, "CombatWound.m2"}};
            return k;
        }();
        world.chestOfUnit[kCasterUnit] = {0.0, 0.0, 30.0};
        world.chestOfUnit[kTargetUnit] = {0.0, 20.0, 30.0}; // 20 yards away: 2 s of flight
    }

    SpellVisuals make() {
        SpellVisuals v(catalog);
        v.setKitSound([this](std::uint32_t id) { sounds.push_back(id); });
        return v;
    }
    SpellVisualData& visual() { return catalog.visuals.at(101); }
};

} // namespace

TEST_CASE("spell visuals: ready() asks for every model of a kit, and a ready kit is placed at once") {
    Setup s;
    s.visual().speed = 0; // no missile: the impact plays at once
    s.world.ready = {"FireHand.m2", "FlameBase.m2", "CombatWound.m2"};
    auto v = s.make();

    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000);

    // Every model of the cast kit (both hands and the world effect) and the impact kit was asked;
    // the ask is what starts the read, so a model never asked never becomes ready.
    for (const auto* model : {"FireHand.m2", "FlameBase.m2", "CombatWound.m2"}) {
        CHECK(askedFor(s.world, model));
    }
    CHECK_EQ(s.world.placed(kCasterUnit, "FireHand.m2"), 2);
    CHECK_EQ(addedCount(s.world, "FlameBase.m2"), 1); // the world effect stands alone, at the chest
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1);
    // The cast kit's one-shot animation ends at its kOneShotAnimationMs.
    CHECK(v.animationOf(kCaster, 1001) == std::optional{std::pair{std::uint16_t{33}, false}});
    CHECK(!v.animationOf(kCaster, 2001).has_value());
    // Each effect ends with the model's own animation length (the fake's 700 ms is inside the
    // 500..3000 bounds) and is taken away when it is over.
    v.update({}, s.world, {}, kUnitOf, 1650);
    CHECK(s.world.removed.empty());
    v.update({}, s.world, {}, kUnitOf, 1700);
    CHECK_EQ(s.world.removed.size(), 4);
}

TEST_CASE("spell visuals: a kit's SoundId plays when the kit is placed, not when it is asked for") {
    Setup s;
    s.visual().speed = 0; // no missile: the impact kit is tried in the same update
    s.catalog.kits[6].soundId = 206;
    s.catalog.kits[7].soundId = 307;
    auto v = s.make();

    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000);
    // Neither kit's models are read yet: the client's sound call is made by the kit player, so there
    // is no sound while the kit is only waiting (0x0073B4C2 inside 0x0073B140).
    CHECK(s.sounds.empty());

    s.world.ready = {"FireHand.m2", "FlameBase.m2", "CombatWound.m2"};
    step(v, s.world, {}, 1010);
    const std::vector<std::uint32_t> expected{206, 307}; // cast kit, then impact kit
    CHECK(s.sounds == expected);
}

TEST_CASE("spell visuals: a kit dropped before its models arrive stays silent") {
    Setup s;
    s.visual().speed = 0;
    s.catalog.kits[6].soundId = 206;
    auto v = s.make();

    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000);
    step(v, s.world, {}, 2500); // past kMaxWaitMs: the kit is dropped rather than shown late
    CHECK(s.sounds.empty());
    CHECK_EQ(s.world.placed(kCasterUnit, "FireHand.m2"), 0);
}

TEST_CASE("spell visuals: the precast waits for its models while the cast lasts, and goes at Go") {
    Setup s;
    s.visual().speed = 0; // no missile, so the whole thing lands in the one update
    auto v = s.make();

    step(v, s.world, {startCast(kCaster, 101, 1500)}, 100, {{kCaster, true}});
    // The precast's files are still being read: nothing is placed, the held loop animation runs.
    CHECK(s.world.attached.empty());
    CHECK(v.animationOf(kCaster, 200) == std::optional{std::pair{std::uint16_t{11}, true}});

    // The files come back: the precast is placed on the caster everything still casting.
    s.world.ready = {"FireHand.m2", "FlameBase.m2"};
    step(v, s.world, {}, 300, {{kCaster, true}});
    CHECK_EQ(s.world.placed(kCasterUnit, "FireHand.m2"), 2);
    CHECK_EQ(addedCount(s.world, "FlameBase.m2"), 1);
    CHECK(v.animationOf(kCaster, 400).has_value());

    // The cast goes off: the precast is taken away (and only then the cast kit + impact run).
    s.world.ready = {"FireHand.m2", "FlameBase.m2", "CombatWound.m2"};
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 400);
    CHECK_EQ(s.world.removed.size(), 3);                     // the precast's three models
    CHECK_EQ(s.world.placed(kCasterUnit, "FireHand.m2"), 2); // the cast kit's, still there
    CHECK_EQ(addedCount(s.world, "FlameBase.m2"), 2);        // ...from the cast kit
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1);
    CHECK(v.animationOf(kCaster, 500) == std::optional{std::pair{std::uint16_t{33}, false}});
}

TEST_CASE("spell visuals: a precast whose cast is gone before its models arrive is dropped, not played") {
    SUBCASE("the server sent a Failed") {
        Setup s;
        auto v = s.make();
        step(v, s.world, {startCast(kCaster, 101, 1500)}, 100, {{kCaster, true}});
        step(v, s.world, {castFailed(kCaster)}, 300);
        s.world.ready = {"FireHand.m2", "FlameBase.m2"};
        step(v, s.world, {}, 500);
        CHECK(s.world.attached.empty());
    }
    SUBCASE("the cast disappeared without a word (its caster went out of range)") {
        Setup s;
        auto v = s.make();
        step(v, s.world, {startCast(kCaster, 101, 1500)}, 100, {{kCaster, true}});
        step(v, s.world, {}, 300, {{kCaster, true}}); // still casting, still waiting
        CHECK(s.world.attached.empty());
        // Now the cast is found gone on the same frame the files turn up: dropped all the same.
        s.world.ready = {"FireHand.m2", "FlameBase.m2"};
        step(v, s.world, {}, 500, {{kCaster, false}});
        CHECK(s.world.attached.empty());
    }
}

TEST_CASE("spell visuals: a cast kit that would show after its moment is dropped when it is 1 ms late") {
    Setup s;
    s.visual().speed = 0;
    auto v = s.make();

    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000); // the models are not ready: it waits
    CHECK(s.world.attached.empty());
    v.update({}, s.world, {}, kUnitOf, 2001); // 1001 ms later: kMaxWaitMs is passed
    s.world.ready = {"FireHand.m2", "FlameBase.m2"};
    v.update({}, s.world, {}, kUnitOf, 2200);
    CHECK(s.world.attached.empty());

    // The same wait, with the files arriving in time: placed on the first frame that has them.
    Setup t;
    t.visual().speed = 0;
    auto again = t.make();
    step(again, t.world, {goCast(kCaster, kTarget, 101)}, 1000);
    t.world.ready = {"FireHand.m2", "FlameBase.m2"};
    again.update({}, t.world, {}, kUnitOf, 1200); // 200 ms in: not too late
    CHECK_EQ(t.world.placed(kCasterUnit, "FireHand.m2"), 2);
    CHECK_EQ(addedCount(t.world, "FlameBase.m2"), 1);
}

TEST_CASE("spell visuals: a missile that waits too long is skipped and the impact plays at once") {
    Setup s;
    auto v = s.make();
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000); // FireMissile.m2 is not ready
    CHECK(s.world.added.empty());
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 0);
    CHECK(askedFor(s.world, "FireMissile.m2")); // the ask was made, it is reading

    // On the tick past kMaxWaitMs the spell lands at once, without the missile.
    s.world.ready = {"CombatWound.m2"};
    v.update({}, s.world, {}, kUnitOf, 2101);
    CHECK_EQ(std::ranges::count(s.world.added, std::string{"FireMissile.m2"}), 0);
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1);

    // Exactly kMaxWaitMs is still in time: the missile launches on that very frame.
    Setup t;
    auto again = t.make();
    step(again, t.world, {goCast(kCaster, kTarget, 101)}, 1000);
    t.world.ready = {"FireMissile.m2"};
    again.update({}, t.world, {}, kUnitOf, 2000);
    CHECK_EQ(std::ranges::count(t.world.added, std::string{"FireMissile.m2"}), 1);
}

TEST_CASE("spell visuals: a missile flies from the caster's chest to the target's and lands") {
    Setup s;
    s.world.ready = {"FireMissile.m2", "CombatWound.m2"};
    auto v = s.make();

    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    REQUIRE_EQ(s.world.added.size(), 1ul);
    const auto missile = s.world.next;                                    // addModel returned it as the last id
    CHECK_EQ(s.world.positionOf.at(missile), glm::dvec3(0.0, 0.0, 30.0)); // it starts at the chest

    v.update({}, s.world, {}, kUnitOf, 1000); // 1 s in: halfway
    CHECK(s.world.removed.empty());
    CHECK_EQ(s.world.positionOf.at(missile), glm::dvec3(0.0, 10.0, 30.0));

    v.update({}, s.world, {}, kUnitOf, 2000);                   // 2 s: there it lands
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1); // the impact plays where it lands
    CHECK(std::ranges::find(s.world.removed, missile) != s.world.removed.end());
    CHECK(v.activeEffects() == 1); // the impact kit's effect, whose 700 ms still runs

    // A target that vanished mid-flight takes its missile, and nothing lands.
    Setup g;
    g.world.ready = {"FireMissile.m2"};
    g.world.chestOfUnit[kCasterUnit] = {0.0, 0.0, 30.0};
    g.world.chestOfUnit.erase(kTargetUnit);
    auto gone = g.make();
    step(gone, g.world, {goCast(kCaster, kTarget, 101)}, 0);
    const auto lost = g.world.next;
    gone.update({}, g.world, {}, kUnitOf, 1000);
    CHECK(std::ranges::find(g.world.removed, lost) != g.world.removed.end());
    CHECK_EQ(g.world.placed(kTargetUnit, "CombatWound.m2"), 0);
    CHECK(gone.activeEffects() == 0);
}

TEST_CASE("spell visuals: the start of a cast warms the models of every kit and the missile") {
    Setup s;
    auto v = s.make();
    step(v, s.world, {startCast(kCaster, 101, 1500)}, 0, {{kCaster, true}});
    // The precast was asked (and placed when not ready: waiting), the cast and impact kits and the
    // missile were asked by warm(), so they are read while the cast runs.
    for (const auto* model : {"FireHand.m2", "FlameBase.m2", "CombatWound.m2", "FireMissile.m2"}) {
        CHECK(askedFor(s.world, model));
    }
}

TEST_CASE("spell visuals: clear() forgets everything (a map change)") {
    Setup s;
    s.world.ready = {"FireHand.m2", "FlameBase.m2"};
    auto v = s.make();
    step(v, s.world, {startCast(kCaster, 101, 1500)}, 0, {{kCaster, true}});
    REQUIRE_EQ(s.world.attached.size(), 2ul); // the two hands; the world effect stands alone
    CHECK(v.activeEffects() == 0);            // a held precast is not in the end-effects count
    v.clear();
    // (clear() sends no removeUnit: after a map change the whole world is gone with it)
    // After the clear the cast comes back from scratch on the next Start.
    step(v, s.world, {startCast(kCaster, 101, 1500)}, 1000, {{kCaster, true}});
    CHECK_EQ(s.world.attached.size(), 4ul); // two fresh hands, for the new placement
    CHECK_EQ(v.animationOf(kCaster, 1100), std::optional{std::pair{std::uint16_t{11}, true}});
}

// SpellVisualKit 989, the ghost (T-0405; orig: 0x004E2CE0): base effect 717 "Spells\Ghost_state.mdx" on attachment 19,
// CharProc 1 with 9222653 (0x8CB9FD) and CharProc 14 with 0.5.
TEST_CASE("spell visuals: a kit's model colour and alpha from its CharProcs" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    ow::app::DbVisualCatalog catalog(db);
    const auto* kit = catalog.kitOf(989);
    REQUIRE(kit != nullptr);
    REQUIRE(kit->modelColor.has_value());
    CHECK(kit->modelColor->r == doctest::Approx(140.0f / 255.0f));
    CHECK(kit->modelColor->g == doctest::Approx(185.0f / 255.0f));
    CHECK(kit->modelColor->b == doctest::Approx(253.0f / 255.0f));
    CHECK(kit->modelAlpha.value_or(1.0f) == doctest::Approx(0.5f));
    REQUIRE(kit->effects.size() == 1);
    CHECK(kit->effects[0].first == 19);
    CHECK(kit->effects[0].second.find("Ghost_state") != std::string::npos);
}
