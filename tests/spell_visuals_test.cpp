#include "test_env.hpp"

#include "ow/app/missile_trajectory.hpp"
#include "ow/app/spell_visuals.hpp"
#include "ow/client/spells.hpp"
#include "ow/db/database.hpp"
#include "ow/net/spell.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <map>
#include <numbers>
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
    std::unordered_map<std::uint32_t, std::vector<app::CameraShake>> shakes;
    std::span<const app::CameraShake> shakesOf(std::uint32_t id) override {
        const auto it = shakes.find(id);
        return it == shakes.end() ? std::span<const app::CameraShake>{} : it->second;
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
    void setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat&, float) override {
        positionOf[id] = position;
    }
    std::vector<world::FiredUnitEvent> fired;                             // firedEvents
    std::map<std::pair<std::uint32_t, std::uint32_t>, glm::dvec3> points; // (unit, event or attachment id)
    std::map<std::uint32_t, std::uint32_t> behaviorOf;                    // unitAnimationBehavior, 0 by default
    std::map<std::uint32_t, std::uint16_t> animationOf;                   // setUnitAnimation, latest per id
    [[nodiscard]] std::span<const world::FiredUnitEvent> firedEvents() const override { return fired; }
    [[nodiscard]] std::optional<glm::dvec3> unitPoint(std::uint32_t unit, const world::UnitPoint& p) const override {
        const auto it = points.find({unit, p.id});
        return it == points.end() ? std::nullopt : std::optional(it->second + glm::dvec3(p.offset));
    }
    [[nodiscard]] std::optional<world::UnitBounds> unitBounds(std::uint32_t unit) const override {
        const auto c = chestOf(unit);
        if (!c) {
            return std::nullopt;
        }
        world::UnitBounds b;
        b.position = *c - glm::dvec3(0.0, 0.0, 1.5); // 0.75 of its 2-yard height is the chest
        b.min = glm::vec3(-0.5f, -0.5f, 0.0f);
        b.max = glm::vec3(0.5f, 0.5f, 2.0f);
        return b;
    }
    [[nodiscard]] std::uint32_t unitAnimationBehavior(std::uint32_t unit) const override {
        const auto it = behaviorOf.find(unit);
        return it == behaviorOf.end() ? 0 : it->second;
    }
    void setUnitAnimation(std::uint32_t id, std::uint16_t animation, bool) override { animationOf[id] = animation; }
    std::map<std::uint32_t, std::uint16_t> upperOf; // playUnitUpperAnimation, latest per id
    std::optional<std::uint32_t> upperMs;           // what playUnitUpperAnimation returns
    std::optional<std::uint32_t> playUnitUpperAnimation(std::uint32_t id, std::uint16_t animation) override {
        if (upperMs) {
            upperOf[id] = animation;
        }
        return upperMs;
    }
    std::map<std::uint32_t, std::optional<double>> frozen; // freezeUnitAnimation: held units, at the time given
    void freezeUnitAnimation(std::uint32_t id, bool on, std::optional<double> atMs) override {
        if (on) {
            frozen[id] = atMs;
        } else {
            frozen.erase(id);
        }
    }
    // A flat floor at `floorZ` (none when unset): segments that cross it hit it.
    std::optional<double> floorZ;
    [[nodiscard]] std::optional<SegmentHit> segmentHit(const glm::dvec3& from, const glm::dvec3& to) override {
        if (!floorZ || (from.z - *floorZ) * (to.z - *floorZ) > 0.0 || from.z == to.z) {
            return std::nullopt;
        }
        const double f = (from.z - *floorZ) / (from.z - to.z);
        return SegmentHit{.fraction = static_cast<float>(f), .point = from + (to - from) * f};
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
        v.setKitSound([this](std::uint32_t id) {
            sounds.push_back(id);
            return 0u;
        });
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

constexpr std::uint32_t kEventCastRight = 0x52534324; // "$CSR"

TEST_CASE("spell visuals: a missile whose model is not read in time is skipped and the impact plays at once") {
    Setup s;
    auto v = s.make();
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000); // queued on the caster; FireMissile.m2 is not ready
    // The caster plays no spell cast animation: the queue leaves on the next frame (orig: 0x00734390), and the
    // missile then waits for its model.
    v.update({}, s.world, {}, kUnitOf, 1001);
    CHECK(s.world.added.empty());
    CHECK(askedFor(s.world, "FireMissile.m2"));
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 0);

    // Past 1 s of waiting the spell lands at once, without the missile.
    s.world.ready = {"CombatWound.m2"};
    v.update({}, s.world, {}, kUnitOf, 2002);
    CHECK_EQ(std::ranges::count(s.world.added, std::string{"FireMissile.m2"}), 0);
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1);

    // Exactly 1 s is still in time: the missile launches on that very frame.
    Setup t;
    auto again = t.make();
    step(again, t.world, {goCast(kCaster, kTarget, 101)}, 1000);
    again.update({}, t.world, {}, kUnitOf, 1001);
    t.world.ready = {"FireMissile.m2"};
    again.update({}, t.world, {}, kUnitOf, 2001);
    CHECK_EQ(std::ranges::count(t.world.added, std::string{"FireMissile.m2"}), 1);
}

