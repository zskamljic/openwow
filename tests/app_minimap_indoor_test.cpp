#include "test_env.hpp"

#include "ow/app/minimap_map.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

// T-0650: Minimap_PlaceTiles' indoor test (0x007F5BA0) over WMOAreaTable. Stormwind is WMO 61: its own row (group
// -1, "Stormwind City") has flags 0x10, the Trade District's group 2623 row 0x4 and the Valley of Heroes' group 2539
// row 0x20 (WMOAreaTable.dbc, field 9).
TEST_CASE("minimap: WMOAreaTable's flags decide indoors" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const ow::db::Database db(fs);
    using ow::world::WmoAreaLink;
    // An exterior group of Stormwind: indoors by the WMO's own 0x10, with the whole-WMO map.
    const auto trade = ow::app::minimapIndoorRule(db, WmoAreaLink{.wmoId = 61, .nameSet = 0, .groupId = 2623});
    CHECK(trade.indoors);
    CHECK(trade.wholeWmo);
    // The group's 0x20 keeps it outdoors whatever the WMO's row says.
    const auto valley = ow::app::minimapIndoorRule(db, WmoAreaLink{.wmoId = 61, .nameSet = 0, .groupId = 2539});
    CHECK_FALSE(valley.indoors);
    CHECK_FALSE(valley.wholeWmo);
    // A WMO without rows: interior groups are indoors (portal walk), exterior ones outdoors.
    constexpr std::uint32_t kNoRows = 0xFFFFFF;
    CHECK(ow::app::minimapIndoorRule(db, WmoAreaLink{.wmoId = kNoRows, .groupId = 1, .interior = true}).indoors);
    CHECK_FALSE(ow::app::minimapIndoorRule(db, WmoAreaLink{.wmoId = kNoRows, .groupId = 1}).indoors);
    CHECK_FALSE(ow::app::minimapIndoorRule(db, WmoAreaLink{.wmoId = kNoRows, .groupId = 1, .interior = true}).wholeWmo);
}
