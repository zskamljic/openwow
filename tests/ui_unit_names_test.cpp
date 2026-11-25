/// @file ui_unit_names_test.cpp
/// The names over units (T-0373; docs/re/unit-names.md): which units the UnitName* mask names (0x00729C70), the
/// text (0x0072D4F0) and its colour (0x00521BF0), against a hand-made world; the DBC fields from the client's tables.
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/query.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/unit_names.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace {

namespace uf = ow::net::uf;
namespace un = ow::ui::unitname;
using ow::ui::UnitNameColor;

constexpr std::uint64_t kSelf = 0x11, kFriend = 0x12, kFoe = 0x13;
constexpr std::uint64_t kWolf = 0xF130000299000022ULL, kPet = 0xF140000001000033ULL;
constexpr std::uint32_t kAllianceTemplate = 1, kHordeTemplate = 2, kMonsterTemplate = 14;
constexpr std::uint32_t kPlayerControlled = 0x8;

std::string strings(std::string_view key) {
    static const std::map<std::string_view, std::string> table{
        {"CHAT_FLAG_AFK", "<AFK>"},
        {"CHAT_FLAG_DND", "<DND>"},
        {"CHAT_FLAG_GM", "<GM>"},
        {"UNKNOWNOBJECT", "Unknown"},
        {"UNITNAME_SUMMON_TITLE1", "%s's Pet"},
        {"UNITNAME_SUMMON_TITLE3", "%s's Minion"},
    };
    const auto it = table.find(key);
    return it != table.end() ? it->second : std::string();
}

// Us (Alliance), an Alliance friend, a Horde foe flagged for PvP, a wolf, and the friend's pet.
struct NameWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::uint64_t targetGuid = 0;
    std::map<std::uint64_t, std::string> names{
        {kSelf, "Arthas"}, {kFriend, "Jaina"}, {kFoe, "Thrall"}, {kWolf, "Young Wolf"}, {kPet, "Wolfie"},
    };
    ow::net::CreatureName wolfRecord = [] {
        ow::net::CreatureName r;
        r.found = true;
        r.name = "Young Wolf";
        r.type = 1; // a beast
        return r;
    }();
    ow::net::GuildInfo guildRecord = [] {
        ow::net::GuildInfo g;
        g.id = 7;
        g.found = true;
        g.name = "Knights";
        return g;
    }();

    NameWorld() {
        add(kSelf, ow::net::ObjectTypeId::Player, kAllianceTemplate);
        add(kFriend, ow::net::ObjectTypeId::Player, kAllianceTemplate);
        add(kFoe, ow::net::ObjectTypeId::Player, kHordeTemplate);
        add(kWolf, ow::net::ObjectTypeId::Unit, kMonsterTemplate);
        add(kPet, ow::net::ObjectTypeId::Unit, kAllianceTemplate);
        for (const auto guid : {kSelf, kFriend, kFoe}) {
            set(guid, uf::UNIT_FIELD_FLAGS, kPlayerControlled);
        }
        set(kFoe, uf::UNIT_FIELD_BYTES_2, 1U << 8U); // PvP
        set(kSelf, uf::UNIT_FIELD_BYTES_2, 1U << 8U);
        setGuid(kPet, uf::UNIT_FIELD_CREATEDBY, kFriend);
        setGuid(kPet, uf::UNIT_FIELD_SUMMONEDBY, kFriend);
        set(kPet, uf::UNIT_FIELD_FLAGS, kPlayerControlled);
    }
    void add(std::uint64_t guid, ow::net::ObjectTypeId type, std::uint32_t factionTemplate) {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = guid;
        create.objectType = type;
        manager.apply(create);
        set(guid, uf::UNIT_FIELD_FACTIONTEMPLATE, factionTemplate);
        set(guid, uf::UNIT_FIELD_HEALTH, 100);
    }
    void set(std::uint64_t guid, std::uint16_t field, std::uint32_t value) {
        manager.find(guid)->setField(field, value);
    }
    void setGuid(std::uint64_t guid, std::uint16_t field, std::uint64_t value) {
        set(guid, field, static_cast<std::uint32_t>(value));
        set(guid, static_cast<std::uint16_t>(field + 1), static_cast<std::uint32_t>(value >> 32U));
    }
    const ow::object::Object& unit(std::uint64_t guid) const { return *manager.find(guid); }

    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kSelf; }
    std::map<std::uint64_t, std::uint16_t> memberStatus;
    std::set<std::uint64_t> groupMembers, friends;
    bool isGroupMember(std::uint64_t guid) const override { return groupMembers.contains(guid); }
    bool isFriend(std::uint64_t guid) const override { return friends.contains(guid); }
    std::optional<std::uint16_t> partyMemberStatus(std::uint64_t guid) const override {
        const auto it = memberStatus.find(guid);
        return it != memberStatus.end() ? std::optional(it->second) : std::nullopt;
    }
    std::uint64_t target() const override { return targetGuid; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& u) const override {
        const auto it = names.find(u.guid());
        return it != names.end() ? std::string_view(it->second) : std::string_view();
    }
    // The wolf and the foe are hostile both ways (1); the rest friendly (4).
    int reaction(const ow::object::Object& u, const ow::object::Object& other) const override {
        const auto hostile = [](std::uint64_t g) { return g == kWolf || g == kFoe; };
        return hostile(u.guid()) != hostile(other.guid()) ? 1 : 4;
    }
    bool canAttack(const ow::object::Object& u, const ow::object::Object& other) const override {
        return reaction(u, other) < 4;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& u) const override {
        return u.guid() == kWolf || u.guid() == kPet ? &wolfRecord : nullptr;
    }
    const ow::net::GuildInfo* guild(std::uint32_t id) const override { return id == 7 ? &guildRecord : nullptr; }
    std::optional<std::uint32_t> factionGroup(std::uint32_t id) const override {
        if (id == kAllianceTemplate) {
            return 3; // player | alliance
        }
        return id == kHordeTemplate ? std::optional(5U) : std::optional(8U);
    }
};

