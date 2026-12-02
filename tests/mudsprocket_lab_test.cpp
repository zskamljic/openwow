// The goblin lab in Mudsprocket (Dustwallow Marsh), where Brogg stands (T-0475): walking in through its door, and
// what is drawn with the camera over its door frame. Checked against the original on 2026-11-18 (docs/re/collision.md
// "Wedged in a fall", docs/formats/wmo.md "What is drawn").

#include "mudsprocket_k1_frames.hpp"
#include "mudsprocket_live_frames.hpp"
#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/player.hpp"
#include "ow/world/scene_collision.hpp"
#include "ow/world/wmo_portals.hpp"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <limits>
#include <span>
#include <utility>
#include <vector>

using namespace ow::world;

namespace {

constexpr const char* kLab = R"(WORLD\WMO\KALIMDOR\BUILDINGS\GOBLINLAB\GOBLINLAB.WMO)";

// Kalimdor_37_40's MODF entry for the lab (unique id 1441549): position and rotation as the ADT stores them.
Placement labPlacement() {
    return placementToWorld({20243.689453125f, 36.70281982421875f, 21677.072265625f}, {0.0f, 177.5f, 0.0f});
}

} // namespace

TEST_CASE("mudsprocket lab: walking in up the steps lands on the door sill instead of hanging in the air" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto lab = loadWmoCollision(fs, kLab);
    REQUIRE(lab);
    const Placement at = labPlacement();
    const auto bytes = fs.read(ow::formats::adtPath("Kalimdor", 37, 40));
    REQUIRE(bytes);
    const auto adt = ow::formats::parseAdt(*bytes, false, 1);
    REQUIRE(adt);
    TerrainCollision terrain;
    terrain.addTile(37, 40, *adt);
    const PlayerController::CollisionFn collide = [&](const glm::dvec3& origin, const glm::vec3& lo,
                                                      const glm::vec3& hi, std::vector<CollisionTriangle>& out) {
        // The client's cache order: map objects, then the terrain (CMap_QueryCollision 0x007A5F20).
        collisionTriangles(*lab, at, origin, lo, hi, out);
        terrain.collisionTriangles(origin, lo, hi, out);
        return true;
    };
    // From the foot of the steps towards the door, the original's own walks (T-0600), each replayed from where it
    // stood with its own frames: before T-0475 about half of these starts hung airborne at (-4600.0, -3173.9, 38.4),
    // wedged between two steep faces of the sill; the original glides down the sill (in the air for 544 ms of its 60
    // fps walk from k = 0 and 1389 ms of its 30 fps walk from k = -2) and walks on into the lab. Ours, given its
    // frames, is where it was after every frame (to the bit, against the hook's hex traces; the checkpoints here are
    // printed to the millimetre) and is in the air exactly as long.
    const auto replay = [&](std::span<const int> frames, std::span<const ow::test::mudsprocketLive::Checkpoint> path,
                            const glm::dvec3& start, float facing,
                            std::size_t letGo = std::numeric_limits<std::size_t>::max()) {
        constexpr double kAlong = 0.002; // the trace's positions are printed to the millimetre
        PlayerController pc(start, facing);
        PlayerInput in;
        std::size_t next = 0;
        int airMs = 0;
        int longestAirMs = 0;
        for (std::size_t i = 0; i < frames.size(); ++i) {
            in.forward = i < letGo;
            pc.update(static_cast<float>(frames[i]) * 0.001f, in, collide);
            airMs = pc.airborne() ? airMs + frames[i] : 0;
            longestAirMs = std::max(longestAirMs, airMs);
            if (next < path.size() && std::cmp_equal(path[next].frame, i)) {
                CAPTURE(i);
                CHECK(glm::length(pc.position() - glm::dvec3(path[next].x, path[next].y, path[next].z)) < kAlong);
                ++next;
            }
        }
        return longestAirMs;
    };
    namespace live = ow::test::mudsprocketLive;
    CHECK(replay(live::kK0At60Ms, live::kK0At60Path, {-4590.1, -3168.6, 34.1237}, 3.5342917f) == 544);
    CHECK(replay(live::kKm2At30Ms, live::kKm2At30Path, {-4590.1, -3169.1, 34.1214}, 3.5342917f) == 1389);
    // From k = 1 at 200 fps (the teleport stood it at z 0x1.110026p+5, not the .go's 34.13): over the sill, a fall into
    // the lab whose collision cache comes back empty, and across its floor (docs/re/collision.md "The client's
    // arithmetic").
    replay(live::kK1At200Ms, live::kK1At200Path, {-4590.1, -3168.35, 0x1.110026p+5}, 3.53429f);
    // Letting go of forward while climbing into the lab's back wall (CMovement_RequestStop 0x0098C8D0): the climb ends
    // in a fall from rest, which keeps the forward motion until it lands (PendingStop), wedged in the corner, straight
    // down to the floor.
    replay(live::kK0ReleaseAt60Ms, live::kK0ReleaseAt60Path, {-4590.1, -3168.6, 34.1237}, 3.5342917f,
           live::kK0ReleaseAt60LetGo);
    // From k = 1 whether the walk gets in depends on the frames' milliseconds, in the original too: one live run at
    // 60 fps (2026-11-30) climbed to (-4592.423, -3169.312, 35.175) and stayed there, others walked in. Ours, given a
    // 60 fps run's frames (2026-12-01, T-0597; its exact start was not traced, its z was the teleport's 34.125),
    // follows it and ends where it did.
    {
        PlayerController pc({-4590.1, -3168.35, 0x1.110026p+5}, 3.53429f);
        PlayerInput in;
        in.forward = true;
        const auto& frames = ow::test::mudsprocketK1::kAt60Ms;
        const auto& path = ow::test::mudsprocketK1::kAt60Path;
        std::size_t next = 0;
        for (std::size_t i = 0; i < frames.size(); ++i) {
            pc.update(static_cast<float>(frames[i]) * 0.001f, in, collide);
            if (next < path.size() && std::cmp_equal(path[next].frame, i)) {
                CAPTURE(i);
                CHECK(glm::length(pc.position() - glm::dvec3(path[next].x, path[next].y, path[next].z)) < 0.5);
                ++next;
            }
        }
        const auto& end = path.back();
        CHECK(glm::length(pc.position() - glm::dvec3(end.x, end.y, end.z)) < 0.2);
    }
    // From k = 2 the original does not get in: walking on, it climbs the first step's riser to its step height and
    // stays there, Ascending its climb, for as long as the key is held (live, 2026-11-30, the hooked original at 250 ms
    // frames: CMovement_GroundStep ends every step at (-4592.490, -3169.090, 35.182), +0x44 0x84000001, climb start
    // 34.182). The client's ground step (T-0568) does the same.
    {
        const double y = -3168.6 + 0.5;
        const auto z0 = terrain.height(-4590.1, y);
        REQUIRE(z0);
        PlayerController pc({-4590.1, y, *z0}, glm::radians(202.5f));
        PlayerInput in;
        in.forward = true;
        for (int i = 0; i < 16; ++i) {
            pc.update(0.25f, in, collide);
        }
        CHECK_FALSE(pc.airborne());
        CHECK(glm::length(pc.position() - glm::dvec3(-4592.490, -3169.090, 35.182)) < 0.02);
    }
}