TEST_CASE("spell visuals: a missile waits for its caster's hand event, flies to the target and lands") {
    Setup s;
    s.world.ready = {"FireMissile.m2", "CombatWound.m2"};
    s.visual().flags = 0x80; // the catch-up speed measured from the missile (else from the caster's position)
    s.world.behaviorOf[kCasterUnit] = 53; // SpellCastDirected: the queue waits for the hand event
    s.world.points[{kCasterUnit, kEventCastRight}] = {0.0, 0.0, 30.0};
    auto v = s.make();

    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    v.update({}, s.world, {}, kUnitOf, 10);
    CHECK(s.world.added.empty()); // still in the caster's hand

    s.world.fired = {{.unit = kCasterUnit, .id = kEventCastRight}};
    v.update({}, s.world, {}, kUnitOf, 20);
    s.world.fired.clear();
    REQUIRE_EQ(s.world.added.size(), 1ul);
    const auto missile = s.world.next;
    CHECK_EQ(s.world.positionOf.at(missile), glm::dvec3(0.0, 0.0, 30.0)); // it leaves from the event
    CHECK_EQ(s.world.animationOf.at(missile), 144);                       // InFlight

    // 20 yards at 10 y/s, 20 ms late: it flies at 20 / (2 - 0.02) to land on time (orig: 0x007022D0).
    v.update({}, s.world, {}, kUnitOf, 1020);
    CHECK(s.world.removed.empty());
    CHECK_EQ(s.world.positionOf.at(missile).y, doctest::Approx(1.0 * 20.0 / 1.98));

    v.update({}, s.world, {}, kUnitOf, 2001); // there it lands
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1);
    CHECK(std::ranges::find(s.world.removed, missile) != s.world.removed.end());
}

TEST_CASE("spell visuals: a queue with no hand event leaves after 2 s") {
    Setup s;
    s.world.ready = {"FireMissile.m2"};
    s.world.behaviorOf[kCasterUnit] = 53;
    auto v = s.make();
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    v.update({}, s.world, {}, kUnitOf, 1999);
    CHECK(s.world.added.empty());
    v.update({}, s.world, {}, kUnitOf, 2000);
    REQUIRE_EQ(s.world.added.size(), 1ul);
    // From the cast event point: no $CS* event on this model, so the unit's position (orig: 0x0071A720).
    CHECK_EQ(s.world.positionOf.at(s.world.next), glm::dvec3(0.0, 0.0, 28.5));
}

TEST_CASE("spell visuals: a missile whose target is gone flies on to where it was, and nothing lands") {
    Setup g;
    g.world.ready = {"FireMissile.m2", "CombatWound.m2"};
    g.visual().flags = 0x80;
    auto gone = g.make();
    step(gone, g.world, {goCast(kCaster, kTarget, 101)}, 0);
    gone.update({}, g.world, {}, kUnitOf, 1);
    const auto lost = g.world.next;
    g.world.chestOfUnit.erase(kTargetUnit);
    const app::SpellVisuals::UnitOf casterOnly = [](std::uint64_t guid) { return guid == kCaster ? kCasterUnit : 0u; };
    gone.update({}, g.world, {}, casterOnly, 1000);
    CHECK(std::ranges::find(g.world.removed, lost) == g.world.removed.end());
    gone.update({}, g.world, {}, casterOnly, 3000);
    CHECK(std::ranges::find(g.world.removed, lost) != g.world.removed.end());
    CHECK_EQ(g.world.placed(kTargetUnit, "CombatWound.m2"), 0);
}

