// The camera's WMO groups and the portal walk (T-0221; docs/formats/wmo.md#portals).

#include "ow/vfs/filesystem.hpp"
#include "ow/world/wmo_portals.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <optional>

using namespace ow::world;

namespace {

constexpr const char* kAbbey = R"(World\wmo\Azeroth\Buildings\NSabbey\NSabbey.wmo)";

// A camera at `eye` looking at `target`, built the way Camera::viewProjection builds it (camera-relative, Vulkan's
// depth 0..1 and y down).
PortalCamera looking(const glm::dvec3& eye, const glm::dvec3& target) {
    const glm::vec3 dir = glm::normalize(glm::vec3(target - eye));
    glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), 16.0f / 9.0f, 0.2f, 1000.0f);
    proj[1][1] *= -1.0f;
    return {.eye = eye, .viewProj = proj * glm::lookAtRH(glm::vec3(0.0f), dir, glm::vec3(0.0f, 0.0f, 1.0f))};
}

// One square portal in the plane y = 0 (x, z in -1..1), between group 0 (y > 0, side +1) and group 1.
WmoCollision twoRooms(std::uint32_t secondFlags) {
    WmoCollision w;
    w.groups.resize(2);
    w.groups[0].flags = 0x2000;
    w.groups[0].portalStart = 0;
    w.groups[0].portalCount = 1;
    w.groups[1].flags = secondFlags;
    w.groups[1].portalStart = 1;
    w.groups[1].portalCount = 1;
    w.groupSlot = {0, 1};
    w.groupFile = {0, 1};
    w.portalVertices = {{-1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 1.0f}};
    w.portals = {{.startVertex = 0, .vertexCount = 4, .plane = {0.0f, 1.0f, 0.0f, 0.0f}}};
    w.portalRefs = {{.portal = 0, .group = 1, .side = 1}, {.portal = 0, .group = 0, .side = -1}};
    return w;
}

} // namespace

TEST_CASE("wmo portals: a portal's screen rectangle, all of it, or nothing behind the camera") {
    const auto w = twoRooms(0x2000);
    const Placement at;
    // Straight in front, 5 yards off: a box around the middle of the screen.
    const auto ahead = portalRect(w, at, looking({0.0, 5.0, 0.0}, {0.0, 0.0, 0.0}), w.portals[0]);
    REQUIRE(ahead.has_value());
    const NdcRect r = ahead.value_or(NdcRect());
    CHECK(r.minX < 0.0f);
    CHECK(r.maxX > 0.0f);
    CHECK(r.maxX - r.minX < 1.0f);
    CHECK(r.minY == doctest::Approx(-r.maxY));
    // Behind the camera: nothing of it is in view.
    CHECK_FALSE(portalRect(w, at, looking({0.0, 5.0, 0.0}, {0.0, 10.0, 0.0}), w.portals[0]).has_value());
    // Standing in it (within 0.01 of the plane, over the polygon): the whole screen (0x007A7210).
    const auto in = portalRect(w, at, looking({0.0, 0.005, 0.0}, {0.0, 10.0, 0.0}), w.portals[0]).value_or(NdcRect());
    CHECK(in.minX == -1.0f);
    CHECK(in.maxY == 1.0f);
}

TEST_CASE("wmo portals: a walk goes through a portal in view, and only from the side it faces") {
    const Placement at;
    const auto rooms = twoRooms(0x2000);
    PortalVisibility seen;
    walkPortals(rooms, at, looking({0.0, 5.0, 0.0}, {0.0, 0.0, 0.0}), 0, NdcRect(), true, seen);
    REQUIRE(seen.visible.size() == 2);
    CHECK(seen.visible[0]);
    CHECK(seen.visible[1]);
    CHECK_FALSE(seen.exteriorSeen);
    // The group the camera starts in keeps the whole screen; the one beyond the portal inherits its clipped rect,
    // which the client uses to cull entities linked to that group (0x00799B70).
    REQUIRE(seen.rects.size() == 2);
    CHECK(seen.rects[0].minX == -1.0f);
    CHECK(seen.rects[1].maxX < 1.0f);

    // Looking away: the portal is not in view.
    PortalVisibility away;
    walkPortals(rooms, at, looking({0.0, 5.0, 0.0}, {0.0, 10.0, 0.0}), 0, NdcRect(), true, away);
    CHECK_FALSE(away.visible[1]);

    // From inside, an exterior room is noted and not walked into; from outside the walk goes in.
    const auto outside = twoRooms(0x8);
    PortalVisibility fromInside;
    walkPortals(outside, at, looking({0.0, 5.0, 0.0}, {0.0, 0.0, 0.0}), 0, NdcRect(), true, fromInside);
    CHECK(fromInside.exteriorSeen);
    CHECK_FALSE(fromInside.visible[1]);
    PortalVisibility fromOutside;
    walkPortals(outside, at, looking({0.0, -5.0, 0.0}, {0.0, 0.0, 0.0}), 1, NdcRect(), false, fromOutside);
    CHECK(fromOutside.visible[1]);
    CHECK(fromOutside.visible[0]);
    // The wrong side of the portal leads nowhere: from y < 0 group 0's reference faces away.
    PortalVisibility wrongSide;
    walkPortals(rooms, at, looking({0.0, -5.0, 0.0}, {0.0, 0.0, 0.0}), 0, NdcRect(), true, wrongSide);
    CHECK_FALSE(wrongSide.visible[1]);
}

