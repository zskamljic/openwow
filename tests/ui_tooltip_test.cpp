/// @file ui_tooltip_test.cpp
/// GameTooltip's spell descriptions (T-0333; docs/re/tooltip.md "Spell description tokens"). The expected texts are
/// what the original client showed for the same spells (GameTooltip:SetHyperlink("spell:ID") as owtest's level-1
/// mage, captured with tools/orig-lua.sh); the context below is that character's.
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/ui/spell_text.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

// Spell `id`'s description formatted for `context`, or a marker when the spell is missing.
std::string description(const ow::db::Database& db, std::uint32_t id, const ow::ui::SpellTextContext& context) {
    const auto spells = db.table<ow::db::schema::Spell>();
    const auto row = spells ? spells->get().find(id) : std::nullopt;
    if (!row) {
        return "<no such spell>";
    }
    return ow::ui::formatSpellText(db, id, row->getLocString(ow::db::schema::Spell::kDescription), context);
}

struct Case {
    std::uint32_t id;
    std::string_view text;
};

constexpr std::array kCases{
    Case{
        .id = 133,
        .text = "Hurls a fiery ball that causes 14 to 22 Fire damage and an additional 2 Fire damage over "
                "4 sec.",
    },
    Case{
        .id = 8690,
        .text = "Returns you to Elwynn Forest.  Speak to an Innkeeper in a different place to change your "
                "home location.",
    },
    Case{.id = 100, .text = "Charge an enemy, generate 9 rage, and stun it for 1.50 sec.  Cannot be used in combat."},
    Case{.id = 5143, .text = "Launches Arcane Missiles at the enemy, causing 24 Arcane damage every 1 sec for 3 sec."},
    Case{
        .id = 772,
        .text = "Wounds the target causing them to bleed for 25 damage plus an additional 6 (based on "
                "weapon damage) over 15 sec.",
    },
    Case{.id = 8017, .text = "Imbue the Shaman's weapon, increasing its damage per second by 2.  Lasts 30 minutes."},
    Case{.id = 433, .text = "Restores 61 health over 18 sec.  Must remain seated while eating."},
    Case{
        .id = 1752,
        .text = "An instant strike that causes 3 damage in addition to 100% of your normal weapon damage.  "
                "Awards 1 combo point.",
    },
};

} // namespace

TEST_CASE("tooltip: spell durations read as the client writes them") {
    CHECK(ow::ui::spellDurationText(1500) == "1.50 sec");
    CHECK(ow::ui::spellDurationText(15000) == "15 sec");
    CHECK(ow::ui::spellDurationText(1800000) == "30 min");
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization,cert-err58-cpp) doctest registers it at start-up
TEST_CASE("tooltip: spell descriptions match the original's" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    const ow::ui::SpellTextContext context{
        .level = 1,
        .female = false,
        .home = "Elwynn Forest",
        .attackPower = 10,
        .rangedAttackPower = 10,
        .spellPower = 0,
        .armor = 0,
        .weaponMin = 3,
        .weaponMax = 5,
        .weaponSpeed = 2.9,
    };
    for (const auto& c : kCases) {
        CAPTURE(c.id);
        CHECK(description(db, c.id, context) == c.text);
    }
}
