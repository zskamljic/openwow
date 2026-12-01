// TransportPath and TransportAnimation: the client's transport motion (docs/re/transports.md).

#include "ow/vfs/filesystem.hpp"
#include "ow/world/transport_motion.hpp"

#include "test_env.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <doctest/doctest.h>
#include <initializer_list>
#include <numbers>
#include <span>
#include <vector>

using ow::world::CatmullRomSpline;
using ow::world::TransportAnimation;
using ow::world::TransportPath;
using ow::world::TransportPathNode;

namespace {

// Evenly spaced points on the x axis: a catmull-rom through them is the straight line, its spans 10 long.
std::vector<TransportPathNode> straightNodes(int count, std::uint32_t map = 0) {
    std::vector<TransportPathNode> nodes;
    nodes.reserve(count);
    for (int i = 0; i < count; ++i) {
        nodes.push_back({.map = map, .position = {10.0f * static_cast<float>(i), 0.0f, 0.0f}});
    }
    return nodes;
}

} // namespace

TEST_CASE("transport: catmull-rom spline through evenly spaced points is the line") {
    CatmullRomSpline s;
    s.setPoints({{0, 0, 0}, {10, 0, 0}, {20, 0, 0}, {30, 0, 0}, {40, 0, 0}});
    // Spans run from point 1 to point 3: 20 yards.
    CHECK(s.length() == doctest::Approx(20.0f));
    CHECK(s.nodeDistance(0) == 0.0f);
    CHECK(s.nodeDistance(1) == 0.0f);
    CHECK(s.nodeDistance(2) == doctest::Approx(10.0f));
    CHECK(s.nodeDistance(3) == doctest::Approx(20.0f));
    auto const mid = ow::test::requireValue(s.evaluate(0.25f));
    CHECK(mid.position.x == doctest::Approx(15.0f));
    CHECK(mid.direction.x == doctest::Approx(1.0f));
    auto const end = ow::test::requireValue(s.evaluate(2.0f)); // clamped
    CHECK(end.position.x == doctest::Approx(30.0f));

    CatmullRomSpline small;
    small.setPoints({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}});
    CHECK(small.length() == 0.0f);
    CHECK_FALSE(small.evaluate(0.5f).has_value());
}

TEST_CASE("transport: a path without stops runs at full speed, facing back along it") {
    const auto nodes = straightNodes(6); // spans from x 10 to x 40: 30 yards
    TransportPath path(nodes, 10.0f, 1.0f);
    REQUIRE(path.segments().size() == 1);
    CHECK(path.period() == 3000); // 30 yards at 10 yd/s
    auto const p = ow::test::requireValue(path.at(1500));
    CHECK(p.position.x == doctest::Approx(25.0f));
    CHECK(p.animation == TransportPath::kAnimMove);
    CHECK(std::abs(p.facing) == doctest::Approx(std::numbers::pi_v<float>));
    // Wrapped by the period.
    CHECK(ow::test::requireValue(path.at(4500)).position.x == doctest::Approx(25.0f));
}

TEST_CASE("transport: a stop slows the path into it, waits, and speeds it up out of it") {
    // Points at x 0..100 step 10; spans from x 10 to x 90 (80 yards). A stop at point 5 (x 50, 40
    // yards in) for 2 s. Speed 10, acceleration 5: ramps take 2 s over 10 yards.
    auto nodes = straightNodes(11);
    nodes[5].flags = ow::world::kTransportNodeStop;
    nodes[5].delaySeconds = 2;
    TransportPath path(nodes, 10.0f, 5.0f);
    REQUIRE(path.segments().size() == 1);
    const auto& seg = path.segments()[0];
    REQUIRE(seg.stops.size() == 2);
    // Into the stop: 30 yards cruising (3 s) and 10 slowing (2 s).
    CHECK(seg.stops[0].time == 5000);
    CHECK(seg.stops[0].distance == doctest::Approx(40.0f));
    CHECK(seg.stops[0].delay == 2000);
    // Out of it: 10 yards speeding up (2 s), 30 cruising (3 s), after the 2 s wait.
    CHECK(seg.stops[1].time == 12000);
    CHECK(path.period() == 12000);

    auto const cruising = ow::test::requireValue(path.at(1000));
    CHECK(cruising.animation == TransportPath::kAnimMove);
    CHECK(cruising.position.x == doctest::Approx(20.0f));
    auto const slowing = ow::test::requireValue(path.at(4000)); // 1 s into the slowdown: 10 - 2.5 = 7.5 yards
    CHECK(slowing.animation == TransportPath::kAnimDecelerate);
    CHECK(slowing.position.x == doctest::Approx(10.0f + 30.0f + 7.5f).epsilon(0.001));
    auto const waiting = ow::test::requireValue(path.at(6000));
    CHECK(waiting.animation == TransportPath::kAnimStand);
    CHECK(waiting.position.x == doctest::Approx(50.0f).epsilon(0.001));
    auto const starting = ow::test::requireValue(path.at(8000)); // 1 s out: 2.5 yards
    CHECK(starting.animation == TransportPath::kAnimAccelerate);
    CHECK(starting.position.x == doctest::Approx(52.5f).epsilon(0.001));
}

