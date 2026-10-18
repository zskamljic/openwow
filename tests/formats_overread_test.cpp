#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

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
// A full sweep (687 ADTs, 1985 WMOs, 22112 M2 models, ~33 s) was clean on 2026-10-13.
inline bool fullSweep() {
    const char* e = std::getenv("OW_FULL_SWEEP");
    return e && *e && std::string_view(e) != "0";
}

TEST_CASE("formats: parsing real data never reads past a buffer" *
          doctest::skip(!ow::test::clientDir() || !fullSweep())) {
    vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);

    core::resetReadOverruns();
    std::size_t adts = 0, wmos = 0, m2s = 0;

    fs.list("World\\Maps\\Azeroth\\*.adt", [&](std::string_view p) {
        if (auto bytes = fs.read(p)) {
            if (parseAdt(*bytes, false)) ++adts;
        }
    });
    fs.list("*.wmo", [&](std::string_view p) {
        if (auto bytes = fs.read(p)) {
            if (parseWmoRoot(*bytes)) ++wmos;
        }
    });
    fs.list("*.m2", [&](std::string_view p) {
        if (auto bytes = fs.read(p)) {
            if (parseM2(*bytes)) ++m2s;
        }
    });

    MESSAGE("adts=", adts, " wmos=", wmos, " m2=", m2s, " overruns=", core::readOverruns());
    CHECK(adts + wmos + m2s > 0); // the sweep must actually have parsed something
    CHECK(core::readOverruns() == 0);
    core::resetReadOverruns();
}