TEST_CASE("wmo portals: linked entities are culled by the portal rectangle (T-0278)") {
    const auto cam = looking({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0});
    const NdcRect rect{.minX = -0.2f, .minY = -0.2f, .maxX = 0.2f, .maxY = 0.2f};
    CHECK(ndcRectIntersectsSphere(rect, cam.viewProj, cam.eye, {2.0, 0.0, 0.0}, 0.1));
    CHECK_FALSE(ndcRectIntersectsSphere(rect, cam.viewProj, cam.eye, {2.0, 0.0, 0.5}, 0.1));
    // A radius reaching just inside the rectangle still draws the entity (the client's sphere test).
    CHECK(ndcRectIntersectsSphere(rect, cam.viewProj, cam.eye, {2.0, 0.0, 0.25}, 0.1));
    CHECK_FALSE(ndcRectIntersectsSphere(rect, cam.viewProj, cam.eye, {-2.0, 0.0, 0.0}, 0.1));
    CHECK(ndcRectIntersectsSphere(rect, cam.viewProj, cam.eye, {2.0, 0.0, 0.0}, 10.0));

    // An undrawn group queues no entity even though its unused rect slot is the full screen; a drawn one uses its
    // stored rect.
    PortalVisibility seen;
    seen.visible.resize(2, false);
    seen.visible[1] = true;
    seen.rects.resize(2, NdcRect{});
    seen.rects[1] = rect;
    CHECK_FALSE(portalRectsAllowEntity(seen.visible, seen.rects, 0, cam.viewProj, cam.eye, {2.0, 0.0, 0.0}, 0.1));
    CHECK(portalRectsAllowEntity(seen.visible, seen.rects, 1, cam.viewProj, cam.eye, {2.0, 0.0, 0.0}, 0.1));
    CHECK_FALSE(portalRectsAllowEntity(seen.visible, seen.rects, 1, cam.viewProj, cam.eye, {2.0, 0.0, 0.5}, 0.1));

    const MapEntityLink link{.wmo = 42, .group = 3};
    const glm::dvec3 centre{2.0, 0.0, 0.0};
    CHECK(mapEntityVisible(std::nullopt, nullptr, centre, 0.1));
    CHECK(mapEntityVisible(link, nullptr, centre, 0.1));
    const MapEntityFilter rejects = [](const MapEntityLink& l, const glm::dvec3&, double) { return l.wmo != 42; };
    const MapEntityFilter accepts = [](const MapEntityLink& l, const glm::dvec3&, double) {
        return l.wmo == 42 && l.group == 3;
    };
    CHECK_FALSE(mapEntityVisible(link, &rejects, centre, 0.1));
    CHECK(mapEntityVisible(link, &accepts, centre, 0.1));
}