// A stoppable transport (gameobject data8), on the path above: period 12000, the stop at 5000 left at 7000.
TEST_CASE("transport: a stoppable transport follows the server's progress and halts at the stop") {
    auto nodes = straightNodes(11);
    nodes[5].flags = ow::world::kTransportNodeStop;
    nodes[5].delaySeconds = 2;
    TransportPath path(nodes, 10.0f, 5.0f);
    REQUIRE(path.period() == 12000);

    // 0x007F8120: the progress puts the clock's time at that fraction of the period.
    path.followProgress(100000, 0.25f);
    CHECK(path.localTime(100000) == 3000);
    CHECK(path.localTime(101000) == 4000);

    // 0x007F80A0 (dynamic flag 0x10): halts at once at the departure of the stop ahead, so at the stop.
    path.stopNow(100000);
    CHECK(path.stopped());
    CHECK(path.localTime(100000) == 7000);
    CHECK(path.localTime(150000) == 7000);
    const auto halted = ow::test::requireValue(path.at(150000));
    CHECK(halted.position.x == doctest::Approx(50.0f).epsilon(0.001));
    CHECK(halted.speed == 0.0f);
}

TEST_CASE("transport: a stop asked for latches when the path reaches it, and going on resumes from it") {
    auto nodes = straightNodes(11);
    nodes[5].flags = ow::world::kTransportNodeStop;
    nodes[5].delaySeconds = 2;
    TransportPath path(nodes, 10.0f, 5.0f);

    // 0x007F8000 with the request set: the stop time is the next stop's departure; nothing halts yet.
    path.requestStop(1000, true);
    CHECK_FALSE(path.stopped());
    // TransportPath_WrapTime with a window of 0 halts only at exactly that time.
    path.latchStop(6999, 0);
    CHECK_FALSE(path.stopped());
    path.latchStop(7000, 0);
    CHECK(path.stopped());
    CHECK(path.localTime(9000) == 7000);
    // The same request again changes nothing.
    path.requestStop(9000, true);
    CHECK(path.stopped());

    // Cleared while halted: the clock is moved so now is the departure.
    path.requestStop(9000, false);
    CHECK_FALSE(path.stopped());
    CHECK(path.localTime(9000) == 7000);
    CHECK(path.localTime(10000) == 8000);

    // Past the path's last stop, the next one is the first stop of the next lap.
    path.requestStop(10000, true);    // local 8000
    path.latchStop(10000 + 11000, 0); // local 7000 again
    CHECK(path.stopped());
}

TEST_CASE("transport: a new map or a teleport node starts a new segment") {
    auto nodes = straightNodes(5, 0);
    auto other = straightNodes(5, 1);
    nodes.insert(nodes.end(), other.begin(), other.end());
    TransportPath path(nodes, 10.0f, 1.0f);
    REQUIRE(path.segments().size() == 2);
    CHECK(path.segments()[0].end == 2000);
    CHECK(path.segments()[1].start == 2000);
    CHECK(path.period() == 4000);
    CHECK(ow::test::requireValue(path.at(3000)).map == 1);

    auto teleporting = straightNodes(10);
    teleporting[4].flags = ow::world::kTransportNodeTeleport;
    CHECK(TransportPath(teleporting, 10.0f, 1.0f).segments().size() == 2);

    // The server's period replaces the computed one.
    path.setPeriod(5000);
    CHECK(path.period() == 5000);
    CHECK(path.segments()[1].end == 5000);
}