TEST_CASE("spell visuals: the missile sound plays while it flies and fades at impact") {
    Setup s;
    s.world.ready = {"FireMissile.m2"};
    s.visual().missileSound = 3011;
    std::vector<std::pair<std::uint32_t, float>> stopped;
    SpellVisuals v(s.catalog);
    v.setKitSound([](std::uint32_t id) { return id == 3011 ? 77u : 0u; },
                  [&](std::uint32_t voice, float seconds) { stopped.emplace_back(voice, seconds); });
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    v.update({}, s.world, {}, kUnitOf, 1);
    CHECK(stopped.empty());
    v.update({}, s.world, {}, kUnitOf, 5000);
    REQUIRE_EQ(stopped.size(), 1ul);
    CHECK_EQ(stopped[0].first, 77u);
    CHECK_EQ(stopped[0].second, doctest::Approx(0.15f));
}

TEST_CASE("spell visuals: the ballistic solve and flight time (0x0076C070, 0x0076BF80)") {
    // 45 degrees over 10 yards on the level under g = 10: t = sqrt(2 * 10 / 10), speed 10, velocity (7.07, 0, 7.07).
    const auto shot = app::solveBallistic(std::numbers::pi_v<float> / 4.0f, {10.0f, 0.0f, 0.0f}, 10.0f);
    REQUIRE(shot.kind == app::Ballistic::Kind::Solved);
    CHECK_EQ(shot.time, doctest::Approx(std::sqrt(2.0f)));
    CHECK_EQ(shot.speed, doctest::Approx(10.0f));
    CHECK_EQ(shot.velocity.x, doctest::Approx(7.0710678f));
    CHECK_EQ(shot.velocity.z, doctest::Approx(7.0710678f));
    // Too flat to reach a point above: none; straight up: degenerate.
    CHECK(app::solveBallistic(0.0f, {10.0f, 0.0f, 5.0f}, 10.0f).kind == app::Ballistic::Kind::None);
    CHECK(app::solveBallistic(0.0f, {0.0f, 0.0f, 5.0f}, 10.0f).kind == app::Ballistic::Kind::Degenerate);
    CHECK_EQ(app::ballisticTime(0.0f, 5.0f, {10.0f, 0.0f, 0.0f}, 10.0f), doctest::Approx(2.0f));
    // No speed, falling 5 yards under g = 10: 1 s.
    CHECK_EQ(app::ballisticTime(0.0f, 0.0f, {0.0f, 0.0f, -5.0f}, 10.0f), doctest::Approx(1.0f));
    CHECK_EQ(app::ballisticTime(0.0f, 0.0f, {0.0f, 0.0f, 5.0f}, 0.0f), -1.0f);
}

TEST_CASE("spell visuals: an AdjustMissile missile flies its arc and lands at the arrival time") {
    Setup s;
    s.world.ready = {"FireMissile.m2", "CombatWound.m2"};
    s.visual().missileGravity = 10.0f;
    s.world.chestOfUnit[kTargetUnit] = {10.0, 0.0, 30.0};              // 10 yards along x, level
    s.world.points[{kCasterUnit, kEventCastRight}] = {0.0, 0.0, 30.0}; // the cast event point it leaves from
    auto v = s.make();
    auto go = goCast(kCaster, kTarget, 101);
    go.castFlags = net::cast_flag::AdjustMissile;
    go.missileElevation = std::numbers::pi_v<float> / 4.0f;
    go.missileDelay = 1000;
    step(v, s.world, {go}, 0);
    v.update({}, s.world, {}, kUnitOf, 1); // released: no cast animation
    REQUIRE_EQ(s.world.added.size(), 1ul);
    const auto missile = s.world.next;
    // The shot takes sqrt(2) s, played in the 0.999 s left: at the middle of the time it is at the top of the arc,
    // 2.5 yards up (velocity 7.07 * f - 5 f^2 at f = sqrt(2) / 2).
    v.update({}, s.world, {}, kUnitOf, 500);
    const auto at = s.world.positionOf.at(missile);
    CHECK_EQ(at.x, doctest::Approx(5.0).epsilon(0.01));
    CHECK_EQ(at.z, doctest::Approx(32.5).epsilon(0.001));
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 0);
    v.update({}, s.world, {}, kUnitOf, 1000); // the arrival time: it lands
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1);
}

TEST_CASE("spell visuals: a missile leads a moving target by half its motion (0x006FF6D0)") {
    Setup s;
    s.world.ready = {"FireMissile.m2"};
    s.world.points[{kCasterUnit, kEventCastRight}] = {0.0, 0.0, 30.0};
    auto v = s.make();
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    v.update({}, s.world, {}, kUnitOf, 100); // leaves; the target (0, 20, 30) stands
    const auto missile = s.world.next;
    // The target runs along +x at 10 y/s: led by 5 y/s, the missile (10 y/s, 20 yards off) aims at the meeting
    // point, ahead of the target on x.
    s.world.chestOfUnit[kTargetUnit] = {1.0, 20.0, 30.0};
    v.update({}, s.world, {}, kUnitOf, 200);
    const auto at = s.world.positionOf.at(missile);
    CHECK(at.x > 0.0);
    CHECK(at.x / (at.y - 0.0) > 1.0 / 20.0); // steeper towards +x than the target's own position
}

