#include "test_env.hpp"
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

#include "ow/app/online_helpers.hpp"
#include "ow/db/database.hpp"
#include "ow/net/chat.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/player.hpp"

#include <doctest/doctest.h>

namespace {

bool floorCollision(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                    std::vector<ow::world::CollisionTriangle>& out) {
    (void)origin;
    (void)lo;
    (void)hi;
    out.clear();
    ow::world::CollisionTriangle t;
    t.v[0] = {-10.0f, -10.0f, 0.0f};
    t.v[1] = {10.0f, -10.0f, 0.0f};
    t.v[2] = {0.0f, 10.0f, 0.0f};
    t.normal = glm::vec3(0.0f, 0.0f, 1.0f);
    out.push_back(t);
    return true;
}

} // namespace

TEST_CASE("app: gameobject state animations use the client's handler-state table") {
    namespace goa = ow::app::goAnim;
    // AnimationData.dbc, dumped from the original client's MPQs. The handler table at 0x00ADA938 is
    // indexed by the handler's +0x10, not by GAMEOBJECT_BYTES_1 byte 0 (T-0100).
    CHECK(goa::animationId(goa::kSpawned) == 145);       // Spawn
    CHECK(goa::animationId(goa::kClosedHandler) == 147); // Closed
    CHECK(goa::animationId(goa::kOpening) == goa::kOpen);
    CHECK(goa::animationId(goa::kOpenedHandler) == goa::kOpened);
    CHECK(goa::animationId(goa::kClosing) == goa::kClose);
    CHECK(goa::animationId(goa::kDestroying) == goa::kDestroy);
    CHECK(goa::animationId(goa::kDestroyedHandler) == goa::kDestroyed);
    CHECK(goa::animationId(goa::kRebuilding) == 152); // Rebuild
    // Sampled from OUR hooked original client's type handler at +0x10: state 1 -> Closed, 0 -> Open
    // during StormwindDoor.m2's 3000 ms Open, then Opened, 2 -> Destroyed.
    CHECK(goa::animationId(goa::oneShot(1)) == goa::kClose);
    CHECK(goa::animationId(goa::held(1)) == goa::kClosed);
    CHECK(goa::animationId(goa::oneShot(0)) == goa::kOpen);
    CHECK(goa::animationId(goa::held(0)) == goa::kOpened);
    CHECK(goa::animationId(goa::oneShot(2)) == goa::kDestroy);
    CHECK(goa::animationId(goa::held(2)) == goa::kDestroyed);
}

TEST_CASE("app: equipmentOf copies display ids and inventory types in order") {
    ow::net::CharacterInfo c{};
    c.equipment[0] = {.displayId = 123, .inventoryType = 1};
    c.equipment[1] = {.displayId = 0, .inventoryType = 0};
    c.equipment[10] = {.displayId = 45678, .inventoryType = 2};
    const auto e = ow::app::equipmentOf(c);
    CHECK(e.displayIds[0] == 123);
    CHECK(e.inventoryTypes[0] == 1);
    CHECK(e.displayIds[10] == 45678);
    CHECK(e.inventoryTypes[10] == 2);
    CHECK(e.displayIds[2] == 0);
}

TEST_CASE("app: appearanceOf copies race/gender/customisation") {
    ow::net::CharacterInfo c{};
    c.race = 1;
    c.gender = 0;
    c.skin = 5;
    c.face = 4;
    c.hairStyle = 3;
    c.hairColor = 2;
    c.facialHair = 6;
    const auto a = ow::app::appearanceOf(c);
    CHECK(a.race == 1);
    CHECK(a.gender == 0);
    CHECK(a.skin == 5);
    CHECK(a.face == 4);
    CHECK(a.hairStyle == 3);
    CHECK(a.hairColor == 2);
    CHECK(a.facialHair == 6);
}

TEST_CASE("app: moverState copies position and normalises orientation to [0, 2pi)") {
    constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
    ow::world::PlayerController const player({1.0, 2.0, 3.0}, -0.5f);
    const auto s = ow::app::moverState(player);
    CHECK(s.position.x == doctest::Approx(1.0f));
    CHECK(s.position.y == doctest::Approx(2.0f));
    CHECK(s.position.z == doctest::Approx(3.0f));
    CHECK(s.orientation == doctest::Approx(kTwoPi - 0.5f));

    ow::world::PlayerController const turned({}, kTwoPi + 1.0f);
    const auto t = ow::app::moverState(turned);
    CHECK(t.orientation == doctest::Approx(1.0f));
}

