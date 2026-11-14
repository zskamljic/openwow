/// @file companions_test.cpp
/// The companion lists (T-0435; docs/re/companions.md): app::Companions over a SessionFixture and the client's
/// Spell.dbc. The order of the events and the lists is what 0x00542030, 0x0053EBC0, 0x0053CEC0 and 0x0053FAD0 do.

#include "session_fixture.hpp"
#include "test_env.hpp"

#include "ow/app/companions.hpp"
#include "ow/app/spellbook.hpp"
#include "ow/core/bytes.hpp"
#include "ow/db/database.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

using ow::app::Companions;
using ow::app::Spellbook;
using ow::test::SessionFixture;
using ow::ui::CompanionEvent;
using ow::ui::CompanionType;
namespace opcode = ow::net::opcode;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint32_t kBombayCat = 10673;     // critter, SUMMON into slot 5
constexpr std::uint32_t kCornishRexCat = 10674; // critter
constexpr std::uint32_t kBrownHorse = 458;      // mount, MOUNTED
constexpr std::uint32_t kFireball = 133;

std::vector<std::uint8_t> initialSpells(std::initializer_list<std::uint32_t> spells) {
    ow::core::ByteWriter w;
    w.put(std::uint8_t{0}).put(static_cast<std::uint16_t>(spells.size()));
    for (const std::uint32_t s : spells) {
        w.put(s).put(std::uint16_t{0});
    }
    w.put(std::uint16_t{0}); // no cooldowns
    return std::move(w).data();
}

std::vector<std::uint8_t> creatureAnswer(std::uint32_t entry, const std::string& name) {
    ow::core::ByteWriter w;
    w.put(entry).cstring(name).cstring("").cstring("").cstring("").cstring("").cstring("");
    w.put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0});
    return std::move(w).data();
}

std::vector<std::uint8_t> spellId(std::uint32_t spell, bool withU16) {
    ow::core::ByteWriter w;
    w.put(spell);
    if (withU16) {
        w.put(std::uint16_t{0});
    }
    return std::move(w).data();
}

std::uint32_t creatureOf(const Spellbook& book, std::uint32_t spell) {
    const auto* info = book.find(spell);
    REQUIRE(info);
    return static_cast<std::uint32_t>(info->miscValue[0]);
}

std::vector<std::uint32_t> listOf(const Companions& c, CompanionType type) {
    const auto l = c.list(type);
    return {l.begin(), l.end()};
}

} // namespace