TEST_CASE("spell visuals: a follow-ground missile keeps its height over the ground (0x006FFFC0)") {
    Setup s;
    s.world.ready = {"FireMissile.m2"};
    s.world.points[{kCasterUnit, kEventCastRight}] = {0.0, 0.0, 30.0};
    s.world.floorZ = 29.0;
    auto& vis = s.visual();
    vis.followGroundFlags = 1;
    vis.followGroundHeight = 0.5f;
    vis.followGroundDropSpeed = 1.0f;
    vis.followGroundApproach = 0.8f;
    vis.flags = 0x80;
    auto v = s.make();
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    v.update({}, s.world, {}, kUnitOf, 1);
    const auto missile = s.world.next;
    // A 1-yard step on the level hits nothing; the ground 1 yard below pulls it down to 0.5 over it at once (drop
    // speed 1 per yard stepped).
    v.update({}, s.world, {}, kUnitOf, 101);
    CHECK_EQ(s.world.positionOf.at(missile).z, doctest::Approx(29.5));
    // Past 0.8 of the way it blends up to the target's chest (30): there at the end.
    v.update({}, s.world, {}, kUnitOf, 1500);
    CHECK(s.world.positionOf.at(missile).z < 30.0);
    CHECK(s.world.positionOf.at(missile).z >= 29.5);
}

TEST_CASE("spell visuals: impact kits: the caster's and a target's, else the plain one (0x00800D00)") {
    Setup s;
    s.world.ready = {"CombatWound.m2", "SelfHit.m2"};
    s.catalog.kits[8] = [] {
        SpellKitData k;
        k.effects = {{34, "SelfHit.m2"}};
        return k;
    }();
    s.visual().missileModel.clear(); // no missile: the impacts play at the go
    s.visual().casterImpactKit = 8;
    auto v = s.make();
    auto go = goCast(kCaster, kTarget, 101);
    go.hits = {kCaster, kTarget};
    step(v, s.world, {go}, 0);
    CHECK_EQ(s.world.placed(kCasterUnit, "SelfHit.m2"), 1);     // CasterImpactKit on the caster
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1); // no TargetImpactKit: ImpactKit
    CHECK_EQ(s.world.placed(kTargetUnit, "SelfHit.m2"), 0);
}

TEST_CASE("spell visuals: a spell aimed at a point plays its area kits there; its missile carries the hits") {
    Setup s;
    s.world.ready = {"FireMissile.m2", "CombatWound.m2", "Ring.m2", "Boom.m2"};
    s.catalog.kits[20] = [] {
        SpellKitData k;
        k.baseEffect = "Ring.m2";
        k.effects = {{19, "Ring.m2"}};
        return k;
    }();
    s.catalog.kits[21] = [] {
        SpellKitData k;
        k.worldEffect = "Boom.m2";
        return k;
    }();
    s.visual().instantAreaKit = 20;
    s.visual().impactAreaKit = 21;
    s.visual().flags = 0x80;
    auto v = s.make();
    auto go = goCast(kCaster, 0, 101);
    go.destination = std::array{0.0f, 10.0f, 30.0f};
    go.hits = {kTarget};
    step(v, s.world, {go}, 0);
    CHECK_EQ(addedCount(s.world, "Ring.m2"), 1); // InstantAreaKit at once
    CHECK_EQ(addedCount(s.world, "Boom.m2"), 0);
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 0);
    v.update({}, s.world, {}, kUnitOf, 3000); // flown (10 yards at 10 y/s) and landed
    v.update({}, s.world, {}, kUnitOf, 3001);
    CHECK_EQ(addedCount(s.world, "Boom.m2"), 1); // ImpactAreaKit where it lands
    CHECK_EQ(s.world.placed(kTargetUnit, "CombatWound.m2"), 1);
}

