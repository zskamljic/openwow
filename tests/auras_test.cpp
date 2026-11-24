/// @file auras_test.cpp
/// A unit's auras as UnitAura lists them (T-0345, docs/re/unit-auras.md): which slots are shown (0x0053D580), the
/// order the client's lists keep (0x0072C510 with 0x00727C00) and what a query finds (0x0072C9B0). The expected
/// orders are worked out by hand from the decompiled insertion, see each case.
#include "ow/app/auras.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/vfs/filesystem.hpp"
#include "test_env.hpp"

#include <doctest/doctest.h>

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

using namespace ow::app;
namespace uf = ow::net::uf;
namespace flag = ow::net::aura_flag;

namespace {

constexpr std::uint64_t kPlayer = 0x11, kOther = 0x22, kTotem = 0xF130000E3B000033ull, kWild = 0xF130000E3B000044ull;
constexpr std::uint32_t kTotemEntry = 3643;

SpellInfo spellOf(std::uint32_t id, const char* name, std::uint32_t effect = 6) {
    SpellInfo s;
    s.id = id;
    s.name = name;
    s.effect[0] = effect;
    s.implicitTargetA[0] = 21;
    return s;
}

struct World {
    std::map<std::uint32_t, SpellInfo> spells;
    std::set<std::uint32_t> knownSpells;
    std::vector<std::uint32_t> petBook;
    ow::object::ObjectManager objects;
    PlayerAuraLists lists;
    AuraSlots slots;
    ow::client::AuraOrder order;

    World() {
        add(kPlayer, ow::net::ObjectTypeId::Player);
        add(kOther, ow::net::ObjectTypeId::Player);
        add(kTotem, ow::net::ObjectTypeId::Unit); // our totem
        objects.find(kTotem)->setField(uf::UNIT_FIELD_CREATEDBY, static_cast<std::uint32_t>(kPlayer));
        objects.find(kTotem)->setField(uf::OBJECT_FIELD_ENTRY, kTotemEntry);
        add(kWild, ow::net::ObjectTypeId::Unit); // the same creature, nobody's
        objects.find(kWild)->setField(uf::OBJECT_FIELD_ENTRY, kTotemEntry);
        for (const auto& s : {
                 spellOf(100, "Fortitude"),
                 spellOf(200, "Thorns"),
                 spellOf(201, "Renew"),
                 spellOf(202, "Mark"),
                 spellOf(203, "Shield"),
                 spellOf(300, "Curse of Doom"),
             }) {
            spells[s.id] = s;
        }
        spells[100].rank = "Rank 2";
        spells[300].dispel = 2;
        knownSpells = {100};
    }
    void add(std::uint64_t guid, ow::net::ObjectTypeId type) {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = guid;
        create.objectType = type;
        objects.apply(create);
    }
    void put(std::uint8_t slot, std::uint32_t spell, std::uint64_t caster, std::uint8_t flags = 1) {
        ow::client::Aura a;
        a.slot = {.slot = slot, .spellId = spell, .flags = flags, .caster = caster};
        slots.insert_or_assign(slot, a);
        order.sorted = false;
    }
    // Runs `use` with the context (which only refers to its callables, so they must outlive it).
    template <class F> auto with(const F& use) {
        const auto spell = [&](std::uint32_t id) -> const SpellInfo* {
            const auto it = spells.find(id);
            return it != spells.end() ? &it->second : nullptr;
        };
        const auto known = [&](std::uint32_t id) { return knownSpells.contains(id); };
        const AuraContext ctx{
            .spell = spell,
            .known = known,
            .petSpells = petBook,
            .objects = &objects,
            .player = kPlayer,
            .pet = 0,
            .lists = &lists,
        };
        return use(ctx);
    }
    // The spell the query finds, 0 for none.
    std::uint32_t find(const ow::ui::AuraQuery& q) {
        return with([&](const AuraContext& ctx) {
            const auto* a = findAura(order, slots, q, ctx);
            return a != nullptr ? a->slot.spellId : 0u;
        });
    }
    std::vector<std::uint32_t> list(std::uint8_t filter) {
        std::vector<std::uint32_t> out;
        for (int i = 0;; ++i) {
            ow::ui::AuraQuery q;
            q.index = i;
            q.filter = filter;
            const auto id = find(q);
            if (id == 0) {
                return out;
            }
            out.push_back(id);
        }
    }
};

using Q = ow::ui::AuraQuery;

Q byName(std::string_view name, std::optional<std::string_view> rank = {}, std::uint8_t filter = Q::Helpful) {
    Q q;
    q.name = name;
    q.rank = rank;
    q.filter = filter;
    return q;
}

} // namespace

