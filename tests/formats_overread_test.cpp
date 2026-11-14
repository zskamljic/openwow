#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace ow;
using namespace ow::formats;

// A truncated or mis-laid-out file used to read as a silent zero, which surfaced much later as
// nonsense geometry. core::readAt counts every out-of-range read instead, so parsing real data
// must not produce any.
//
// This one is opt-in (OW_FULL_SWEEP=1) because mounting the client builds the MPQ index, which
// costs ~13 s by itself; the default suite already pays that twice. Run it with:
//
//   OPENWOW_CLIENT_DIR=... OW_FULL_SWEEP=1 ./build/debug/tests/ow_tests -tc="never reads past*"
//
// A full sweep (687 ADTs, 1985 WMOs, 22112 M2 models, ~33 s) was clean on 2026-10-13; with the
// 9346 WMO groups added (T-0137) it was clean again on 2026-10-20 (~80 s).
namespace {
bool fullSweep() {
    const char* e = std::getenv("OW_FULL_SWEEP"); // NOLINT(concurrency-mt-unsafe) nothing in the process calls setenv
    return (e != nullptr) && *e != '\0' && std::string_view(e) != "0";
}
} // namespace

TEST_CASE("formats: parsing real data never reads past a buffer" *
          doctest::skip(!ow::test::clientDir() || !fullSweep())) {
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);

    core::resetReadOverruns();
    std::size_t adts = 0;
    std::size_t wmos = 0;
    std::size_t groups = 0;
    std::size_t m2s = 0;

    fs.list(R"(World\Maps\Azeroth\*.adt)", [&](std::string_view p) {
        if (auto bytes = fs.read(p)) {
            if (parseAdt(*bytes, false)) {
                ++adts;
            }
        }
    });
    // "*.wmo" lists the roots and their groups (Name_NNN.wmo); each goes to its own parser. Nine
    // group files are 0 bytes, all numbered past their root's MOHD group count (Ulduar_Ext01 has 7
    // groups, _007 and _008 are empty): the client never opens them.
    std::size_t emptyGroups = 0;
    std::size_t badGroups = 0;
    const auto isGroup = [](std::string_view p) {
        return p.size() > 8 && p[p.size() - 8] == '_' &&
               std::ranges::all_of(p.substr(p.size() - 7, 3), [](char c) { return c >= '0' && c <= '9'; });
    };
    fs.list("*.wmo", [&](std::string_view p) {
        if (auto bytes = fs.read(p)) {
            if (!isGroup(p)) {
                if (parseWmoRoot(*bytes)) {
                    ++wmos;
                }
            } else if (bytes->empty()) {
                ++emptyGroups;
            } else if (auto group = parseWmoGroup(*bytes)) {
                ++groups;
            } else {
                ++badGroups;
                FAIL_CHECK(p, ": ", group.error());
            }
        }
    });
    fs.list("*.m2", [&](std::string_view p) {
        if (auto bytes = fs.read(p)) {
            if (parseM2(*bytes)) {
                ++m2s;
            }
        }
    });

    MESSAGE("adts=", adts, " wmos=", wmos, " groups=", groups, " (empty ", emptyGroups, ")", " m2=", m2s,
            " overruns=", core::readOverruns());
    CHECK(adts > 0); // the sweep must actually have parsed something of every kind
    CHECK(wmos > 0);
    CHECK(groups > 0);
    CHECK(badGroups == 0);
    CHECK(m2s > 0);
    CHECK(core::readOverruns() == 0);
    core::resetReadOverruns();
}