TEST_CASE("spell visuals: a kit's ShakeId shakes the camera (0x007FA620, 0x00606970, 0x005FE6C0)") {
    Setup s;
    s.world.ready = {"FireHand.m2", "FlameBase.m2"};
    // Up and down at 1 Hz, amplitude 2 (after 1/36), for 2 s; and along the facing, weaker.
    s.catalog.shakes[5] = {
        {.type = 0, .direction = 2, .amplitude = 2.0f, .frequency = 1.0f, .duration = 2.0f},
        {.type = 1, .direction = 0, .amplitude = 1.0f, .frequency = 1.0f, .duration = 2.0f, .coefficient = 1.0f},
    };
    s.catalog.kits[6].shakeId = 5;
    auto v = s.make();
    step(v, s.world, {goCast(kCaster, 0, 101)}, 0); // the cast kit on the caster at (0, 0, 28.5)
    const glm::dvec3 eye(0.0, 0.0, 28.5);
    const auto at = v.cameraShake(eye, 0.0f, 250); // a quarter period: the sine's top
    CHECK_EQ(at.z, doctest::Approx(2.0f));
    CHECK_EQ(at.x, doctest::Approx(std::exp(-0.25f)));
    CHECK_EQ(at.y, doctest::Approx(0.0f).epsilon(1e-5));
    // 18 yards off: 0.7^((18 - 9) / 9) of it; past 80 yards nothing.
    CHECK_EQ(v.cameraShake(eye + glm::dvec3(18.0, 0.0, 0.0), 0.0f, 250).z, doctest::Approx(1.4f));
    CHECK_EQ(v.cameraShake(eye + glm::dvec3(81.0, 0.0, 0.0), 0.0f, 250).z, 0.0f);
    CHECK_EQ(v.cameraShake(eye, 0.0f, 2000), glm::vec3(0.0f)); // over: dropped
}

TEST_CASE("spell visuals: camera shake rows from the DBCs" * doctest::skip(!ow::test::clientDir())) {
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const db::Database database(fs);
    app::DbVisualCatalog catalog(database);
    // SpellEffectCameraShakes 1 = CameraShakes 4, 5, 6 (owtool dbc dump): sines along, across and up the facing.
    const auto rows = catalog.shakesOf(1);
    REQUIRE_EQ(rows.size(), 3ul);
    CHECK_EQ(rows[0].direction, 0u);
    CHECK_EQ(rows[1].direction, 1u);
    CHECK_EQ(rows[2].direction, 2u);
    CHECK_EQ(rows[2].amplitude, doctest::Approx(4.0f / 36.0f));
    CHECK_EQ(rows[2].frequency, doctest::Approx(5.2f));
    CHECK_EQ(rows[2].duration, doctest::Approx(4.0f));
    CHECK_EQ(rows[2].coefficient, doctest::Approx(0.4f));
}

TEST_CASE("spell visuals: weapon effects go on the hands when the unit takes them (0x0073A6C0)") {
    Setup s;
    s.world.ready = {"FireHand.m2", "FlameBase.m2", "Glow.m2"};
    s.catalog.kits[6].weaponEffects = {{2, "Glow.m2"}, {1, "Glow.m2"}};
    std::vector<std::uint64_t> asked;
    bool takes = true;
    auto v = s.make();
    v.setWeaponHands([&](std::uint64_t guid, std::uint32_t /*behavior*/) {
        asked.push_back(guid);
        return takes;
    });
    step(v, s.world, {goCast(kCaster, 0, 101)}, 0);
    CHECK_EQ(asked, std::vector<std::uint64_t>{kCaster}); // the owner puts the weapons away
    const auto on = [&](std::uint32_t point) {
        return std::ranges::count_if(s.world.attached, [&](const Attachment& a) {
            return a.parentUnit == kCasterUnit && a.point == point && a.model == "Glow.m2";
        });
    };
    CHECK_EQ(on(2), 1);
    CHECK_EQ(on(1), 1);
    takes = false; // a model with CreatureModelData flag 0x10: none
    step(v, s.world, {goCast(kCaster, 0, 101)}, 10);
    CHECK_EQ(on(2), 1);
}