// expansions; REQUIREs before the uses
TEST_CASE("auras: the player's first, then known spells', then the rest; new ones from the highest slot down") {
    World w;
    w.put(0, 200, kOther);
    w.put(1, 100, kOther); // a spell we know: "ours"
    w.put(2, 201, kPlayer);
    w.put(3, 300, kOther, flag::Negative | 1);
    // From empty, slots 3..0 in turn: [3]; 2 is mine, before everything: [2,3]; 1 is ours, after the last mine:
    // [2,1,3]; 0 goes to the end: [2,1,3,0].
    CHECK(w.list(Q::Helpful) == std::vector<std::uint32_t>{201, 100, 200});
    CHECK(w.list(Q::Harmful) == std::vector<std::uint32_t>{300});
    CHECK(w.order.all.size() == 4);
    CHECK(w.order.all[2].slot == 3);

    // A later aura goes to the end of its group, whatever its slot; what was listed keeps its place.
    w.put(4, 202, kOther);
    CHECK(w.list(Q::Helpful) == std::vector<std::uint32_t>{201, 100, 200, 202});
    // Slot 1 now holds another spell, cast by us: the old entry goes, the new one follows the last of ours.
    w.put(1, 203, kPlayer);
    CHECK(w.list(Q::Helpful) == std::vector<std::uint32_t>{201, 203, 200, 202});
    // An emptied slot's entry goes at the next look.
    w.slots.erase(2);
    w.order.sorted = false;
    CHECK(w.list(Q::Helpful) == std::vector<std::uint32_t>{203, 200, 202});
}

TEST_CASE("auras: a full update lists the others' auras from the highest slot down") {
    World w;
    w.put(0, 200, kOther);
    w.put(4, 202, kOther);
    CHECK(w.list(Q::Helpful) == std::vector<std::uint32_t>{202, 200});
    // Nothing is sorted again without an update.
    w.slots.erase(4);
    CHECK(w.order.sorted);
    CHECK(w.list(Q::Helpful) == std::vector<std::uint32_t>{200}); // the emptied slot's entry is passed over
}

TEST_CASE("auras: our totem's aura counts as ours, a wild one's does not; an owned unit's as mine") {
    World w;
    w.lists.summons = {kTotemEntry};
    w.put(0, 200, kWild);
    w.put(1, 202, kTotem); // created by us: PLAYER lets it through, and it sorts as mine
    w.put(2, 201, kOther);
    CHECK(w.list(Q::Helpful) == std::vector<std::uint32_t>{202, 201, 200});
    CHECK(w.list(Q::Helpful | Q::Player) == std::vector<std::uint32_t>{202});
    w.with([&](const AuraContext& ctx) {
        CHECK_FALSE(auraOurs(ctx, w.slots.at(0)));
        CHECK(auraOurs(ctx, w.slots.at(1)));
        // Someone else's summon of that kind: ours by its kind, not mine.
        w.objects.find(kWild)->setField(uf::UNIT_FIELD_CREATEDBY, static_cast<std::uint32_t>(kOther));
        CHECK(auraOurs(ctx, w.slots.at(0)));
        CHECK_FALSE(auraMine(ctx, w.slots.at(0)));
        return 0;
    });
}