TEST_CASE("transport: elevator keyframes interpolate and turn by the parent rotation") {
    TransportAnimation anim(
        {
            {.time = 0, .offset = {0, 0, 0}, .sequence = 0},
            {.time = 1000, .offset = {0, 0, 10}, .sequence = 1},
            {.time = 3000, .offset = {10, 0, 10}, .sequence = 2},
        },
        {});
    CHECK(anim.period() == 3000);
    CHECK(anim.loopTime(4500, 0, 0) == 1500);
    const glm::quat none(1, 0, 0, 0);
    auto const up = anim.at(500, none);
    CHECK(up.offset.z == doctest::Approx(5.0f));
    CHECK(up.sequence == 0);
    CHECK_FALSE(up.rotation.has_value());
    auto const across = anim.at(2000, none);
    CHECK(across.offset.x == doctest::Approx(5.0f));
    CHECK(across.sequence == 1);
    // A quarter turn about z sends +x to +y.
    const glm::quat quarter = glm::angleAxis(std::numbers::pi_v<float> / 2, glm::vec3(0, 0, 1));
    auto const turned = anim.at(2000, quarter);
    CHECK(turned.offset.x == doctest::Approx(0.0f).epsilon(0.0001));
    CHECK(turned.offset.y == doctest::Approx(5.0f));
}

namespace {

// A four-leg animation: 0..2000 out, 2000..4000 back. A level of 2000 makes it stop-driven.
TransportAnimation stopElevator() {
    return TransportAnimation(
        {
            {.time = 0, .offset = {0, 0, 0}, .sequence = 0},
            {.time = 1000, .offset = {0, 0, 10}, .sequence = 1},
            {.time = 2000, .offset = {0, 0, 20}, .sequence = 2},
            {.time = 3000, .offset = {0, 0, 10}, .sequence = 1},
            {.time = 4000, .offset = {0, 0, 0}, .sequence = 0},
        },
        {});
}

} // namespace

TEST_CASE("transport: a stop-driven elevator starts from the server's progress") {
    TransportAnimation anim = stopElevator();
    REQUIRE(anim.period() == 4000);
    constexpr std::uint32_t kLevel = 2000;

    // 0x007105D0: state 1's leg is 4000-2000 = 2000 ms. Progress 65535 puts the clock at that leg's
    // end, which 0x00710640 reports as key 0; it waits there until the state changes.
    anim.initStop(10000, 1, kLevel, 65535);
    CHECK(anim.stopState().state == 1);
    CHECK(anim.stopState().base == 8000);
    CHECK(anim.stopState().resume == 0);
    CHECK(anim.loopTime(10000, 1, kLevel) == 0);
    CHECK(anim.loopTime(11000, 1, kLevel) == 0);

    // Half progress starts half way through that leg, the animation's second half: key 3000 travelling
    // to 4000, which wraps to 0.
    anim.initStop(10000, 1, kLevel, 32768);
    CHECK(anim.stopState().base == 9000);
    CHECK(anim.loopTime(10000, 1, kLevel) == 3000);
    CHECK(anim.loopTime(10500, 1, kLevel) == 3500);
    CHECK(anim.loopTime(11000, 1, kLevel) == 0);

    // State 0 waits at the stop: a new clock with no progress stays there once the level is reached.
    anim.initStop(10000, 0, kLevel, 0);
    CHECK(anim.stopState().base == 10000);
    CHECK(anim.loopTime(10000, 0, kLevel) == 0);
    CHECK(anim.loopTime(11000, 0, kLevel) == 1000);
    CHECK(anim.loopTime(12500, 0, kLevel) == kLevel);
}