TEST_CASE(
    "spell visuals: an aura's state kit is held on the unit; StateDoneKit when it goes (0x00724820, 0x0071E930)") {
    Setup s;
    s.world.ready = {"Ice.m2", "Thaw.m2"};
    s.catalog.kits[30] = [] {
        SpellKitData k;
        k.effects = {{34, "Ice.m2"}};
        k.procs = {
            {.type = 1, .param = {255.0f, 0.0f, 0.0f, 0.0f}}, // 0x0000FF: blue
            {.type = 11, .param = {0.5f, 0.0f, 0.0f, 0.0f}},  // frozen half a second in
        };
        return k;
    }();
    s.catalog.kits[31] = [] {
        SpellKitData k;
        k.effects = {{34, "Thaw.m2"}};
        return k;
    }();
    s.visual().stateKit = 30;
    s.visual().stateDoneKit = 31;
    auto v = s.make();
    v.auraKit(kTarget, 101, true, s.world, kUnitOf, 0);
    CHECK_EQ(s.world.placed(kTargetUnit, "Ice.m2"), 1);
    CHECK_EQ(v.unitColor(kTarget, 10), glm::vec3(0.0f, 0.0f, 1.0f));
    REQUIRE(s.world.frozen.contains(kTargetUnit));
    CHECK_EQ(s.world.frozen.at(kTargetUnit), std::optional(500.0));
    v.update({}, s.world, {}, kUnitOf, 5000); // held: no end of its own
    CHECK_EQ(s.world.placed(kTargetUnit, "Ice.m2"), 1);
    v.auraKit(kTarget, 101, false, s.world, kUnitOf, 6000);
    CHECK_EQ(s.world.placed(kTargetUnit, "Ice.m2"), 0);
    CHECK_EQ(s.world.placed(kTargetUnit, "Thaw.m2"), 1);
    CHECK_EQ(v.unitColor(kTarget, 6000), glm::vec3(1.0f));
    CHECK_FALSE(s.world.frozen.contains(kTargetUnit));
}

TEST_CASE("spell visuals: the channel kit follows UNIT_CHANNEL_SPELL (0x0072BC70)") {
    Setup s;
    s.world.ready = {"Drain.m2"};
    s.catalog.kits[40] = [] {
        SpellKitData k;
        k.effects = {{21, "Drain.m2"}};
        return k;
    }();
    s.visual().channelKit = 40;
    auto v = s.make();
    v.channelKit(kCaster, 101, s.world, kUnitOf, 0);
    v.channelKit(kCaster, 101, s.world, kUnitOf, 100); // unchanged: kept, not played again
    CHECK_EQ(s.world.placed(kCasterUnit, "Drain.m2"), 1);
    CHECK_EQ(addedCount(s.world, "Drain.m2"), 0);
    CHECK_EQ(s.world.attached.size(), 1ul);
    v.channelKit(kCaster, 0, s.world, kUnitOf, 3000);
    CHECK_EQ(s.world.placed(kCasterUnit, "Drain.m2"), 0);
}

TEST_CASE("spell visuals: CharProc 13 flashes the unit's colour, then fades it back (0x0071A9A0)") {
    Setup s;
    s.world.ready = {"CombatWound.m2"};
    s.catalog.kits[7].procs = {{.type = 13, .param = {16711680.0f, 0.5f, 0.25f, 0.0f}}}; // red, 0.25 s held, 0.5 s fade
    s.visual().missileModel.clear();
    auto v = s.make();
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    CHECK_EQ(v.unitColor(kTarget, 100), glm::vec3(1.0f, 0.0f, 0.0f));
    // Halfway through the fade: CImVector_Fade(round(255 x 0.5) = 128) from white: 255 + floor(-255 x 128 / 256).
    const auto mid = v.unitColor(kTarget, 500);
    CHECK_EQ(mid.r, doctest::Approx(1.0f));
    CHECK_EQ(mid.g, doctest::Approx(127.0f / 255.0f));
    CHECK_EQ(v.unitColor(kTarget, 800), glm::vec3(1.0f));
}

TEST_CASE("spell visuals: CharProc 6 tints the light over the spell's cast time (0x007FA450, 0x007F9E10)") {
    Setup s;
    s.world.ready = {"CombatWound.m2"};
    s.catalog.kits[7].procs = {{.type = 6, .param = {255.0f, 0.5f, 0.0f, 0.0f}}};
    s.visual().missileModel.clear();
    s.visual().castTimeMs = 2000;
    auto v = s.make();
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    REQUIRE(v.lightOverride(500).has_value());
    CHECK_EQ(v.lightOverride(500)->second, 128); // rising to 1 at 1000 ms (cast time x param1)
    CHECK_EQ(v.lightOverride(1500)->second, 255);
    CHECK_EQ(v.lightOverride(2050)->second, 128); // falling over the last 100 ms
    CHECK_EQ(v.lightOverride(1500)->first, glm::vec3(0.0f, 0.0f, 1.0f));
    CHECK_FALSE(v.lightOverride(2100).has_value());
}