TEST_CASE("mudsprocket lab: over the door frame the camera is in the entrance, and the outside still shows" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto lab = loadWmoCollision(fs, kLab);
    REQUIRE(lab);
    REQUIRE(lab->groupSlot.size() == 3);
    const int entrance = lab->groupSlot[0]; // flags 0x2005: interior
    const int outside = lab->groupSlot[2];  // flags 0x9: exterior, with the steps
    REQUIRE(entrance >= 0);
    REQUIRE(outside >= 0);
    const Placement at = labPlacement();

    // openwow's camera with the player on the steps looking away from the lab: 0.3 yards over the frame's sloped outer
    // faces (MOPY 0x65 and 0x49, normal z 0.34), which the client's camera ray (0x007CB0C0, face mask 0x80) counts.
    const auto groups = cameraGroups(*lab, at, {-4600.476, -3170.251, 40.486}, 1760.0f);
    REQUIRE(groups);
    CHECK(groups->slots[0] == entrance);
    CHECK_FALSE(groups->exterior);
    CHECK(groups->drop == doctest::Approx(0.3).epsilon(0.1));

    // From inside, with no way out in view, the exterior group is drawn because its box overlaps the entrance's.
    std::vector<bool> drawn(lab->groups.size(), false);
    const auto& outer = lab->groups[static_cast<std::size_t>(outside)];
    CHECK_FALSE(exteriorDrawnFromInside(at, outer, false, *lab, at, drawn));
    drawn[static_cast<std::size_t>(entrance)] = true;
    CHECK(exteriorDrawnFromInside(at, outer, false, *lab, at, drawn));
    // Another placement's exterior group far away needs the way out.
    Placement far = at;
    far.position.x += 500.0;
    CHECK_FALSE(exteriorDrawnFromInside(far, outer, false, *lab, at, drawn));
    CHECK(exteriorDrawnFromInside(far, outer, true, *lab, at, drawn));
}
