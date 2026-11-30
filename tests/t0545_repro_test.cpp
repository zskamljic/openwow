// T-0545: a running jump at Northshire Abbey's graveyard must land where the original's does.
// The samples below come from captures/2026-11-25-092930.owpk: MSG_MOVE_JUMP at 1578.132 from
// (-8927.53, -192.48, 80.53), FALL_LAND at 1578.939 at (-8922.41, -194.96, 80.65), then heartbeats
// at 1579.436 / 1579.951 and STOP at 1580.190 at (-8922.37, -194.96, 80.65). There is no
// MSG_MOVE_FALL_RESET in the arc. The original releases forward 1.25 s after landing; holding it
// for longer is outside the capture and is not asserted here.
#include "test_env.hpp"

#include "ow/formats/adt.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/player.hpp"
#include "ow/world/scene_collision.hpp"

#include <doctest/doctest.h>

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace ow::world;

namespace {

auto makeCollide(const ow::vfs::FileSystem& fs) {
    struct Doodad {
        M2Collision collision;
        glm::dvec3 position;
        glm::mat3 rotationScale;
    };
    struct Scene {
        TerrainCollision terrain;
        std::vector<std::pair<WmoCollision, Placement>> wmos;
        std::vector<Doodad> m2s;
    };
    const auto scene = std::make_shared<Scene>();
    std::unordered_map<std::string, WmoCollision> wmoCache;
    std::unordered_map<std::string, M2Collision> m2Cache;
    for (int tx = 31; tx <= 33; ++tx) {
        for (int ty = 47; ty <= 49; ++ty) {
            const auto bytes = fs.read(ow::formats::adtPath("Azeroth", tx, ty));
            if (!bytes) {
                continue;
            }
            auto adt = ow::formats::parseAdt(*bytes, false, 1);
            if (!adt) {
                continue;
            }
            scene->terrain.addTile(tx, ty, *adt);
            for (const auto& w : adt->wmos) {
                if (w.model.empty()) {
                    continue;
                }
                auto it = wmoCache.find(w.model);
                if (it == wmoCache.end()) {
                    auto c = loadWmoCollision(fs, w.model);
                    if (!c) {
                        continue;
                    }
                    it = wmoCache.emplace(w.model, std::move(*c)).first;
                }
                scene->wmos.emplace_back(it->second, placementToWorld(w.position, w.rotation));
            }
            for (const auto& d : adt->doodads) {
                if (d.model.empty()) {
                    continue;
                }
                auto it = m2Cache.find(d.model);
                if (it == m2Cache.end()) {
                    auto c = loadM2Collision(fs, d.model);
                    if (!c) {
                        continue;
                    }
                    it = m2Cache.emplace(d.model, std::move(*c)).first;
                }
                const auto at = placementToWorld(d.position, d.rotation);
                scene->m2s.push_back({
                    .collision = it->second,
                    .position = at.position,
                    .rotationScale = at.rotation * glm::mat3(d.scale),
                });
            }
        }
    }
    return [scene](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                   std::vector<CollisionTriangle>& out) {
        scene->terrain.collisionTriangles(origin, lo, hi, out);
        for (const auto& [w, at] : scene->wmos) {
            collisionTriangles(w, at, origin, lo, hi, out);
        }
        for (const auto& m : scene->m2s) {
            collisionTriangles(m.collision, m.position, m.rotationScale, origin, lo, hi, out);
        }
        return true;
    };
}

void near(glm::dvec3 actual, glm::dvec3 expected, double xy, double z) {
    CHECK(std::abs(actual.x - expected.x) < xy);
    CHECK(std::abs(actual.y - expected.y) < xy);
    CHECK(std::abs(actual.z - expected.z) < z);
}

} // namespace

TEST_CASE("player: the graveyard running jump lands on the original's ground (T-0545)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto collide = makeCollide(fs);

    PlayerController pc({-8927.53, -192.48, 80.53}, 5.829f);
    PlayerInput in;
    in.forward = true;
    in.jump = true;
    bool landed = false;
    for (int i = 0; i < 120; ++i) {
        pc.update(1.0f / 60.0f, in, collide);
        in.jump = false;
        if (i > 5 && !pc.airborne()) {
            landed = true;
            break;
        }
    }
    REQUIRE(landed);
    near(pc.position(), {-8922.41, -194.96, 80.65}, 0.12, 0.08);
    CHECK_FALSE(pc.moveState().fallReset); // no FALL_RESET anywhere in the original's arc

    // MSG_MOVE_HEARTBEAT at 1579.436 (0.497 s after the land) and the STOP at 1580.190 (1.251 s).
    for (int i = 0; i < 30; ++i) {
        pc.update(1.0f / 60.0f, in, collide);
    }
    near(pc.position(), {-8922.40, -194.96, 80.65}, 0.12, 0.08);
    for (int i = 0; i < 15; ++i) {
        pc.update(1.0f / 60.0f, in, collide);
    }
    near(pc.position(), {-8922.37, -194.96, 80.65}, 0.20, 0.08);
    CHECK_FALSE(pc.airborne());
}