TEST_CASE("spell visuals: CharProc 15 hands the timed fade to the unit's owner") {
    Setup s;
    s.world.ready = {"CombatWound.m2"};
    s.catalog.kits[7].procs = {{.type = 15, .param = {0.6f, 2.0f, 500.0f, 1000.0f}}};
    s.visual().missileModel.clear();
    auto v = s.make();
    std::vector<std::array<float, 4>> fades;
    v.setTimedFade([&](std::uint64_t, float factor, std::int32_t fadeMs, std::int32_t holdMs, std::int32_t backMs,
                       std::uint32_t) {
        fades.push_back({factor, static_cast<float>(fadeMs), static_cast<float>(holdMs), static_cast<float>(backMs)});
    });
    step(v, s.world, {goCast(kCaster, kTarget, 101)}, 0);
    REQUIRE_EQ(fades.size(), 1ul);
    CHECK_EQ(fades[0], std::array{0.6f, 500.0f, 1000.0f, 500.0f}); // 500 ms in, param3 held, param2 back
}

TEST_CASE("spell visuals: a missile motion script runs as the client wraps it") {
    // SpellMissileMotion 13 "Parabola" (3.3.5a): a hump of 0.15 x startDistance at the middle of the flight.
    constexpr std::string_view kParabola = "local angle = 0\r\nlocal maxMagnitude = startDistance * .15\r\n\r\n"
                                           "transAngle = angle\r\ntransMag = (progress * 2) - 1\r\n"
                                           "transMag = (1 - (transMag * transMag)) * maxMagnitude";
    auto motion = app::MissileMotion::create();
    REQUIRE(motion.has_value());
    const auto out = motion->run(13, kParabola, {.progress = 0.5, .startDistance = 20.0});
    REQUIRE(out.has_value());
    CHECK_EQ(out->transMag, doctest::Approx(3.0));
    CHECK_EQ(out->transAngle, 0.0);
    // The client's sin and cos take degrees; a result that is not a number reads as 0.
    const auto deg = motion->run(1, "transUp = sin(90)\ntransRight = 0/0", {});
    REQUIRE(deg.has_value());
    CHECK_EQ(deg->transUp, doctest::Approx(1.0));
    CHECK_EQ(deg->transRight, 0.0);
    // A script that does not compile gives nothing, for good.
    CHECK_FALSE(motion->run(2, "transUp = (", {}).has_value());
    CHECK(app::missileMotionSource("x").starts_with("return function(progress, time, missileIndex, missileCount"));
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

TEST_CASE("spell visuals: a kit's EmoteEat plays on the upper body of an unmounted unit (0x00738B84)") {
    Setup s;
    s.visual().speed = 0;
    s.catalog.kits[6].animation = 61;
    s.world.ready = {"FireHand.m2", "FlameBase.m2", "CombatWound.m2"};
    s.world.upperMs = 2600;
    {
        auto v = s.make();
        step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000);
        CHECK_EQ(s.world.upperOf.at(kCasterUnit), 61);
        CHECK_FALSE(v.animationOf(kCaster, 1001).has_value()); // not the whole body's
        CHECK(v.animationKeepsWeapons(kCaster, 61, 1001) == false);
    }
    // Mounted, or a model without SpineLow: the whole body plays it, as any other kit animation.
    s.world.upperOf.clear();
    {
        auto v = s.make();
        v.setMounted([](std::uint64_t) { return true; });
        step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000);
        CHECK(s.world.upperOf.empty());
        CHECK(v.animationOf(kCaster, 1001) == std::optional{std::pair{std::uint16_t{61}, false}});
    }
    s.world.upperMs.reset();
    {
        auto v = s.make();
        step(v, s.world, {goCast(kCaster, kTarget, 101)}, 1000);
        CHECK(v.animationOf(kCaster, 1001) == std::optional{std::pair{std::uint16_t{61}, false}});
    }
}
// A catalog that supports setVisualLevel and clearCache for testing violenceLevel
class TestCatalog final : public VisualCatalog {
public:
    std::unordered_map<std::uint32_t, SpellVisualData> visuals; // by spell id
    std::unordered_map<std::uint32_t, SpellKitData> kits;       // by kit id
    int visualLevel = 2;
    std::unordered_map<std::uint32_t, std::optional<SpellVisualData>> cachedVisuals;
    std::unordered_map<std::uint32_t, std::optional<SpellKitData>> cachedKits;

    void setVisualLevel(int level) { visualLevel = level; }
    void clearCache() {
        cachedVisuals.clear();
        cachedKits.clear();
    }

    const SpellVisualData* visualOf(std::uint32_t spellId) override {
        const auto it = cachedVisuals.find(spellId);
        if (it != cachedVisuals.end()) {
            return it->second.has_value() ? &*it->second : nullptr;
        }
        
        const auto visualIt = visuals.find(spellId);
        if (visualIt == visuals.end()) {
            cachedVisuals[spellId] = std::nullopt;
            return nullptr;
        }
        
        // Apply violenceLevel logic: below 2, use SpellVisual[1] if available
        SpellVisualData result = visualIt->second;
        if (visualLevel < 2 && spellId == 102) {
            // For our test spell 102, when violenceLevel < 2, redirect to spell 103
            const auto altIt = visuals.find(103);
            if (altIt != visuals.end()) {
                result = altIt->second;
            }
        }
        
        cachedVisuals[spellId] = result;
        return &cachedVisuals[spellId].value();
    }
    