// CharTitles' rows whose female format differs from the male one, and "Patron %s"'s mask id (0 without it).
struct TitleScan {
    int differing = 0;
    std::uint32_t patronMask = 0;
};
TitleScan scanTitles(const ow::db::Database& db) {
    namespace t = ow::db::schema;
    TitleScan out;
    const auto titles = db.table<t::CharTitles>();
    if (!titles) {
        return out;
    }
    for (const auto& row : titles->get()) {
        const auto male = row.getLocString(t::CharTitles::kName);
        out.differing += row.getLocString(t::CharTitles::kNameFemale) != male ? 1 : 0;
        if (male == "Patron %s") {
            out.patronMask = row.getUInt32(t::CharTitles::kMaskId);
        }
    }
    return out;
}

} // namespace

TEST_CASE("unit names: who gets one with the default UnitName* CVars") {
    NameWorld world;
    constexpr auto kMask = un::kDefaultMask;
    CHECK_FALSE(ow::ui::unitShowsName(world, world.unit(kSelf), kMask)); // UnitNameOwn 0
    CHECK(ow::ui::unitShowsName(world, world.unit(kSelf), kMask | un::kOwn));
    CHECK(ow::ui::unitShowsName(world, world.unit(kFriend), kMask));
    CHECK_FALSE(ow::ui::unitShowsName(world, world.unit(kFriend), kMask & ~un::kFriendlyPlayer));
    CHECK(ow::ui::unitShowsName(world, world.unit(kFoe), kMask));
    CHECK_FALSE(ow::ui::unitShowsName(world, world.unit(kFoe), kMask & ~un::kEnemyPlayer));
    // A creeping (stealthed) enemy player has none; a friend keeps it.
    world.set(kFoe, uf::UNIT_FIELD_BYTES_1, 2U << 16U);
    world.set(kFriend, uf::UNIT_FIELD_BYTES_1, 2U << 16U);
    CHECK_FALSE(ow::ui::unitShowsName(world, world.unit(kFoe), kMask));
    CHECK(ow::ui::unitShowsName(world, world.unit(kFriend), kMask));
    // An NPC only with UnitNameNPC, or as the target.
    CHECK_FALSE(ow::ui::unitShowsName(world, world.unit(kWolf), kMask));
    CHECK(ow::ui::unitShowsName(world, world.unit(kWolf), kMask | un::kNpc));
    world.targetGuid = kWolf;
    CHECK(ow::ui::unitShowsName(world, world.unit(kWolf), kMask));
    // Not even the target when it is not selectable.
    world.set(kWolf, uf::UNIT_FIELD_FLAGS, 0x2000000);
    CHECK_FALSE(ow::ui::unitShowsName(world, world.unit(kWolf), kMask | un::kNpc));
    // The friend's pet: a friendly pet.
    CHECK(ow::ui::unitShowsName(world, world.unit(kPet), un::kFriendlyPet));
    CHECK_FALSE(ow::ui::unitShowsName(world, world.unit(kPet), kMask & ~un::kFriendlyPet));
}