TEST_CASE("transport: a state change early in a leg reverses the time already travelled") {
    TransportAnimation anim = stopElevator();
    constexpr std::uint32_t kLevel = 2000;
    anim.initStop(10000, 0, kLevel, 0);
    CHECK(anim.loopTime(11000, 0, kLevel) == 1000); // half of the state-0 leg

    // 0x00710820/0x00710780: ratio 0.5 < 0.95, so the clock restarts at 11000 with a 1000 ms resume.
    // The state stored for the clock stays 0, and 0x00710640 counts back down from the resume.
    CHECK(anim.poseTime(11000, 1, kLevel) == 1000);
    CHECK(anim.stopState().state == 0);
    CHECK(anim.stopState().resume == 1000);
    CHECK(anim.poseTime(11100, 1, kLevel) == 900);

    // 0x0070DA40: reaching 0 ends the change at the near end, where state 1 then waits.
    CHECK(anim.poseTime(12000, 1, kLevel) == 0);
    CHECK(anim.stopState().state == 1);
    CHECK(anim.stopState().resume == 0);
    CHECK(anim.stopState().base == 10000);
    CHECK(anim.loopTime(12100, 1, kLevel) == 0);
}

TEST_CASE("transport: a state change late in a leg starts the new state's leg now") {
    TransportAnimation anim = stopElevator();
    constexpr std::uint32_t kLevel = 2000;
    anim.initStop(10000, 0, kLevel, 0);

    // Ratio 0.95 at 19000: 0x00A0FF44's threshold, so the clock keeps no resume and stores state 1.
    CHECK(anim.poseTime(11900, 1, kLevel) == 2000);
    CHECK(anim.stopState().state == 1);
    CHECK(anim.stopState().resume == 0);
    CHECK(anim.loopTime(12000, 1, kLevel) == 2100);
}

// The server's create blocks for the ships and zeppelins in our captures (`owtool pkt gameobjects`
// on captures/2026-10-1x..2026-11-10, AzerothCore) and their gameobject data from the query responses
// (data0 path, data1 speed, data2 acceleration). AzerothCore builds its transport paths from the same
// TaxiPathNode rows with its own code - a second implementation - and moves the object on its update
// tick, so its position can lag ours by a tick (up to 3 yards at 30 yd/s); its periods
// (GAMEOBJECT_LEVEL) differ from the client's sums by its own rounding, under 0.3%. Each ship's
// samples are mid-route: at a map change the server sends the create at its segment's first point,
// and our segment boundary is a few ms away from its (checked below).
// One route disagrees by more: the Undercity - Vengeance Landing zeppelin (path 737), short and curved
// in three dimensions, where the zeppelin never reaches full speed. AzerothCore's map change comes
// 320 ms before the client's and its position lags 4.8 yards at 211554 ms. T-0356 sampled the original
// client's own path evaluation on that route: it agrees with ours, so the wide yards/boundary bounds
// below are AzerothCore's error (3-chord spans and its own leg timing), not ours. The client's samples
// are asserted exactly in the separate path-737 test below.
namespace {

struct ShipSample {
    std::uint32_t time = 0;
    glm::vec3 position{0.0f};
};
struct Ship {
    std::uint32_t entry = 0, path = 0, speed = 0, level = 0;
    std::vector<ShipSample> samples;
    std::uint32_t mapChange = 0; // the time of a create at a segment's first point, if any
    float yards = 3.0f;          // how far the server's position may be from ours
    double boundaryMs = 50.0;    // and its map change from ours
};

Ship ship(std::uint32_t entry, std::uint32_t path, std::uint32_t speed, std::uint32_t level, std::uint32_t time,
          glm::vec3 position) {
    return Ship{
        .entry = entry,
        .path = path,
        .speed = speed,
        .level = level,
        .samples = {ShipSample{.time = time, .position = position}},
    };
}

void checkShip(const ow::db::DbcStore<ow::db::schema::TaxiPathNode>& nodes, const Ship& ship) {
    CAPTURE(ship.entry);
    const auto rows = ow::world::transportPathNodes(nodes, ship.path);
    REQUIRE_FALSE(rows.empty());
    TransportPath path(rows, static_cast<float>(ship.speed), 1.0f); // every data2 is 1
    const double drift = std::abs(static_cast<double>(path.period()) - ship.level) / ship.level;
    CHECK(drift < 0.005);
    path.setPeriod(ship.level);
    for (const ShipSample& sample : ship.samples) {
        CAPTURE(sample.time);
        const auto pose = ow::test::requireValue(path.at(sample.time));
        CHECK(glm::length(pose.position - sample.position) < ship.yards);
    }
    if (ship.mapChange != 0) {
        REQUIRE(path.segments().size() == 2);
        const double boundary = path.segments()[1].start;
        CHECK(std::abs(boundary - ship.mapChange) < ship.boundaryMs);
    }
}

} // namespace

