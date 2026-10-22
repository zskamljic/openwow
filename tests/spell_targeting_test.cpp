// The targeting cursor (T-0201): which spells wait for a place, and how the place goes out (docs/re/spell-rules.md "The
// targeting cursor").

#include "ow/app/spell_rules.hpp"
#include "ow/app/spellbook.hpp"
#include "ow/core/bytes.hpp"
#include "ow/db/database.hpp"
#include "ow/net/spell.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <vector>

// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("spells: which spells want a place, from Spell.dbc's Targets" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    const ow::app::Spellbook book(db, fs);
    const auto wants = [&](std::uint32_t id) {
        const auto* spell = book.find(id);
        return spell != nullptr && spell->wantsLocation();
    };
    // Blizzard, Flare and Rain of Fire carry Targets 0x40 (a destination); Fireball and Thunder Clap
    // nothing that is a place.
    REQUIRE(book.find(133) != nullptr);
    const std::vector<bool> places{wants(10), wants(1543), wants(5740), wants(133), wants(6343)};
    CHECK(places == std::vector<bool>{true, true, true, false, false});
}

TEST_CASE("spells: a place goes out as the destination, or the source when the spell asks for one") {
    ow::app::SpellInfo blizzard;
    blizzard.targets = ow::net::target_flag::DestLocation;
    const auto dest = ow::app::placeTargets(blizzard, {-8940.0, -130.0, 83.25});
    CHECK(dest.mask == ow::net::target_flag::DestLocation);
    CHECK(dest.destTransport == 0);
    CHECK(dest.dest.x == doctest::Approx(-8940.0));
    CHECK(dest.dest.z == doctest::Approx(83.25));

    ow::app::SpellInfo source;
    source.targets = ow::net::target_flag::SourceLocation;
    const auto from = ow::app::placeTargets(source, {1.0, 2.0, 3.0});
    CHECK(from.mask == ow::net::target_flag::SourceLocation);
    CHECK(from.source.y == doctest::Approx(2.0));

    // And it survives the packet: what CMSG_CAST_SPELL carries is what the server reads back.
    ow::core::ByteWriter w;
    ow::net::writeSpellTargets(w, dest);
    const auto bytes = std::move(w).data();
    ow::core::ByteReader r(bytes);
    ow::net::SpellTargets read;
    REQUIRE(ow::net::readSpellTargets(r, read));
    CHECK(read.mask == ow::net::target_flag::DestLocation);
    CHECK(read.dest.y == doctest::Approx(-130.0));
}