TEST_CASE("auras: by name and rank, and the filter words' bits") {
    World w;
    w.put(0, 100, kOther, flag::Positive | 1);
    w.put(1, 200, kPlayer);
    w.put(2, 300, kOther, flag::Negative | 1);
    CHECK(w.find(byName("Fortitude")) == 100);
    CHECK(w.find(byName("Fortitude", "Rank 2")) == 100);
    CHECK(w.find(byName("Fortitude", "Rank 1")) == 0);
    // 0x0076EA40 upper-cases a-z (0x0076EA09) before comparing: the case does not count.
    CHECK(w.find(byName("fortitude")) == 100);
    CHECK(w.find(byName("FORTITUDE", "rank 2")) == 100);
    CHECK(w.find(byName("Curse of Doom")) == 0); // helpful is the default
    CHECK(w.find(byName("Curse of Doom", {}, Q::Harmful)) == 300);
    CHECK(w.find({}) == 0); // neither an index nor a name
    // The slot's flag 0x10 is "cancelable": CANCELABLE leaves the others out, NOT_CANCELABLE these.
    CHECK(w.list(Q::Helpful | Q::Cancelable) == std::vector<std::uint32_t>{100});
    CHECK(w.list(Q::Helpful | Q::NotCancelable) == std::vector<std::uint32_t>{200});
    CHECK(w.list(Q::Helpful | Q::Player) == std::vector<std::uint32_t>{200});
}

TEST_CASE("auras: the RAID list has the known buffs and the debuffs we can dispel") {
    World w;
    w.put(0, 100, kOther); // known
    w.put(1, 200, kOther);
    w.put(2, 300, kOther, flag::Negative | 1); // dispel type 2, a curse
    CHECK(w.list(Q::Helpful | Q::Raid) == std::vector<std::uint32_t>{100});
    CHECK(w.list(Q::Harmful | Q::Raid).empty());
    w.lists.dispels = {2};
    w.put(2, 300, kOther, flag::Negative | 1);
    CHECK(w.list(Q::Harmful | Q::Raid) == std::vector<std::uint32_t>{300});
    // A known spell on ourselves only (target 1), with an area-aura effect, or with AttributesEx3 0x4000: not there.
    w.spells[100].implicitTargetA[0] = 1;
    w.with([&](const AuraContext& ctx) {
        CHECK_FALSE(auraForRaid(ctx, w.slots.at(0)));
        w.spells[100].implicitTargetA[0] = 21;
        w.spells[100].effect[1] = 65;
        CHECK_FALSE(auraForRaid(ctx, w.slots.at(0)));
        w.spells[100].effect[1] = 0;
        w.spells[100].attributes[3] = 0x4000;
        CHECK_FALSE(auraForRaid(ctx, w.slots.at(0)));
        CHECK_FALSE(auraForRaid(ctx, w.slots.at(1)));
        return 0;
    });
    // The pet's book counts as knowing it (the id's top byte is the autocast state).
    w.petBook = {0xC1000000u | 200u};
    CHECK(w.with([&](const AuraContext& ctx) { return auraForRaid(ctx, w.slots.at(1)); }));
}

TEST_CASE("auras: what is not shown") {
    World w;
    const auto shown = [&](std::uint8_t flags = 1, std::uint64_t caster = kOther) {
        w.put(0, 100, caster, flags);
        return w.with([&](const AuraContext& ctx) { return auraShown(ctx, w.slots.at(0)); });
    };
    auto& s = w.spells[100];
    CHECK(shown());
    s.attributes[0] = 0x80; // hidden on the client
    CHECK_FALSE(shown());
    s.attributes = {};
    s.attributes[1] = 0x10000000; // not in the aura bar
    CHECK_FALSE(shown());
    s.attributes = {};
    s.attributes[0] = 0x40; // a passive ...
    CHECK_FALSE(shown());
    s.effect[2] = 35; // ... unless an area aura
    CHECK(shown());
    s.attributes = {};
    s.attributes[5] = 0x08000000; // not when the unit cast it on itself (the slot's flag 8)
    CHECK(shown());
    CHECK_FALSE(shown(flag::NotCaster | 1));
    s.attributes[5] = 0x10000000; // not when another did
    CHECK_FALSE(shown());
    CHECK(shown(flag::NotCaster | 1));
    s.attributes = {};
    s.attributes[6] = 0x00100000; // its caster only
    CHECK_FALSE(shown());
    CHECK(shown(1, kPlayer));
    s.attributes = {};
    s.requiredAuraVision = 2; // bit 1 of PLAYER_FIELD_BYTES2's top byte
    CHECK_FALSE(shown());
    w.objects.find(kPlayer)->setField(uf::PLAYER_FIELD_BYTES2, 0x02000000u);
    CHECK(shown());
    // A slot with no effect applied, or a spell Spell.dbc does not have, is not listed.
    s.requiredAuraVision = 0;
    w.put(0, 100, kOther, 0);
    w.put(1, 999, kOther);
    CHECK(w.list(Q::Helpful).empty());
}