TEST_CASE("unit names: the text - flags, guild, subname, the owner's line") {
    NameWorld world;
    CHECK(ow::ui::unitNameText(world, world.unit(kFriend), un::kDefaultMask, strings).text == "Jaina");
    world.set(kFriend, uf::PLAYER_FLAGS, 0x2 | 0x4 | 0x8); // AFK, DND, GM
    world.set(kFriend, uf::PLAYER_GUILDID, 7);
    const auto text = ow::ui::unitNameText(world, world.unit(kFriend), un::kDefaultMask, strings);
    CHECK(text.text == "<AFK><DND><GM>Jaina\n<Knights>");
    CHECK(text.lines == 2);
    CHECK(ow::ui::unitNameText(world, world.unit(kFriend), un::kDefaultMask & ~un::kPlayerGuild, strings).lines == 1);
    world.set(kFriend, uf::PLAYER_FLAGS, 0x8008); // a developer: <Dev>, not <GM>
    CHECK(ow::ui::unitNameText(world, world.unit(kFriend), un::kDefaultMask, strings).text == "<Dev>Jaina\n<Knights>");
    // An NPC's subname, unless it is someone's pet; an owned beast's "<Owner's Pet>" line.
    world.wolfRecord.subName = "Den Mother";
    CHECK(ow::ui::unitNameText(world, world.unit(kWolf), un::kNpc, strings).text == "Young Wolf\n<Den Mother>");
    world.wolfRecord.subName.clear();
    world.set(kPet, uf::UNIT_FIELD_PETNUMBER, 3);
    const auto pet = ow::ui::unitNameText(world, world.unit(kPet), un::kDefaultMask, strings);
    CHECK(pet.text == "Wolfie\n<Jaina's Pet>");
    CHECK(pet.lines == 2);
    // A name the cache does not have yet is "Unknown".
    world.names.erase(kFoe);
    CHECK(ow::ui::unitNameText(world, world.unit(kFoe), un::kDefaultMask, strings).text == "Unknown");
}

TEST_CASE("unit names: the colours of 0x00521BF0") {
    NameWorld world;
    constexpr UnitNameColor kBlue{.r = 0x60, .g = 0x60, .b = 0xFF};
    constexpr UnitNameColor kRed{.r = 0xFF};
    constexpr UnitNameColor kGreen{.g = 0xFF};
    CHECK(ow::ui::unitNameColor(world, world.unit(kFriend)) == kBlue); // not flagged: the player blue
    world.set(kFriend, uf::UNIT_FIELD_BYTES_2, 1U << 8U);
    CHECK(ow::ui::unitNameColor(world, world.unit(kFriend)) == kGreen); // both flagged: by reaction
    CHECK(ow::ui::unitNameColor(world, world.unit(kFoe)) == kRed);      // either can attack the other
    CHECK(ow::ui::unitNameColor(world, world.unit(kWolf)) == kRed);
    world.set(kWolf, uf::UNIT_FIELD_HEALTH, 0);
    CHECK(ow::ui::unitNameColor(world, world.unit(kWolf)) == UnitNameColor{.r = 0x7F, .g = 0x7F, .b = 0x7F});
    CHECK(ow::ui::unitNameColor(world, world.unit(kWolf), std::uint8_t{64}) == UnitNameColor{.r = 0xFF, .g = 64});
}