TEST_CASE("companions: the lists, their sort by name and the events" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);
    SessionFixture f;
    auto& session = f.session();
    Companions companions;

    // Spell_IsCompanion's two ways and 0x0053B410's types.
    const auto* cat = book.find(kBombayCat);
    const auto* horse = book.find(kBrownHorse);
    REQUIRE(cat);
    REQUIRE(horse);
    CHECK(cat->companion);
    CHECK(horse->companion);
    CHECK(ow::app::companionType(*cat) == CompanionType::Critter);
    CHECK(ow::app::companionType(*horse) == CompanionType::Mount);
    CHECK_FALSE(book.find(kFireball)->companion);

    // Entering the world: added in the known order, not announced; the names are asked for with the client's made-up
    // guid (high 0x1FE00000, low the spell), and the sort waits for the answers.
    f.deliver(opcode::SMSG_INITIAL_SPELLS, initialSpells({kFireball, kBrownHorse, kBombayCat, kCornishRexCat}));
    companions.update(book, session);
    CHECK(listOf(companions, CompanionType::Critter) == std::vector<std::uint32_t>{kBombayCat, kCornishRexCat});
    CHECK(listOf(companions, CompanionType::Mount) == std::vector<std::uint32_t>{kBrownHorse});
    CHECK(companions.list(CompanionType::Unknown).empty());
    CHECK(companions.takeEvents().empty());
    const auto queries = f.sent(opcode::CMSG_CREATURE_QUERY);
    REQUIRE(queries.size() == 3);
    {
        ow::core::ByteReader r(queries[0]);
        CHECK(r.getOr<std::uint32_t>(0) == creatureOf(book, kBrownHorse));
        CHECK(r.getOr<std::uint64_t>(0) == ((std::uint64_t{0x1FE00000} << 32) | kBrownHorse));
    }

    // The names come; the lists are sorted once the last one has, with one COMPANION_UPDATE.
    f.deliver(opcode::SMSG_CREATURE_QUERY_RESPONSE, creatureAnswer(creatureOf(book, kBombayCat), "zebra cat"));
    f.deliver(opcode::SMSG_CREATURE_QUERY_RESPONSE, creatureAnswer(creatureOf(book, kCornishRexCat), "Alpha Cat"));
    companions.update(book, session);
    CHECK(listOf(companions, CompanionType::Critter) == std::vector<std::uint32_t>{kBombayCat, kCornishRexCat});
    CHECK(companions.takeEvents().empty()); // the horse's name is still out
    f.deliver(opcode::SMSG_CREATURE_QUERY_RESPONSE, creatureAnswer(creatureOf(book, kBrownHorse), "Brown Horse"));
    companions.update(book, session);
    CHECK(listOf(companions, CompanionType::Critter) == std::vector<std::uint32_t>{kCornishRexCat, kBombayCat});
    {
        const auto events = companions.takeEvents();
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == CompanionEvent::Kind::Update);
        CHECK_FALSE(events[0].type);
    }

    // Unlearned: out of its list, the sort's UPDATE, then COMPANION_UNLEARNED.
    f.deliver(opcode::SMSG_REMOVED_SPELL, spellId(kCornishRexCat, false));
    companions.update(book, session);
    CHECK(listOf(companions, CompanionType::Critter) == std::vector<std::uint32_t>{kBombayCat});
    {
        const auto events = companions.takeEvents();
        REQUIRE(events.size() == 2);
        CHECK(events[0].kind == CompanionEvent::Kind::Update);
        CHECK(events[1].kind == CompanionEvent::Kind::Unlearned);
    }

    // Learned again, its name cached already: the chat line with the name, the sort, COMPANION_LEARNED at once.
    f.deliver(opcode::SMSG_LEARNED_SPELL, spellId(kCornishRexCat, true));
    companions.update(book, session);
    CHECK(listOf(companions, CompanionType::Critter) == std::vector<std::uint32_t>{kCornishRexCat, kBombayCat});
    {
        const auto events = companions.takeEvents();
        REQUIRE(events.size() == 3);
        CHECK(events[0].kind == CompanionEvent::Kind::Announce);
        CHECK(events[0].learnedName == "Alpha Cat");
        CHECK(events[1].kind == CompanionEvent::Kind::Update);
        CHECK(events[2].kind == CompanionEvent::Kind::Learned);
    }

    // The player's critter changed: COMPANION_UPDATE "CRITTER"; and it is on for the spell that summons its creature.
    const std::uint64_t critter = 0xF130000000000000ULL | (std::uint64_t{creatureOf(book, kBombayCat)} << 24) | 0x42;
    f.setValues(SessionFixture::kSelf, {
                                           {uf::UNIT_FIELD_CRITTER, static_cast<std::uint32_t>(critter)},
                                           {uf::UNIT_FIELD_CRITTER + 1, static_cast<std::uint32_t>(critter >> 32)},
                                       });
    companions.update(book, session);
    {
        const auto events = companions.takeEvents();
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == CompanionEvent::Kind::Update);
        CHECK(events[0].type == CompanionType::Critter);
    }
    CHECK(ow::app::companionOn(*cat, book, session));
    CHECK_FALSE(ow::app::companionOn(*book.find(kCornishRexCat), book, session));
    CHECK_FALSE(ow::app::companionOn(*horse, book, session));

    // A new SMSG_INITIAL_SPELLS builds the lists anew, unannounced; every name is cached: sorted at once.
    f.deliver(opcode::SMSG_INITIAL_SPELLS, initialSpells({kBombayCat, kCornishRexCat}));
    companions.update(book, session);
    CHECK(listOf(companions, CompanionType::Critter) == std::vector<std::uint32_t>{kCornishRexCat, kBombayCat});
    CHECK(companions.list(CompanionType::Mount).empty());
    {
        const auto events = companions.takeEvents();
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == CompanionEvent::Kind::Update);
        CHECK_FALSE(events[0].type);
    }
}