TEST_CASE("auras: the spellbook's dispel, summon and steal lists; what can be stolen") {
    World w;
    auto cleanse = spellOf(4987, "Cleanse", 38);
    cleanse.miscValue = {4, 3, 1}; // poison, disease, magic
    cleanse.effect = {38, 38, 38};
    cleanse.implicitTargetA = {21, 21, 6}; // the third on an enemy: not a friend's dispel
    auto totem = spellOf(8071, "Stoneskin Totem", 28);
    totem.miscValue[0] = 5873;
    auto steal = spellOf(30449, "Spellsteal", 126);
    steal.miscValue[0] = 1;
    steal.implicitTargetA[0] = 6;
    for (const auto& s : {cleanse, totem, steal}) {
        w.spells[s.id] = s;
    }
    const std::vector<std::uint32_t> known{4987, 8071, 30449, 4987, 12345};
    const auto spell = [&](std::uint32_t id) -> const SpellInfo* {
        const auto it = w.spells.find(id);
        return it != w.spells.end() ? &it->second : nullptr;
    };
    w.lists = playerAuraLists(known, spell, nullptr);
    CHECK(w.lists.dispels == std::vector<std::uint32_t>{4, 3});
    CHECK(w.lists.summons == std::vector<std::uint32_t>{5873});
    CHECK(w.lists.stealMask == 2u); // without SpellDispelType's mask: the type's own bit

    w.spells[100].dispel = 1;
    const auto stealable = [&](std::uint8_t flags = 1) {
        w.put(0, 100, kOther, flags);
        return w.with([&](const AuraContext& ctx) { return auraStealable(ctx, w.slots.at(0)); });
    };
    CHECK(stealable());
    CHECK_FALSE(stealable(flag::Negative | 1));
    w.spells[100].attributes[4] = 0x40;
    CHECK_FALSE(stealable());
    w.spells[100].attributes = {};
    w.spells[100].effect[1] = 35; // an area aura, when that effect is applied
    CHECK(stealable(1));
    CHECK_FALSE(stealable(3));
    w.spells[100].effect[1] = 0;
    w.spells[100].dispel = 2; // a curse: not magic
    CHECK_FALSE(stealable());
}

