// The action bar's pages and bonus bars (T-0164): ActionButton_CalculateAction, GetBonusBarOffset
// (0x005A83C0) and ActionBar_PageUp/Down.

#include "test_env.hpp"

#include "ow/app/action_bar.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

using namespace ow::app;

TEST_CASE("action bar: a button's slot is its page's, or the bonus bar's on page 1") {
    CHECK(actionSlot(1, 0, 0) == 0);
    CHECK(actionSlot(1, 0, 11) == 11);
    CHECK(actionSlot(2, 0, 0) == 12);
    CHECK(actionSlot(6, 0, 11) == 71);
    // A warrior in Battle Stance (bonus bar 1) sees slots 72..83 on page 1, Berserker (3) 96..107.
    CHECK(actionSlot(1, 1, 0) == 72);
    CHECK(actionSlot(1, 3, 11) == 107);
    // On any other page the page wins over the bonus bar.
    CHECK(actionSlot(2, 1, 0) == 12);
    // The possess bar is bonus bar 5: slots 120..131.
    CHECK(actionSlot(1, kPossessBar, 0) == 120);
    // Offset 6 is the last page of the 144 slots; past it the main bar shows (T-0229).
    CHECK(actionSlot(1, 6, 11) == 143);
    CHECK(actionSlot(1, 7, 0) == 0);
    CHECK(actionSlot(1, 255, 11) == 11);
    // A page out of range is page 1 (the client refuses such a page in ChangeActionBarPage).
    CHECK(actionSlot(0, 0, 3) == 3);
    CHECK(actionSlot(7, 0, 3) == 3);
}

TEST_CASE("action bar: Shift+Up/Down step through the six pages and wrap") {
    CHECK(nextActionPage(1) == 2);
    CHECK(nextActionPage(6) == 1);
    CHECK(previousActionPage(2) == 1);
    CHECK(previousActionPage(1) == 6);
}

TEST_CASE("action bar: no form, or no table, is no bonus bar") {
    CHECK(bonusBarOffset(0, nullptr) == 0);
    CHECK(bonusBarOffset(17, nullptr) == 0);
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization) doctest registers each TEST_CASE as a static object
TEST_CASE("action bar: the forms' bonus bars from SpellShapeshiftForm.dbc" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const auto forms = db.table<ow::db::schema::SpellShapeshiftForm>();
    REQUIRE(forms);
    const auto* table = &forms->get();
    CHECK(bonusBarOffset(0, table) == 0);  // no form
    CHECK(bonusBarOffset(17, table) == 1); // Battle Stance
    CHECK(bonusBarOffset(18, table) == 2); // Defensive Stance
    CHECK(bonusBarOffset(19, table) == 3); // Berserker Stance
    CHECK(bonusBarOffset(1, table) == 1);  // Cat Form
    CHECK(bonusBarOffset(5, table) == 3);  // Bear Form
    CHECK(bonusBarOffset(30, table) == 1); // Stealth: the rogue's stealth bar
    CHECK(bonusBarOffset(31, table) == 4); // Moonkin Form
    CHECK(bonusBarOffset(4, table) == 0);  // Travel Form brings no bar
}