TEST_CASE("wmo portals: the camera's groups in Northshire Abbey, and what it sees from them" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const auto loaded = loadWmoCollision(fs, kAbbey);
    REQUIRE(loaded.has_value());
    const auto& abbey = *loaded;
    const Placement at;
    constexpr float kRay = 1760.0f;

    // The side room, group 3 (interior, 0x2805), and the nave, group 0 (0x2A05).
    const glm::dvec3 sideRoom{-20.0, 21.75, 9.9};
    const auto side = cameraGroups(abbey, at, sideRoom, kRay).value_or(WmoCameraGroups{});
    CHECK(side.slots[0] == abbey.groupSlot[3]);
    CHECK_FALSE(side.exterior);
    const auto nave = cameraGroups(abbey, at, {-8.45, 9.95, 14.2}, kRay).value_or(WmoCameraGroups{});
    CHECK(nave.slots[0] == abbey.groupSlot[0]);
    CHECK(nave.drop > 0.0f);
    // Above the roof the ray first hits the exterior roof (group 5, 0x209): outside.
    const auto roof = cameraGroups(abbey, at, {-9.85, 11.65, 80.0}, kRay).value_or(WmoCameraGroups{});
    CHECK(roof.slots[0] >= 0);
    CHECK(roof.exterior);
    // The terrain closer than any floor (maxDrop) or far away: not in it.
    CHECK_FALSE(cameraGroups(abbey, at, sideRoom, 0.5f).has_value());
    CHECK_FALSE(cameraGroups(abbey, at, {300.0, 0.0, 0.0}, kRay).has_value());

    // Group 3's portal to an exterior group: looking at it from the side room, the outside is in view; looking the
    // other way it isn't.
    const auto& group3 = abbey.groups[static_cast<std::size_t>(abbey.groupSlot[3])];
    std::optional<glm::dvec3> wayOut;
    for (std::size_t i = group3.portalStart; i < std::size_t{group3.portalStart} + group3.portalCount; ++i) {
        const auto& ref = abbey.portalRefs[i];
        const auto& other = abbey.groups[static_cast<std::size_t>(abbey.groupSlot[ref.group])];
        if ((other.flags & 0x8) == 0) {
            continue;
        }
        const auto& portal = abbey.portals[ref.portal];
        glm::dvec3 centre{0.0};
        for (std::size_t v = portal.startVertex; v < std::size_t{portal.startVertex} + portal.vertexCount; ++v) {
            const auto& p = abbey.portalVertices[v];
            centre += glm::dvec3(p[0], p[1], p[2]) / static_cast<double>(portal.vertexCount);
        }
        wayOut = centre;
    }
    REQUIRE(wayOut.has_value());
    const glm::dvec3 out = wayOut.value_or(glm::dvec3{0.0});
    PortalVisibility toward;
    walkPortals(abbey, at, looking(sideRoom, out), side.slots[0], NdcRect(), true, toward);
    CHECK(toward.exteriorSeen);
    PortalVisibility away;
    walkPortals(abbey, at, looking(sideRoom, sideRoom * 2.0 - out), side.slots[0], NdcRect(), true, away);
    CHECK_FALSE(away.exteriorSeen);
}

TEST_CASE("wmo portals: a 0x80 liquid cell is cut by the portals into groups with liquid of their own") {
    // Group 0 (y > 0) has a 2x1 grid of cells from (-4.17, -2) - the second row straddles the portal at y = 0 - and
    // group 1 a grid across the portal too.
    const auto w = twoRooms(0x2000);
    ow::formats::WmoLiquid mine;
    mine.xTiles = 1;
    mine.yTiles = 2;
    mine.xVerts = 2;
    mine.yVerts = 3;
    mine.corner = {-1.0f, -2.0f, 0.0f};
    mine.tiles = {0x80, 0x00}; // water; the first cell is to be cut
    ow::formats::WmoLiquid theirs = mine;
    theirs.tiles = {0x00, 0x00};
    const std::array<const ow::formats::WmoLiquid*, 2> liquidOf{&mine, &theirs};
    const auto clips = liquidCellClips(w, 0, mine, liquidOf);
    REQUIRE(clips.size() == 1);
    CHECK(clips[0].cell == 0);
    REQUIRE(clips[0].planes.size() == 1);
    // Group 0 lies on the plane's positive side (MOPR side +1): the kept half is y >= 0.
    CHECK(clips[0].planes[0] == glm::vec4(0.0f, 1.0f, 0.0f, 0.0f));
    // Group 1 sees the same portal from the other side.
    theirs.tiles = {0x80, 0x00};
    const auto other = liquidCellClips(w, 1, theirs, liquidOf);
    REQUIRE(other.size() == 1);
    CHECK(other[0].planes[0] == glm::vec4(0.0f, -1.0f, 0.0f, 0.0f));
    // Without liquid beyond the portal nothing cuts it.
    const std::array<const ow::formats::WmoLiquid*, 2> alone{&mine, nullptr};
    const auto whole = liquidCellClips(w, 0, mine, alone);
    REQUIRE(whole.size() == 1);
    CHECK(whole[0].planes.empty());
}