TEST_CASE("app: moverState copies the movement keys and flags") {
    ow::world::PlayerController player({});
    ow::world::PlayerInput input;
    input.forward = true;
    input.strafeRight = true;
    input.walk = true;
    player.update(0.1f, input, &floorCollision);
    const auto s = ow::app::moverState(player);
    CHECK(s.forward == true);
    CHECK(s.strafeRight == true);
    CHECK(s.walking == true);
    CHECK(s.backward == false);
    CHECK(s.turnLeft == false);
    CHECK(s.motionForward == true);
    CHECK(s.motionStrafeRight == true);
    CHECK(s.airborne == false);
    CHECK(s.swimming == false);
}

TEST_CASE("app: moverState reports a jump and its takeoff speed") {
    ow::world::PlayerController player({});
    ow::world::PlayerInput input;
    input.forward = true;
    input.jump = true;
    player.update(0.1f, input, &floorCollision);
    const auto s = ow::app::moverState(player);
    CHECK(s.airborne == true);
    CHECK(s.jumped == true);
    CHECK(s.takeoffSpeed > 0.0f);
}

TEST_CASE("app: mapDirectory reads Map.dbc and returns nullopt for a missing map" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    // The skip above keeps this off the run without client data, so the optional cannot be empty here.
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    if (const auto m = ow::app::mapDirectory(db, 0)) {
        CHECK_FALSE(m->empty());
    }
    CHECK_FALSE(ow::app::mapDirectory(db, 0xFFFFFFFFu).has_value());
}

TEST_CASE("app: raceLanguage reads ChrRaces.dbc's BaseLanguage: Common for a human, Orcish for an orc (T-0258)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    // The skip above keeps this off the run without client data, so the optional cannot be empty here.
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    CHECK(ow::app::raceLanguage(db, 1) == ow::net::language::kCommon); // Human
    CHECK(ow::app::raceLanguage(db, 2) == ow::net::language::kOrcish); // Orc
    CHECK(ow::app::raceLanguage(db, 6) == ow::net::language::kOrcish); // Tauren: the Horde's shared tongue too
    CHECK_FALSE(ow::app::raceLanguage(db, 0xFF).has_value());
}

TEST_CASE("app: emoteAnimationId reads Emotes.dbc's AnimId (T-0301)" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    // `owtool dbc dump Emotes`: row 1 ONESHOT_TALK(DNR) 60, row 2 ONESHOT_BOW 66 (AnimationData "EmoteTalk",
    // "EmoteBow").
    CHECK(ow::app::emoteAnimationId(db, 1) == 60u);
    CHECK(ow::app::emoteAnimationId(db, 2) == 66u);
    CHECK_FALSE(ow::app::emoteAnimationId(db, 0xFFFFFF).has_value());
}

TEST_CASE("app: emoteAnimation plays where the client's emote does (0x006CFE70, 0x0073AB90; T-0301)") {
    using ow::app::emoteAnimation;
    using ow::app::EmoteUnit;
    constexpr std::uint32_t kBow = 66;
    constexpr std::uint32_t kLand = 200;
    CHECK(emoteAnimation(kBow, EmoteUnit{}) == std::uint16_t{kBow});
    CHECK_FALSE(emoteAnimation(kBow, EmoteUnit{.standState = 3}).has_value());      // asleep
    CHECK(emoteAnimation(kBow, EmoteUnit{.standState = 1}) == std::uint16_t{kBow}); // sitting is fine
    CHECK_FALSE(emoteAnimation(kBow, EmoteUnit{.swimming = true}).has_value());
    CHECK_FALSE(emoteAnimation(kBow, EmoteUnit{.channelSpell = 5143}).has_value());
    CHECK_FALSE(emoteAnimation(kBow, EmoteUnit{.current = kBow}).has_value()); // already playing it
    CHECK_FALSE(emoteAnimation(506, EmoteUnit{}).has_value());                 // past AnimationData's rows
    CHECK(emoteAnimation(505, EmoteUnit{}) == std::uint16_t{505});
    // Fighting (UNIT_FLAG 0x800 or an attack target) lets only LiftOff and Land through.
    CHECK_FALSE(emoteAnimation(kBow, EmoteUnit{.unitFlags = 0x800}).has_value());
    CHECK_FALSE(emoteAnimation(kBow, EmoteUnit{.attacking = true}).has_value());
    CHECK(emoteAnimation(kLand, EmoteUnit{.attacking = true}) == std::uint16_t{kLand});
    CHECK(emoteAnimation(192, EmoteUnit{.unitFlags = 0x800}) == std::uint16_t{192});
    CHECK(emoteAnimation(kBow, EmoteUnit{.unitFlags = 0x80000}) ==
          std::uint16_t{kBow}); // UNIT_FLAG_IN_COMBAT is not it
}

