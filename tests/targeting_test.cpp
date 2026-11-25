#include "session_fixture.hpp"
#include "test_env.hpp"

#include "ow/app/targeting.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <numbers>
#include <set>
#include <vector>

using namespace ow::app;

TEST_CASE("targeting: faction template reaction (orig 0x00715440)") {
    // Groups: 1 players, 2 alliance, 4 horde, 8 monsters.
    FactionTemplateInfo const human{.faction = 1, .factionGroup = 3, .friendGroup = 2, .enemyGroup = 12};
    FactionTemplateInfo const orc{.faction = 2, .factionGroup = 5, .friendGroup = 4, .enemyGroup = 10};
    FactionTemplateInfo const monster{.faction = 14, .factionGroup = 8, .enemyGroup = 1};
    FactionTemplateInfo const critter{.faction = 31};
    FactionTemplateInfo const grudge{.faction = 40, .flags = 0x1000};
    CHECK(factionReaction(human, orc) == kReactionHostile);
    CHECK(factionReaction(orc, human) == kReactionHostile);
    CHECK(factionReaction(human, human) == kReactionFriendly);
    CHECK(factionReaction(monster, human) == kReactionHostile);
    CHECK(factionReaction(critter, human) == kReactionNeutral);
    CHECK(factionReaction(grudge, human) == kReactionHostile); // 0x1000: hostile unless befriended

    // Named factions beat neutrality, and the enemy list is checked before the friend groups.
    FactionTemplateInfo const guard{.faction = 11, .enemies = {2, 0, 0, 0}, .friends = {1, 0, 0, 0}};
    CHECK(factionReaction(guard, orc) == kReactionHostile);
    CHECK(factionReaction(guard, human) == kReactionFriendly);
    // The friend test runs both ways: the other side naming us is enough.
    FactionTemplateInfo const fan{.faction = 50, .friends = {11, 0, 0, 0}};
    CHECK(factionReaction(critter, fan) == kReactionNeutral);
    CHECK(factionReaction(guard, fan) == kReactionFriendly);
    // A 0 ends a list: entries after it are not read.
    FactionTemplateInfo const cut{.faction = 60, .enemies = {0, 2, 0, 0}};
    CHECK(factionReaction(cut, orc) == kReactionNeutral);

    Factions factions;
    factions.add(1, human);
    factions.add(2, orc);
    factions.add(16, monster);
    CHECK(factions.reaction(1, 2) == kReactionHostile);
    CHECK(factions.reaction(1, 999) == kReactionNeutral); // unknown templates are neutral

    // A forced reaction (SMSG_SET_FORCED_REACTIONS) wins over the template test from our side, as in
    // the client (0x007251C0's player branch, then 0x005D06A0): the table is keyed by Faction id, so
    // the orc's faction 2 is forced friendly and the critter's faction 31 forced hostile.
    const std::vector<ow::net::ForcedReaction> forced{{.faction = 2, .reaction = 4}, {.faction = 31, .reaction = 1}};
    factions.setForcedReactions(forced);
    CHECK(factions.forcedReactionCount() == 2);
    CHECK(factions.reactionFromPlayer(1, 2) == kReactionFriendly); // forced, not the template's 1
    CHECK(factions.reactionFromPlayer(1, 16) == kReactionHostile); // no entry for faction 14
    CHECK(factions.reactionFromPlayer(1, 1) == kReactionFriendly); // our own faction: the template test
    CHECK(factions.reaction(1, 2) == kReactionHostile);            // the general test ignores it
    // The whole table is replaced by the next packet; an empty one clears it.
    factions.setForcedReactions({});
    CHECK(factions.forcedReactionCount() == 0);
    CHECK(factions.reactionFromPlayer(1, 2) == kReactionHostile);
}

TEST_CASE("targeting: FactionTemplate.dbc reactions" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const auto factions = Factions::load(db);
    // A human player (template 1) looking at: an orc player (2), a monster (16, faction 14), a kobold
    // (25: group "monsters", no enemies of its own), a neutral creature (15, faction 7), a friendly
    // one (35, faction 31).
    CHECK(factions.reaction(1, 2) == kReactionHostile);
    CHECK(factions.reaction(1, 1) == kReactionFriendly);
    CHECK(factions.reaction(1, 16) == kReactionHostile);
    CHECK(factions.reaction(1, 25) == kReactionHostile);
    CHECK(factions.reaction(25, 1) == kReactionNeutral); // the kobold's own side would say neutral
    CHECK(factions.reaction(1, 15) == kReactionNeutral);
    CHECK(factions.reaction(1, 35) == kReactionFriendly);
}