TEST_CASE("unit names: party and friend colours need the name flag (orig 0x00521BF0)") {
    NameWorld world;
    constexpr UnitNameColor kPartyPvp{.r = 0xAA, .g = 0xFF, .b = 0xAA};    // 0x00BD0C84
    constexpr UnitNameColor kParty{.r = 0xAA, .g = 0xAA, .b = 0xFF};       // 0x00BD0C88
    constexpr UnitNameColor kFriendColor{.r = 0x53, .g = 0xC9, .b = 0xFF}; // 0x00BD0C80
    constexpr UnitNameColor kGreen{.g = 0xFF};
    world.friends.insert(kFriend);
    CHECK(ow::ui::unitNameColor(world, world.unit(kFriend)) == kFriendColor);
    CHECK(ow::ui::unitSelectionColor(world, kFriend) == UnitNameColor{.b = 0xFF}); // flag 0 has no friend colour

    world.groupMembers.insert(kFriend); // group wins over the friend list
    CHECK(ow::ui::unitNameColor(world, world.unit(kFriend)) == kParty);
    CHECK(ow::ui::unitSelectionColor(world, kFriend) == UnitNameColor{.b = 0xFF});

    // PvP is the target's bit 1, neither side's sanctuary bit 8 (0x00BD0C84 vs 0x00BD0C88).
    world.set(kFriend, uf::UNIT_FIELD_BYTES_2, 1U << 8U);
    CHECK(ow::ui::unitNameColor(world, world.unit(kFriend)) == kPartyPvp);
    CHECK(ow::ui::unitSelectionColor(world, kFriend) == kGreen);
    world.set(kSelf, uf::UNIT_FIELD_BYTES_2, 8U << 8U);
    CHECK(ow::ui::unitNameColor(world, world.unit(kFriend)) == kParty); // no PvP, still our group
}

TEST_CASE("unit names: UnitSelectionColor is 0x00521BF0 with its name flag 0") {
    NameWorld world;
    constexpr UnitNameColor kBlue{.b = 0xFF}; // 0x00BD0C8C, not the names' 0x60, 0x60, 0xFF
    constexpr UnitNameColor kRed{.r = 0xFF};
    constexpr UnitNameColor kGreen{.g = 0xFF};
    CHECK(ow::ui::unitSelectionColor(world, kFriend) == kBlue); // not flagged
    CHECK(ow::ui::unitSelectionColor(world, kSelf) == kGreen);  // we are PvP-flagged too: our reaction, friendly
    world.set(kFriend, uf::UNIT_FIELD_BYTES_2, 1U << 8U);
    CHECK(ow::ui::unitSelectionColor(world, kFriend) == kGreen); // both flagged: by reaction
    CHECK(ow::ui::unitSelectionColor(world, kFoe) == kRed);
    CHECK(ow::ui::unitSelectionColor(world, kWolf) == kRed);
    world.set(kWolf, uf::UNIT_FIELD_HEALTH, 0);
    CHECK(ow::ui::unitSelectionColor(world, kWolf) == kRed); // flag 0 has no dead grey
    // No object: a group member's record status bit 0x2 (PvP) is green, anything else the blue.
    constexpr std::uint64_t kAbsent = 0x0700000000000099ULL;
    CHECK(ow::ui::unitSelectionColor(world, kAbsent) == kBlue);
    world.memberStatus[kAbsent] = 0x1;
    CHECK(ow::ui::unitSelectionColor(world, kAbsent) == kBlue);
    world.memberStatus[kAbsent] = 0x3;
    CHECK(ow::ui::unitSelectionColor(world, kAbsent) == kGreen);
    CHECK(ow::ui::unitSelectionColor(world, 0) == kBlue);
    CHECK(ow::ui::unitSelectionColor(world, ow::ui::kNoUnit) == kBlue);
}