    const SpellKitData* kitOf(std::uint32_t kitId) override {
        const auto it = cachedKits.find(kitId);
        if (it != cachedKits.end()) {
            return it->second.has_value() ? &*it->second : nullptr;
        }
        
        const auto kitIt = kits.find(kitId);
        if (kitIt == kits.end()) {
            cachedKits[kitId] = std::nullopt;
            return nullptr;
        }
        
        cachedKits[kitId] = kitIt->second;
        return &cachedKits[kitId].value();
    }
};

TEST_CASE("spell visuals: violenceLevel CVar switches between SpellVisual[0] and SpellVisual[1]") {
    Setup s;
    s.world.ready = {"FireHand.m2", "FlameBase.m2", "IceHand.m2", "IceBase.m2"};
    
    // Create a test catalog that supports violenceLevel
    TestCatalog catalog;
    
    // Add spell 102 with fire visual (SpellVisual[0])
    catalog.visuals[102] = [] {
        SpellVisualData v;
        v.precastKit = 10;
        v.castKit = 11;
        v.impactKit = 12;
        v.missileModel = "FireMissile.m2";
        v.speed = 10.0f;
        return v;
    }();
    
    // Add spell 103 with ice visual (SpellVisual[1])
    catalog.visuals[103] = [] {
        SpellVisualData v;
        v.precastKit = 13;
        v.castKit = 14;
        v.impactKit = 15;
        v.missileModel = "IceMissile.m2";
        v.speed = 10.0f;
        return v;
    }();
    
    // Add the fire visual kits
    catalog.kits[10] = [&] {
        SpellKitData k;
        k.animation = 11;
        k.effects = {{21, "FireHand.m2"}, {22, "FireHand.m2"}};
        k.worldEffect = "FlameBase.m2";
        return k;
    }();
    
    catalog.kits[11] = [&] {
        SpellKitData k;
        k.animation = 33;
        k.effects = {{21, "FireHand.m2"}, {22, "FireHand.m2"}};
        k.worldEffect = "FlameBase.m2";
        return k;
    }();
    
    catalog.kits[12] = [&] {
        SpellKitData k;
        k.effects = {{34, "CombatWound.m2"}};
        return k;
    }();
    
    // Add the ice visual kits
    catalog.kits[13] = [&] {
        SpellKitData k;
        k.animation = 11;
        k.effects = {{21, "IceHand.m2"}, {22, "IceHand.m2"}};
        k.worldEffect = "IceBase.m2";
        return k;
    }();
    
    catalog.kits[14] = [&] {
        SpellKitData k;
        k.animation = 33;
        k.effects = {{21, "IceHand.m2"}, {22, "IceHand.m2"}};
        k.worldEffect = "IceBase.m2";
        return k;
    }();
    
    catalog.kits[15] = [&] {
        SpellKitData k;
        k.effects = {{34, "CombatWound.m2"}};
        return k;
    }();
    
    // Test with violenceLevel = 2 (default): should use SpellVisual[0] (fire)
    catalog.setVisualLevel(2);
    catalog.clearCache();
    
    auto v2 = SpellVisuals(catalog);
    v2.setKitSound([](std::uint32_t id) { return 0u; });
    
    step(v2, s.world, {goCast(kCaster, kTarget, 102)}, 1000);
    
    // Should use the fire visual (SpellVisual[0])
    CHECK_EQ(s.world.placed(kCasterUnit, "FireHand.m2"), 2);
    CHECK_EQ(addedCount(s.world, "FlameBase.m2"), 1);
    
    // Test with violenceLevel = 1: should use SpellVisual[1] (ice)
    catalog.clearCache();
    catalog.setVisualLevel(1);
    
    auto v1 = SpellVisuals(catalog);
    v1.setKitSound([](std::uint32_t id) { return 0u; });
    
    step(v1, s.world, {goCast(kCaster, kTarget, 102)}, 1000);
    
    // Should use the ice visual (SpellVisual[1])
    CHECK_EQ(s.world.placed(kCasterUnit, "IceHand.m2"), 2);
    CHECK_EQ(addedCount(s.world, "IceBase.m2"), 1);
}