TEST_CASE("targeting: player reactions use forced, at-war and reputation ranks" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    auto factions = Factions::load(db);

    std::optional<std::uint32_t> templateId;
    std::optional<std::uint32_t> reputationIndex;
    for (const auto row : db.table<ow::db::schema::FactionTemplate>()->get()) {
        if (row.getUInt32(ow::db::schema::FactionTemplate::kFaction) == 469) {
            templateId = row.getUInt32(ow::db::schema::FactionTemplate::kId);
            break;
        }
    }
    for (const auto row : db.table<ow::db::schema::Faction>()->get()) {
        if (row.getUInt32(ow::db::schema::Faction::kId) == 469) {
            reputationIndex = static_cast<std::uint32_t>(row.getInt32(ow::db::schema::Faction::kReputationIndex));
            break;
        }
    }
    REQUIRE(templateId.has_value());
    REQUIRE(reputationIndex.has_value());

    ow::test::SessionFixture fixture;
    auto& session = fixture.session();
    session.setReputationBaseLookup(
        [index = *reputationIndex](std::uint32_t i, std::uint8_t, std::uint8_t) -> std::optional<std::int32_t> {
            return i == index ? std::optional<std::int32_t>(0) : std::nullopt;
        });
    session.setGameUiInWorld();
    const auto sendStanding = [&](std::uint8_t flags, std::int32_t standing) {
        ow::core::ByteWriter w;
        w.put(std::uint32_t{ow::net::kFactionCount});
        for (std::uint32_t i = 0; i < ow::net::kFactionCount; ++i) {
            w.put(static_cast<std::uint8_t>(i == *reputationIndex ? flags : 0))
                .put(std::int32_t{i == *reputationIndex ? standing : 0});
        }
        fixture.deliver(ow::net::opcode::SMSG_INITIALIZE_FACTIONS, std::move(w).data());
    };

    // A faction with standings reacts friendly by rank when we look at it, and at its rank when it looks at us.
    sendStanding(0, 4000);
    CHECK(factions.reactionFromPlayer(1, *templateId, session) == kReactionFriendly);
    CHECK(factions.reactionToPlayer(*templateId, 1, session) == 4);
    // At war overrides friendliness from our side (0x007251C0), but not the rank ReactionByTemplate returns.
    sendStanding(0x2, 4000);
    CHECK(factions.reactionFromPlayer(1, *templateId, session) == kReactionUnfriendly);
    CHECK(factions.reactionToPlayer(*templateId, 1, session) == 4);
    // A forced reaction by the other unit's Faction.dbc id wins on both paths.
    const std::vector<ow::net::ForcedReaction> forced{{.faction = 469, .reaction = 7}};
    factions.setForcedReactions(forced);
    CHECK(factions.reactionFromPlayer(1, *templateId, session) == 7);
    CHECK(factions.reactionToPlayer(*templateId, 1, session) == 7);
}

