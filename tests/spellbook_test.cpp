#include "ow/app/spellbook.hpp"
#include "ow/db/database.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

using namespace ow::app;

TEST_CASE("spellbook: GlobalStrings lines, escapes, and what is not a string") {
    const auto s = parseGlobalStrings("SPELL_FAILED_OUT_OF_RANGE = \"Out of range\";\n"
                                      "QUOTED = \"say \\\"hi\\\"\\nnow\";\r\n"
                                      "-- a comment = \"no\"\n"
                                      "NUMBER = 5;\n"
                                      "lower_case = \"kept\";\n"
                                      "BROKEN = \"no end\n");
    CHECK(s.at("SPELL_FAILED_OUT_OF_RANGE") == "Out of range");
    CHECK(s.at("QUOTED") == "say \"hi\"\nnow");
    CHECK(s.at("lower_case") == "kept");
    CHECK_FALSE(s.contains("NUMBER"));
    CHECK_FALSE(s.contains("BROKEN"));
    CHECK(s.size() == 3);
}

TEST_CASE("spellbook: a mage's first spells out of the client's data" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(*ow::test::clientDir()) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);

    const auto* fireball = book.find(133);
    REQUIRE(fireball);
    CHECK(fireball->name == "Fireball");
    CHECK(fireball->rank == "Rank 1");
    CHECK(fireball->castTime == 1500);
    CHECK(fireball->gcdCategory == 133);
    CHECK(fireball->gcd == 1500);
    CHECK(fireball->target == SpellTarget::Enemy);
    CHECK(fireball->maxRange == doctest::Approx(35.0f));
    CHECK(fireball->icon == "Interface\\Icons\\Spell_Fire_FlameBolt");
    CHECK(fireball->visual != 0);
    CHECK_FALSE(fireball->passive);
    CHECK_FALSE(fireball->attack);
    const auto* autoAttack = book.find(6603);
    REQUIRE(autoAttack);
    CHECK(autoAttack->attack);

    const auto* intellect = book.find(1459); // Arcane Intellect: a friend, ourselves when none
    REQUIRE(intellect);
    CHECK(intellect->target == SpellTarget::Friend);
    CHECK(intellect->castTime == 0);

    const auto* nova = book.find(122); // Frost Nova: around us, 25 s cooldown
    REQUIRE(nova);
    CHECK(nova->target == SpellTarget::None);
    CHECK(nova->recovery == 0); // the cooldown is its category's
    CHECK(nova->categoryRecovery == 25000);
    CHECK(nova->category != 0);

    CHECK(book.find(0xFFFFFF) == nullptr);
    CHECK(book.castError(0x61) == "Out of range");
    CHECK(book.text("ERR_GENERIC_NO_TARGET") == "You have no target.");
    CHECK(book.text("NOT_A_KEY") == "NOT_A_KEY");
}