TEST_CASE("transport: the client's paths match the server's ships and zeppelins" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto data = fs.read("DBFilesClient\\TaxiPathNode.dbc");
    REQUIRE(data.has_value());
    ow::db::DbcStore<ow::db::schema::TaxiPathNode> nodes;
    REQUIRE(nodes.load(std::move(*data)).has_value());

    const std::vector<Ship> ships{
        ship(164871, 302, 30, 239262, 701836, {2119.9f, 286.1f, 115.7f}),
        ship(175080, 285, 30, 248842, 746533, {-12442.8f, 685.7f, 59.3f}),
        ship(176231, 292, 30, 230246, 701836, {-4081.9f, -602.4f, 0.0f}),
        ship(176310, 967, 30, 234433, 703307, {-9020.9f, 1430.2f, 0.0f}),
        ship(176495, 301, 30, 314929, 51138, {-12406.9f, 211.8f, 49.7f}),
        ship(181056, 436, 1, 1204730, 51138, {3133.0f, -3433.7f, 231.9f}),
        ship(181688, 964, 15, 445052, 51138, {-3712.7f, -569.5f, 0.0f}),
        Ship{
            .entry = 181689,
            .path = 737,
            .speed = 30,
            .level = 214543,
            .samples =
                {
                    {.time = 109052, .position = {2217.4f, 478.3f, 117.9f}},
                    {.time = 211554, .position = {2114.5f, 495.8f, 114.9f}},
                    {.time = 1700010, .position = {2009.3f, 369.2f, 94.4f}},
                },
            .mapChange = 103290,
            .yards = 5.0f,       // path 737, see above
            .boundaryMs = 330.0, // path 737, see above
        },
        ship(190536, 965, 21, 271819, 51138, {-8288.8f, 1424.7f, 0.0f}),
        Ship{
            .entry = 20808,
            .path = 241,
            .speed = 30,
            .level = 231110,
            .samples =
                {
                    {.time = 128168, .position = {-14340.1f, 630.8f, 0.0f}},
                    {.time = 220830, .position = {-14091.2f, 622.9f, 0.0f}},
                    {.time = 455145, .position = {-14058.3f, 682.3f, 0.0f}},
                },
            .mapChange = 115558,
        },
    };
    for (const Ship& s : ships) {
        checkShip(nodes, s);
    }
}

namespace {

// Every entry's keys start at 0 and rise; returns how many keys there were.
std::size_t checkKeyOrder(const ow::db::DbcStore<ow::db::schema::TransportAnimation>& translation,
                          const ow::db::DbcStore<ow::db::schema::TransportRotation>& rotation,
                          std::span<const std::uint32_t> entries) {
    std::size_t keys = 0;
    for (const std::uint32_t entry : entries) {
        CAPTURE(entry);
        const TransportAnimation a = ow::world::transportAnimation(translation, rotation, entry);
        const auto t = a.translation();
        REQUIRE_FALSE(t.empty());
        CHECK(t.front().time == 0);
        for (std::size_t i = 1; i < t.size(); ++i) {
            CHECK(t[i].time > t[i - 1].time);
        }
        keys += t.size();
    }
    return keys;
}

} // namespace