TEST_CASE("targeting: Tab reach and order (orig 0x00524440, 0x005131D0)") {
    const glm::vec3 me(0.0f);
    const float north = 0.0f; // facing +x
    // Ahead within 41 yards, behind within 10 only.
    CHECK(tabCandidate(1, me, north, {40.0f, 0.0f, 0.0f}));
    CHECK_FALSE(tabCandidate(1, me, north, {42.0f, 0.0f, 0.0f}));
    CHECK(tabCandidate(1, me, north, {-9.0f, 0.0f, 0.0f}));
    CHECK_FALSE(tabCandidate(1, me, north, {-11.0f, 0.0f, 0.0f}));
    // The cone is +-30 degrees, measured either side of the facing (the wrap at 2pi).
    const auto at = [](float degrees, float distance) {
        const float a = glm::radians(degrees);
        return glm::vec3(std::cos(a) * distance, std::sin(a) * distance, 0.0f);
    };
    CHECK(ow::test::requireValue(tabCandidate(1, me, north, at(29.0f, 30.0f))).inFront);
    CHECK(ow::test::requireValue(tabCandidate(1, me, north, at(-29.0f, 30.0f))).inFront);
    CHECK_FALSE(tabCandidate(1, me, north, at(31.0f, 30.0f)));
    CHECK_FALSE(ow::test::requireValue(tabCandidate(1, me, north, at(31.0f, 5.0f))).inFront);
    // Facing west (pi/2): the cone turns with us.
    CHECK(ow::test::requireValue(tabCandidate(1, me, std::numbers::pi_v<float> / 2, {0.0f, 30.0f, 0.0f})).inFront);
    // 3D distance; straight above is a quarter turn off our facing (0x004F5130), so not in front.
    CHECK_FALSE(tabCandidate(1, me, north, {0.0f, 0.0f, 11.0f}));
    CHECK_FALSE(ow::test::requireValue(tabCandidate(1, me, north, {0.0f, 0.0f, 9.0f})).inFront);
    CHECK(ow::test::requireValue(tabCandidate(1, me, north, {30.0f, 0.0f, 20.0f})).inFront);
    CHECK(angleTo(me, {-5.0f, 0.0f, 0.0f}) == doctest::Approx(std::numbers::pi));
    CHECK(angleTo(me, {0.0f, -5.0f, 0.0f}) == doctest::Approx(1.5 * std::numbers::pi));

    std::vector<TabCandidate> list = {
        {.guid = 1, .distanceSq = 400.0f, .inFront = true},
        {.guid = 2, .distanceSq = 25.0f, .inFront = false},
        {.guid = 3, .distanceSq = 100.0f, .inFront = true},
        {.guid = 4, .distanceSq = 4.0f, .inFront = false},
    };
    sortTabCandidates(list);
    CHECK(list[0].guid == 3); // in front first, nearest first
    CHECK(list[1].guid == 1);
    CHECK(list[2].guid == 4);
    CHECK(list[3].guid == 2);
}

TEST_CASE("targeting: the Tab cycle (orig 0x00524FC0)") {
    std::vector<TabCandidate> world = {
        {.guid = 10, .distanceSq = 100.0f, .inFront = true},
        {.guid = 20, .distanceSq = 200.0f, .inFront = true},
        {.guid = 30, .distanceSq = 300.0f, .inFront = true},
    };
    int collected = 0;
    const auto collect = [&] {
        ++collected;
        return world;
    };
    std::set<std::uint64_t> gone;
    const auto valid = [&](std::uint64_t guid) { return !gone.contains(guid); };

    TabTargeting tab;
    std::uint64_t target = 0;
    std::uint32_t now = 1000;
    const auto press = [&](bool reverse = false) {
        if (const auto next = tab.next(reverse, now, target, collect, valid)) {
            target = *next;
        }
        return target;
    };
    CHECK(press() == 10); // the first press builds the list and takes its head
    now += 100;
    CHECK(press() == 20);
    now += 100;
    CHECK(press() == 30);
    now += 100;
    CHECK(press() == 10); // wrapped within a second of building: the same list
    CHECK(collected == 1);
    now += 100;
    CHECK(press(true) == 30); // Shift-Tab walks back

    // A unit that became invalid is skipped.
    gone.insert(10);
    now += 100;
    CHECK(press() == 20);
    gone.clear();

    // Wrapping more than a second after building looks again.
    now += 1500;
    CHECK(press() == 30);
    now += 100;
    world = {{.guid = 40, .distanceSq = 50.0f, .inFront = true}, {.guid = 30, .distanceSq = 300.0f, .inFront = true}};
    CHECK(press() == 40);
    CHECK(collected == 2);

    // After three seconds without a press the list is rebuilt from scratch.
    now += 3000;
    world = {{.guid = 50, .distanceSq = 10.0f, .inFront = true}};
    CHECK(press() == 50);
    CHECK(collected == 3);

    // Nothing in reach: the target stays.
    now += 5000;
    world.clear();
    CHECK(press() == 50);

    // TargetNearest* shares the cycle but a mode change rebuilds its list (g_tabMode, 0x00524FC0).
    now += 100;
    world = {{.guid = 60, .distanceSq = 1.0f, .inFront = true}};
    const int before = collected;
    const auto modePress = [&](int mode) {
        if (const auto next = tab.next(false, now, target, collect, valid, mode)) {
            target = *next;
        }
        return target;
    };
    CHECK(modePress(3) == 60);
    CHECK(collected == before + 1);
    now += 100;
    CHECK(modePress(3) == 60); // the same mode keeps the list
    CHECK(collected == before + 1);
}