TEST_CASE("auras: the party record's spell/flag pairs answer a UnitAura query (T-0367)") {
    // 0x006147C0's group branch walks the spell ids in order; flag bit 0x80 is harmful, 0x10 cancelable.
    World w;
    w.spells[201] = spellOf(201, "Renew");
    const std::array<std::uint32_t, 4> spells{100, 300, 201, 100};
    const std::array<std::uint8_t, 4> flags{0x10, 0x80, 0x08, 0x10};
    const auto findParty = [&](const Q& q) {
        return w.with([&](const AuraContext& ctx) { return findPartyAura(spells, flags, q, ctx); });
    };
    CHECK(findParty(Q{}) == -1); // an index and a name are both missing
    CHECK(findParty(byName("Fortitude")) == 0);
    CHECK(findParty(byName("Renew")) == 2);
    CHECK(findParty(byName("Curse of Doom", {}, Q::Harmful)) == 1);
    Q q;
    q.index = 0;
    CHECK(findParty(q) == 0);
    q.index = 1;
    CHECK(findParty(q) == 2); // the harmful spell is not listed for HELPFUL
    q.filter = Q::Harmful;
    q.index = 0;
    CHECK(findParty(q) == 1);
    // CANCELABLE / NOT_CANCELABLE read the party flags' 0x10 bit as they do a slot's.
    q.filter = Q::Helpful | Q::Cancelable;
    q.index = 0;
    CHECK(findParty(q) == 0);
    q.filter = Q::Helpful | Q::NotCancelable;
    q.index = 0;
    CHECK(findParty(q) == 2);
    // RAID keeps a known helpful buff and a harmful spell whose dispel we can remove.
    w.lists.dispels = {2};
    q.filter = Q::Harmful | Q::Raid;
    q.index = 0;
    CHECK(findParty(q) == 1);
    w.lists.dispels.clear();
    CHECK(findParty(q) == -1);
    q.filter = Q::Helpful | Q::Raid;
    q.index = 0;
    CHECK(findParty(q) == 0);
    CHECK(findParty(byName("Renew", {}, Q::Helpful | Q::Raid)) == -1); // Renew is not in our book
    // The client stops at the first empty spell slot rather than skipping holes.
    const std::array<std::uint32_t, 3> holes{100, 0, 300};
    const std::array<std::uint8_t, 3> holeFlags{0x10, 0, 0x80};
    CHECK(w.with([&](const AuraContext& ctx) {
        return findPartyAura(holes, holeFlags, byName("Curse of Doom", {}, Q::Harmful), ctx);
    }) == -1);
}

TEST_CASE("auras: a mage's lists and SpellDispelType out of the client's data" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const Spellbook book(db, fs);
    const auto spell = [&](std::uint32_t id) { return book.find(id); };
    // Remove Curse (475: DISPEL of type 2 on a friend), Spellsteal (30449: STEAL_BENEFICIAL_BUFF of type 1,
    // Magic, whose SpellDispelType mask is 0: its own bit), Stoneskin Totem (8071: SUMMON of creature 5873), Summon
    // Imp (688: SUMMON_PET of 416), Cleanse (4987: DISPEL of 4, 3 and 1, all on a friend). Decoded from Spell.dbc
    // with owtool dbc dump.
    const std::vector<std::uint32_t> known{475, 30449, 8071, 688, 4987, 133};
    const auto lists = playerAuraLists(known, spell, &db);
    CHECK(lists.dispels == std::vector<std::uint32_t>{2, 4, 3, 1});
    CHECK(lists.stealMask == 2u);
    CHECK(lists.summons == std::vector<std::uint32_t>{5873, 416});
    // SpellDispelType.dbc as dumped (owtool dbc dump): 1 "Magic" mask 0 immunity 1 "Magic"; 7 "All(M+C+D+P)"
    // mask 30 immunity 0 ""; 9 "Enrage" immunity 1 with no internal name.
    using D = ow::db::schema::SpellDispelType;
    const auto types = db.table<D>();
    REQUIRE(types);
    const auto magic = types->get().find(1);
    REQUIRE(magic);
    CHECK(magic->getUInt32(D::kMask) == 0);
    CHECK(magic->getUInt32(D::kImmunityPossible) == 1);
    CHECK(magic->getString(D::kInternalName) == "Magic");
    const auto all = types->get().find(7);
    REQUIRE(all);
    CHECK(all->getUInt32(D::kMask) == 30);
    CHECK(all->getUInt32(D::kImmunityPossible) == 0);
    const auto enrage = types->get().find(9);
    REQUIRE(enrage);
    CHECK(enrage->getUInt32(D::kImmunityPossible) == 1);
    CHECK(enrage->getString(D::kInternalName).empty());
    // Frost Nova (122) is Magic; Arcane Intellect (1459) a buff shown on anyone.
    REQUIRE(book.find(122));
    CHECK(book.find(122)->dispel == 1);
    REQUIRE(book.find(1459));
    CHECK(book.find(1459)->dispel == 1);
}