TEST_CASE("app: --map takes a directory, a Map.dbc id or a map's English name (T-0145)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    const auto sameMap = [&](std::string_view value, std::string_view directory) {
        const auto resolved = ow::app::resolveMap(db, value);
        CHECK_MESSAGE(resolved.value_or("") == directory, value);
    };
    sameMap("Azeroth", "Azeroth");
    sameMap("azeroth", "Azeroth");
    sameMap("0", "Azeroth");
    sameMap("Eastern Kingdoms", "Azeroth");
    sameMap("1", "Kalimdor");
    sameMap("530", "Expansion01");
    sameMap("outland", "Expansion01");
    sameMap("571", "Northrend");
    const auto unknown = ow::app::resolveMap(db, "EasternKingdoms");
    REQUIRE_FALSE(unknown.has_value());
    CHECK(unknown.error().find("Kalimdor") != std::string::npos); // the list of directories
    CHECK_FALSE(ow::app::resolveMap(db, "99999").has_value());
    CHECK_FALSE(ow::app::resolveMap(db, "").has_value());
}

// orig: 0x004E3CD0's item loop; CCharacterComponent_WeaponAttachment 0x004EACD0 hangs slot 17 on hand point 2.
TEST_CASE("app: the character screen hides helm and cloak by flag, and only a hunter holds the ranged weapon") {
    using ow::world::EquipmentSlot;
    ow::net::CharacterInfo c{};
    const auto slot = [](EquipmentSlot s) { return std::to_underlying(s); };
    c.equipment[slot(EquipmentSlot::Head)] = {.displayId = 10, .inventoryType = 1};
    c.equipment[slot(EquipmentSlot::Back)] = {.displayId = 20, .inventoryType = 16};
    c.equipment[slot(EquipmentSlot::MainHand)] = {.displayId = 30, .inventoryType = 13};
    c.equipment[slot(EquipmentSlot::OffHand)] = {.displayId = 40, .inventoryType = 14};
    c.equipment[slot(EquipmentSlot::Ranged)] = {.displayId = 50, .inventoryType = 15};
    c.cls = 1;

    auto e = ow::app::characterSelectEquipment(c);
    CHECK(e.displayId(EquipmentSlot::Head) == 10);
    CHECK(e.displayId(EquipmentSlot::Back) == 20);
    CHECK(e.displayId(EquipmentSlot::MainHand) == 30);
    CHECK(e.displayId(EquipmentSlot::OffHand) == 40);
    CHECK(e.inventoryType(EquipmentSlot::OffHand) == 14);
    CHECK(e.displayId(EquipmentSlot::Ranged) == 0);

    c.flags = 0x400 | 0x800;
    c.cls = 3;
    e = ow::app::characterSelectEquipment(c);
    CHECK(e.displayId(EquipmentSlot::Head) == 0);
    CHECK(e.displayId(EquipmentSlot::Back) == 0);
    CHECK(e.displayId(EquipmentSlot::MainHand) == 0);
    CHECK(e.displayId(EquipmentSlot::OffHand) == 50);
    CHECK(e.inventoryType(EquipmentSlot::OffHand) == 15);
    CHECK(e.displayId(EquipmentSlot::Ranged) == 0);
    CHECK(e.bagDisplayIds == std::array<std::uint32_t, 4>{0, 0, 0, 0});

    c.equipment[19] = {.displayId = 60, .inventoryType = 18};
    c.equipment[22] = {.displayId = 70, .inventoryType = 18};
    e = ow::app::characterSelectEquipment(c);
    CHECK(e.bagDisplayIds == std::array<std::uint32_t, 4>{60, 0, 0, 70}); // slots 19..22
}

// orig: 0x004E3CD0's pet scale. CreatureDisplayInfo 4449 (the imp: model 371 at scale 1, display scale 0.5);
// CreatureFamily 23 Imp (0.5 at 1 .. 0.5 at 60), 1 Wolf (0.7 at 1 .. 1.0 at 60): 0.7 + 0.3 * 9 / 59 at level 10.
TEST_CASE("app: the character screen's pet is scaled by its display, or its family at its level" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    ow::net::CharacterInfo c{};
    CHECK_FALSE(ow::app::characterSelectPetScale(db, c).has_value()); // no pet
    c.petDisplayId = 4449;
    c.petFamily = 0; // no family row: the display's scale times its model's
    CHECK(ow::app::characterSelectPetScale(db, c).value_or(0.0f) == doctest::Approx(0.5f));
    c.petFamily = 23;
    c.petLevel = 1;
    CHECK(ow::app::characterSelectPetScale(db, c).value_or(0.0f) == doctest::Approx(0.5f));
    c.petFamily = 1;
    c.petLevel = 10;
    CHECK(ow::app::characterSelectPetScale(db, c).value_or(0.0f) == doctest::Approx(0.7f + (0.3f * 9.0f / 59.0f)));
    c.petLevel = 80; // held to the family's top level
    CHECK(ow::app::characterSelectPetScale(db, c).value_or(0.0f) == doctest::Approx(1.0f));
    c.petDisplayId = 0xFFFFFF; // no display row: no pet
    CHECK_FALSE(ow::app::characterSelectPetScale(db, c).has_value());
}