// TransportAnimation's keys are searched from the first one, the client from the one it used last:
// the same answer as long as every entry's keys start at 0 and rise, which this checks for all of
// them. Undercity's elevators (entries 20649..20657, sent with GAMEOBJECT_LEVEL 0: the looping
// mode) run between the city's two floors: 20649 stands at z 14.7 in the server's create block, and
// the server places the other cars at the floors, z 55.4 at the top and -40.7..-40.8 at the bottom
// (captures/2026-11-10-095148.owpk).
TEST_CASE("transport: elevator keyframes in the client data" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto anim = fs.read("DBFilesClient\\TransportAnimation.dbc");
    auto rot = fs.read("DBFilesClient\\TransportRotation.dbc");
    REQUIRE(anim.has_value());
    REQUIRE(rot.has_value());
    ow::db::DbcStore<ow::db::schema::TransportAnimation> translation;
    ow::db::DbcStore<ow::db::schema::TransportRotation> rotation;
    REQUIRE(translation.load(std::move(*anim)).has_value());
    REQUIRE(rotation.load(std::move(*rot)).has_value());

    std::vector<std::uint32_t> entries;
    entries.reserve(translation.size());
    for (const auto r : translation) {
        entries.push_back(r.getUInt32(ow::db::schema::TransportAnimation::kTransport));
    }
    entries.erase(std::ranges::unique(entries).begin(), entries.end());
    CHECK(entries.size() == 82);
    CHECK(checkKeyOrder(translation, rotation, entries) == translation.size()); // every row in one run

    const TransportAnimation lift = ow::world::transportAnimation(translation, rotation, 20649);
    REQUIRE(lift.translation().size() >= 2);
    const glm::quat none(1, 0, 0, 0);
    float lowest = 0.0f;
    float highest = 0.0f;
    for (std::uint32_t ms = 0; ms < lift.period(); ms += 100) {
        const float z = lift.at(ms, none).offset.z;
        lowest = std::min(lowest, z);
        highest = std::max(highest, z);
    }
    constexpr float kBaseZ = 14.7f;
    CHECK(kBaseZ + highest == doctest::Approx(55.4f).epsilon(0.01));
    CHECK(kBaseZ + lowest == doctest::Approx(-40.8f).epsilon(0.01));

    // Ulduar's Tram (194675) is the one transport in the server data that is created with a level:
    // its spawn guid 34057 sends state 1, time 0, level 66000 and dynamic 0xffff0000 (our capture
    // /tmp/opencode/t0360/tram.owpk, map 603). Its animation is 128333 ms long, 66000 of which is
    // the stop; the far end of the leg is at local time 66000.
    TransportAnimation tram = ow::world::transportAnimation(translation, rotation, 194675);
    REQUIRE(tram.period() == 128333);
    tram.initStop(0, 1, 66000, 65535);
    CHECK(tram.stopState().base == 0u - (128333u - 66000u));
    CHECK(tram.loopTime(0, 1, 66000) == 0);
    CHECK(tram.loopTime(33000, 1, 66000) == 0); // waiting at the near end
    // Activating it changes the state to 0, which starts the 66000 ms leg to the far end.
    CHECK(tram.poseTime(0, 0, 66000) == 0);
    CHECK(tram.stopState().state == 0);
    CHECK(tram.loopTime(33000, 0, 66000) == 33000);
    CHECK(tram.loopTime(66000, 0, 66000) == 66000);
    const glm::quat none2(1, 0, 0, 0);
    CHECK(tram.at(0, none2).offset.y == doctest::Approx(0.0f));
    CHECK(tram.at(66000, none2).offset.y == doctest::Approx(2294.1997f));
}

// T-0356: the original client's own path poses, read from its TransportPath object with the
// `OWGOAT <guid> <time>` hook command (entry 181689 guid 0x1fc000000000000b, entry 176231 guid 4).
// These are not AzerothCore create blocks: the server's 320 ms/4.8 yd deviation on path 737 is its own
// leg timing and 3-chord spans, so the loose bounds in the ship list above describe the server, not us.
TEST_CASE("transport: path poses match the original client" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto data = fs.read("DBFilesClient\\TaxiPathNode.dbc");
    REQUIRE(data.has_value());
    ow::db::DbcStore<ow::db::schema::TaxiPathNode> nodes;
    REQUIRE(nodes.load(std::move(*data)).has_value());

    struct OriginalSample {
        std::uint32_t time;
        glm::vec3 position;
    };
    const auto checkSamples = [](const TransportPath& path, std::initializer_list<OriginalSample> samples,
                                 float yards) {
        for (const OriginalSample& sample : samples) {
            CAPTURE(sample.time);
            const auto pose = ow::test::requireValue(path.at(sample.time));
            CHECK(glm::length(pose.position - sample.position) < yards);
        }
    };

    TransportPath zeppelin(ow::world::transportPathNodes(nodes, 737), 30.0f, 1.0f);
    zeppelin.setPeriod(214543);
    // OWGOAT at 103600 reports map 571; at 103610 it reports map 0 and the first point of the second
    // segment. The server creates the map-0 object at 103290 instead.
    REQUIRE(zeppelin.segments().size() == 2);
    CHECK(zeppelin.segments()[1].start == 103610);
    CHECK(ow::test::requireValue(zeppelin.at(103600)).map == 571);
    CHECK(ow::test::requireValue(zeppelin.at(103610)).map == 0);
    checkSamples(zeppelin,
                 {
                     {.time = 103610, .position = {2306.9377f, 554.0907f, 134.0596f}},
                     {.time = 109052, .position = {2218.4438f, 479.0909f, 118.2234f}},
                     {.time = 211554, .position = {2110.5178f, 493.1816f, 114.0481f}},
                     // 1700010 wraps by the 214543 ms period.
                     {.time = 1700010, .position = {2009.9175f, 369.0672f, 94.4157f}},
                 },
                 0.02f);

    // Without its TransportPhysics row (the rock test below has it): x/y from the spline agree to 0.001 yd, z
    // is off by the wave, up to its 0.5 yd amplitude.
    TransportPath ship(ow::world::transportPathNodes(nodes, 292), 30.0f, 1.0f);
    ship.setPeriod(230246);
    checkSamples(ship,
                 {
                     {.time = 0, .position = {-4199.9365f, -372.2995f, 0.0f}},
                     {.time = 100000, .position = {-3864.7949f, -560.4156f, -0.0599f}},
                     {.time = 200000, .position = {-4016.3899f, -4740.5884f, -0.0252f}},
                     {.time = 701836, .position = {-4079.7993f, -603.2003f, -0.2617f}},
                 },
                 0.3f);
}