TEST_CASE("unit names: the target's pulse ramps over 500 ms and turns") {
    ow::ui::AttackPulse pulse;
    CHECK(pulse.at(10000) == 0); // the first call turns it: rising from 0
    CHECK(pulse.at(10250) == 64);
    CHECK(pulse.at(10499) == 128);
    CHECK(pulse.at(10500) == 128); // turned: falling from 128
    CHECK(pulse.at(10750) == 64);
}

TEST_CASE("unit names: titles from the client's tables" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    struct DbWorld : NameWorld {
        const ow::db::Database* data = nullptr;
        const ow::db::Database* database() const override { return data; }
    } world;
    world.data = &db;
    // CharTitles' mask id 1 is "Private %s" (the Alliance's rank 1).
    world.set(kFriend, uf::PLAYER_CHOSEN_TITLE, 1);
    CHECK(ow::ui::unitNameText(world, world.unit(kFriend), un::kDefaultMask, strings).text == "Private Jaina");
    CHECK(ow::ui::unitNameText(world, world.unit(kFriend), un::kDefaultMask & ~un::kPlayerPvpTitle, strings).text ==
          "Jaina");
}

TEST_CASE("unit names: a woman's title from the client's tables" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    struct DbWorld : NameWorld {
        const ow::db::Database* data = nullptr;
        const ow::db::Database* database() const override { return data; }
    } world;
    world.data = &db;
    // The female formats (0x0072A290 takes them for a woman) are a second string column; enUS 3.3.5a repeats the
    // male text in every row ("Patron %s" for her too), so a woman's title reads the same.
    const auto scan = scanTitles(db);
    const std::uint32_t patron = scan.patronMask;
    const int differing = scan.differing;
    CHECK(differing == 0);
    REQUIRE(patron != 0);
    world.set(kFriend, uf::PLAYER_CHOSEN_TITLE, patron);
    world.set(kFriend, uf::UNIT_FIELD_BYTES_0, 1U << 16U); // female
    CHECK(ow::ui::unitNameText(world, world.unit(kFriend), un::kDefaultMask, strings).text == "Patron Jaina");
}

TEST_CASE("unit names: creature types from the client's tables" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    struct DbWorld : NameWorld {
        const ow::db::Database* data = nullptr;
        const ow::db::Database* database() const override { return data; }
    } world;
    world.data = &db;
    // The races' creature type: humanoid (7); Cat Form's (form 1): a beast (1).
    world.set(kFriend, uf::UNIT_FIELD_BYTES_0, 1); // human
    CHECK(ow::ui::creatureType(world, world.unit(kFriend)) == 7);
    world.set(kFriend, uf::UNIT_FIELD_BYTES_2, 1U << 24U);
    CHECK(ow::ui::creatureType(world, world.unit(kFriend)) == 1);
}

TEST_CASE("unit names: the name-point cases of 0x0071FEF0") {
    using ow::ui::UnitNamePointInput;
    UnitNamePointInput in{
        .position = {10.0, 20.0, 30.0},
        .modelHeight = 2.0,
    };
    // Without a drawable model the client stands the name on 1.25 times the height estimate.
    const auto fallback = ow::ui::unitNamePoint(in);
    CHECK(fallback.x == doctest::Approx(10.0));
    CHECK(fallback.y == doctest::Approx(20.0));
    CHECK(fallback.z == doctest::Approx(32.5));

    // A model's attachment point (0x12) wins over the estimate.
    in.drawn = glm::dvec3{11.0, 21.0, 33.0};
    const auto drawn = ow::ui::unitNamePoint(in);
    CHECK(drawn == glm::dvec3(11.0, 21.0, 33.0));
}