TEST_CASE("targeting: clicking a unit's box and projecting names") {
    ow::world::Camera camera;
    camera.position = {0.0, 0.0, 0.0};
    camera.yaw = 0.0f; // looking north (+x)
    constexpr float kW = 1280;
    constexpr float kH = 720;

    // The frame's centre looks straight ahead; a point ahead lands there.
    const Ray centre = screenRay(camera, kW / 2, kH / 2, kW, kH);
    CHECK(centre.direction.x == doctest::Approx(1.0));
    CHECK(centre.direction.y == doctest::Approx(0.0).epsilon(1e-5));
    const auto onScreen = projectToScreen(camera, {10.0, 0.0, 0.0}, kW, kH);
    REQUIRE(onScreen);
    CHECK(onScreen->x == doctest::Approx(kW / 2));
    CHECK(onScreen->y == doctest::Approx(kH / 2));
    // West (+y) is on the left, up is up (y grows downwards on screen).
    CHECK(ow::test::requireValue(projectToScreen(camera, {10.0, 2.0, 0.0}, kW, kH)).x < kW / 2);
    CHECK(ow::test::requireValue(projectToScreen(camera, {10.0, 0.0, 2.0}, kW, kH)).y < kH / 2);
    CHECK_FALSE(projectToScreen(camera, {-10.0, 0.0, 0.0}, kW, kH));
    // A ray through a projected point goes back through it.
    const auto p = projectToScreen(camera, {20.0, -3.0, 1.5}, kW, kH);
    const auto point = ow::test::requireValue(p);
    const Ray back = screenRay(camera, point.x, point.y, kW, kH);
    const glm::dvec3 hit = back.origin + back.direction * (20.0 - back.origin.x) / back.direction.x;
    CHECK(hit.y == doctest::Approx(-3.0).epsilon(1e-3));
    CHECK(hit.z == doctest::Approx(1.5).epsilon(1e-3));

    // A 1x1x2 box 10 yards ahead, scaled twice and turned a quarter.
    ow::world::UnitBounds box;
    box.position = {10.0, 0.0, -1.0};
    box.axes = glm::mat3_cast(glm::angleAxis(std::numbers::pi_v<float> / 2, glm::vec3(0, 0, 1))) * 2.0f;
    box.min = {-0.5f, -0.25f, 0.0f};
    box.max = {0.5f, 0.25f, 2.0f};
    // Turned, its 0.25 half-depth points along x: the front face is at 10 - 0.5.
    const auto d = rayBoxDistance(centre, box);
    REQUIRE(d);
    CHECK(ow::test::requireValue(d) == doctest::Approx(9.5 - centre.origin.x).epsilon(1e-4));
    CHECK_FALSE(rayBoxDistance(screenRay(camera, 0, 0, kW, kH), box));
    CHECK_FALSE(rayBoxDistance(Ray{{20.0, 0.0, 0.0}, {1.0, 0.0, 0.0}}, box)); // behind the ray
    const glm::dvec3 top = boundsTop(box);
    CHECK(top.x == doctest::Approx(10.0));
    CHECK(top.z == doctest::Approx(3.0)); // scaled: 2 x 2 above the feet at -1
}

// Faction.dbc's base reputations as 0x005D2BC0 picks them. Expected values decoded separately (Python struct over
// AzerothCore's extracted Faction.dbc): Stormwind (index 19) pairs race 0x44C/0x2B2/0x1 with bases 3100/-42000/4000,
// Orgrimmar (14) race 0xA0/0x44D/0x2/0x210 with 3100/-42000/4000/500, Undercity (17) 0xA2/0x44D/0x10/0x200 with
// 500/-42000/4000/3100.
TEST_CASE("targeting: Faction.dbc base reputations by race" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    constexpr std::uint8_t kHuman = 1;
    constexpr std::uint8_t kOrc = 2;
    constexpr std::uint8_t kNightElf = 4;
    constexpr std::uint8_t kUndead = 5;
    constexpr std::uint8_t kBloodElf = 10;
    constexpr std::uint8_t kWarrior = 1;
    CHECK(reputationBase(db, 19, kHuman, kWarrior) == 4000);            // the third pair, mask 0x1
    CHECK(reputationBase(db, 19, kNightElf, kWarrior) == 3100);         // the first, 0x44C has bit 0x8
    CHECK(reputationBase(db, 19, kOrc, kWarrior) == -42000);            // the second, 0x2B2 has bit 0x2
    CHECK(reputationBase(db, 14, kUndead, kWarrior) == 500);            // only the fourth, 0x210, has bit 0x10
    CHECK(reputationBase(db, 17, kBloodElf, kWarrior) == 3100);         // only the fourth, 0x200
    CHECK_FALSE(reputationBase(db, 127, kHuman, kWarrior).has_value()); // no row has index 127
}