// T-0360: the TransportPhysics rock. `OWGOAT 0x1fc0000000000004 <t>` on the original client (entry 176231, path
// 292, data5 = row 1), every 6577 ms from 13 across the 230246 ms period: segment 0 on map 0, then map 1, with
// the Menethil and Theramore stops. rotX is Evaluate's ninth argument (our roll), rotY the tenth (our pitch); the
// hook printed them as "pitch" and "roll" when these were taken, fixed since.
TEST_CASE("transport: the ship's rock matches the original client" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto nodeData = fs.read("DBFilesClient\\TaxiPathNode.dbc");
    REQUIRE(nodeData.has_value());
    ow::db::DbcStore<ow::db::schema::TaxiPathNode> nodes;
    REQUIRE(nodes.load(std::move(*nodeData)).has_value());
    auto physicsData = fs.read("DBFilesClient\\TransportPhysics.dbc");
    REQUIRE(physicsData.has_value());
    ow::db::DbcStore<ow::db::schema::TransportPhysics> physics;
    REQUIRE(physics.load(std::move(*physicsData)).has_value());

    TransportPath ship(ow::world::transportPathNodes(nodes, 292), 30.0f, 1.0f);
    ship.setPeriod(230246);
    const auto row = ow::world::transportPhysics(physics, 1);
    REQUIRE(row.has_value());
    CHECK(row->waveAmp == doctest::Approx(0.5f));
    CHECK(row->speedDampThreshold == doctest::Approx(25.0f));
    CHECK_FALSE(ow::world::transportPhysics(physics, 0).has_value());
    ship.setPhysics(row);

    struct OriginalSample {
        std::uint32_t time;
        glm::vec3 position;
        float facing, rotX, rotY;
    };
    // NOLINTBEGIN(modernize-use-designated-initializers): 35 rows copied from the hook's output.
    const std::array<OriginalSample, 35> samples{
        {
            {13, {-4199.8799f, -372.7642f, 0.0033f}, 1.692502f, 0.0483f, 0.0100f},
            {6590, {-4145.5957f, -541.5663f, -0.0721f}, 2.068483f, 0.0817f, 0.0357f},
            {13167, {-4043.9756f, -611.0934f, 0.1046f}, 3.041988f, -0.0382f, 0.0353f},
            {19744, {-3954.6399f, -604.6565f, -0.1017f}, -2.898589f, -0.0341f, 0.0193f},
            {26321, {-3911.2195f, -588.9444f, 0.0280f}, -2.679008f, 0.0072f, 0.0015f},
            {32898, {-3905.2249f, -585.8085f, -0.0338f}, -2.639820f, 0.0064f, -0.0017f},
            {39475, {-3905.2249f, -585.8085f, 0.0388f}, -2.639820f, -0.0081f, -0.0042f},
            {46052, {-3905.2249f, -585.8085f, -0.0430f}, -2.639820f, -0.0053f, -0.0050f},
            {52629, {-3905.2249f, -585.8085f, 0.0463f}, -2.639820f, 0.0089f, -0.0037f},
            {59206, {-3905.2249f, -585.8085f, -0.0486f}, -2.639820f, 0.0039f, -0.0008f},
            {65783, {-3905.2249f, -585.8085f, 0.0498f}, -2.639820f, -0.0095f, 0.0024f},
            {72360, {-3905.2249f, -585.8085f, -0.0499f}, -2.639820f, -0.0026f, 0.0046f},
            {78937, {-3905.2249f, -585.8085f, 0.0490f}, -2.639820f, 0.0098f, 0.0049f},
            {85514, {-3905.2249f, -585.8085f, -0.0470f}, -2.639820f, 0.0011f, 0.0031f},
            {92091, {-3903.4524f, -584.8356f, 0.0440f}, -2.639198f, -0.0100f, 0.0001f},
            {98668, {-3874.5059f, -567.5688f, -0.1648f}, -2.541417f, 0.0023f, -0.0123f},
            {105245, {-3826.1101f, -508.5025f, 0.2286f}, -2.006967f, 0.0672f, -0.0312f},
            {111822, {-3800.9631f, -388.4344f, -0.2628f}, -1.402226f, -0.0075f, -0.0410f},
            {118399, {-3886.1724f, -253.7426f, 0.2349f}, -0.818248f, -0.0943f, -0.0251f},
            {124976, {-4185.7725f, -4708.4868f, -0.1333f}, -2.646016f, 0.0181f, 0.0052f},
            {131553, {-4084.5149f, -4696.2007f, 0.0541f}, 2.812644f, 0.0469f, 0.0198f},
            {138130, {-4031.0405f, -4728.6948f, -0.0046f}, 2.469682f, -0.0088f, 0.0094f},
            {144707, {-4016.3899f, -4740.5884f, -0.0049f}, 2.455943f, -0.0085f, 0.0043f},
            {151284, {-4016.3899f, -4740.5884f, 0.0122f}, 2.455943f, 0.0058f, 0.0019f},
            {157861, {-4016.3899f, -4740.5884f, -0.0191f}, 2.455943f, 0.0077f, -0.0014f},
            {164438, {-4016.3899f, -4740.5884f, 0.0257f}, 2.455943f, -0.0070f, -0.0040f},
            {171015, {-4016.3899f, -4740.5884f, -0.0317f}, 2.455943f, -0.0066f, -0.0050f},
            {177592, {-4016.3899f, -4740.5884f, 0.0370f}, 2.455943f, 0.0079f, -0.0039f},
            {184169, {-4016.3899f, -4740.5884f, -0.0416f}, 2.455943f, 0.0055f, -0.0012f},
            {190746, {-4016.3899f, -4740.5884f, 0.0452f}, 2.455943f, -0.0087f, 0.0021f},
            {197323, {-4016.3899f, -4740.5884f, -0.0478f}, 2.455943f, -0.0042f, 0.0044f},
            {203900, {-4016.3899f, -4740.5884f, 0.0494f}, 2.455943f, 0.0094f, 0.0049f},
            {210477, {-4002.1309f, -4753.2393f, -0.0977f}, 2.378118f, 0.0054f, 0.0066f},
            {217054, {-3961.3975f, -4800.8770f, 0.2771f}, 2.192472f, -0.0558f, 0.0024f},
            {223631, {-3912.9487f, -4892.7153f, -0.3815f}, 1.879001f, -0.0145f, -0.0216f},
        },
    };
    // NOLINTEND(modernize-use-designated-initializers)
    for (const OriginalSample& sample : samples) {
        CAPTURE(sample.time);
        const auto pose = ow::test::requireValue(ship.at(sample.time));
        CHECK(glm::length(pose.position - sample.position) < 0.002f);
        CHECK(std::abs(pose.facing - sample.facing) < 2e-5f);
        CHECK(std::abs(pose.roll - sample.rotX) < 1e-4f);
        CHECK(std::abs(pose.pitch - sample.rotY) < 1e-4f);
    }
}
