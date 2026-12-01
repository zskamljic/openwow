// The goblin lab in Mudsprocket (Dustwallow Marsh), where Brogg stands (T-0475): walking in through its door, and
// what is drawn with the camera over its door frame. Checked against the original on 2026-11-18 (docs/re/collision.md
// "Wedged in a fall", docs/formats/wmo.md "What is drawn").

#include "mudsprocket_k1_frames.hpp"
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
        terrain.collisionTriangles(origin, lo, hi, out);
        collisionTriangles(*lab, at, origin, lo, hi, out);
        return true;
    };
    // From the foot of the steps towards the door (orientation 202.5 degrees), the original's walk. Before T-0475 about
    // half of these starts hung airborne at (-4600.0, -3173.9, 38.4), wedged between two steep faces of the sill; the
    // original lands there (MSG_MOVE_FALL_LAND at -4599.94, -3173.19, 38.30) and walks on, down to the floor (34.81 at
    // x -4616.8).
    for (const float fps : {30.0f, 60.0f, 144.0f}) {
        // further left the walk goes under the porch; k = 1 and 2 stop on the first step (below)
        for (int k = -4; k <= 0; ++k) {
            CAPTURE(fps);
            CAPTURE(k);
            const double y = -3168.6 + (0.25 * k);
            const auto z0 = terrain.height(-4590.1, y);
            REQUIRE(z0);
            PlayerController pc({-4590.1, y, *z0}, glm::radians(202.5f));
            PlayerInput in;
            in.forward = true;
            int air = 0;
            int longest = 0;
            bool inside = false; // on the floor past the door
            for (int i = 0; i < static_cast<int>(6.0f * fps); ++i) {
                pc.update(1.0f / fps, in, collide);
                air = pc.airborne() ? air + 1 : 0;
                longest = std::max(longest, air);
                const auto p = pc.position();
                inside = inside || (!pc.airborne() && p.x < -4614.0 && p.z > 34.7 && p.z < 35.0);
            }
            CHECK(static_cast<float>(longest) / fps < 1.0f);
            CHECK(inside);
        }
    }
    // From k = 1 whether the walk gets in depends on the frames' milliseconds, in the original too: one live run at
    // 60 fps (2026-11-30) climbed to (-4592.423, -3169.312, 35.175) and stayed there, two others (2026-12-01, at 200
    // and 60 fps) walked in. Ours, given each run's own frames (whole milliseconds, as CMovement_ExecuteMove steps),
    // follows its path and ends where it did. (Ours at constant 18 ms frames stays where the 2026-11-30 run did.)
    const auto replay = [&](std::span<const int> frames, std::span<const ow::test::mudsprocketK1::Checkpoint> path) {
        const double y = -3168.6 + 0.25;
        const auto z0 = terrain.height(-4590.1, y);
        REQUIRE(z0);
        PlayerController pc({-4590.1, y, *z0}, glm::radians(202.5f));
        PlayerInput in;
        in.forward = true;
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
    };
    replay(ow::test::mudsprocketK1::kAt200Ms, ow::test::mudsprocketK1::kAt200Path);
    replay(ow::test::mudsprocketK1::kAt60Ms, ow::test::mudsprocketK1::kAt60Path);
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
