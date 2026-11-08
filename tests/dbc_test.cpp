#include "test_env.hpp"

#include "ow/db/database.hpp"
#include "ow/db/dbc.hpp"
#include "ow/db/dbc_columns.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <string_view>
#include <vector>

namespace {

struct TestSchema {
    static constexpr std::uint32_t kFieldCount = 3;
    static constexpr std::uint32_t kRecordSize = 12;
};

// Helper to create a synthetic valid WDBC buffer in memory.
std::vector<std::uint8_t> createSyntheticDbc() {
    // 2 records, 3 fields (uint32 id, float value, uint32 strOff), recordSize = 12
    // Strings: "\0TestString\0Second\0" (size = 19)
    // The literal's embedded NULs and its terminator are the string block's payload, and sizeof
    // is its size.
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays) the payload is counted with sizeof(strings)
    const char strings[] = "\0TestString\0Second\0";
    const std::uint32_t stringBlockSize = sizeof(strings);

    ow::db::DbcHeader hdr{
        .magic = 0x43424457, // 'WDBC'
        .recordCount = 2,
        .fieldCount = 3,
        .recordSize = 12,
        .stringBlockSize = stringBlockSize,
    };

    std::vector<std::uint8_t> buf;
    buf.resize(sizeof(hdr) + (std::size_t{hdr.recordCount} * hdr.recordSize) + hdr.stringBlockSize);

    std::memcpy(buf.data(), &hdr, sizeof(hdr));

    // Record 0: id=42, value=3.14f, strOff=1 ("TestString")
    std::uint8_t* r0 = buf.data() + sizeof(hdr);
    std::uint32_t id0 = 42;
    float val0 = 3.14f;
    std::uint32_t str0 = 1;
    std::memcpy(r0, &id0, 4);
    std::memcpy(r0 + 4, &val0, 4);
    std::memcpy(r0 + 8, &str0, 4);

    // Record 1: id=100, value=-1.0f, strOff=12 ("Second")
    std::uint8_t* r1 = r0 + 12;
    std::uint32_t id1 = 100;
    float val1 = -1.0f;
    std::uint32_t str1 = 12;
    std::memcpy(r1, &id1, 4);
    std::memcpy(r1 + 4, &val1, 4);
    std::memcpy(r1 + 8, &str1, 4);

    // String block
    std::memcpy(buf.data() + sizeof(hdr) + 24, strings, stringBlockSize);

    return buf;
}

} // namespace

// NOLINTBEGIN(bugprone-throwing-static-initialization,cert-err58-cpp) doctest: TEST_CASEs are statics
// A header can claim billions of fields with nothing behind them: recordCount 0, recordSize 0 and
// fieldCount 0x40000000 still add up to the 20-byte header, so load() accepts the file (the size
// check is what ties the records to the data). Comparing recordSize against fieldCount * 4 in 32-bit
// arithmetic then wrapped to 0, the guard passed, and the columns vector asked for ~12 GB.
TEST_CASE("dbc: a header claiming billions of fields yields no columns") {
    const ow::db::DbcHeader hdr{
        .magic = 0x43424457,
        .recordCount = 0,
        .fieldCount = 0x40000000u,
        .recordSize = 0,
        .stringBlockSize = 0,
    };
    std::vector<std::uint8_t> buf(sizeof(hdr));
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    const auto file = ow::db::DbcFile::load(std::move(buf));
    REQUIRE(file.has_value());
    CHECK(ow::db::inferColumnTypes(*file).empty());
}

TEST_CASE("dbc: columns are bounded by what a record can hold, not by the header's field count") {
    // Two records of one 4-byte field each, but the header claims three fields (CharStartOutfit.dbc has
    // 77 fields in 296 bytes, so this is what a shipped table looks like). Only the first column exists.
    const ow::db::DbcHeader hdr{
        .magic = 0x43424457,
        .recordCount = 2,
        .fieldCount = 3,
        .recordSize = 4,
        .stringBlockSize = 1,
    };
    std::vector<std::uint8_t> buf(sizeof(hdr) + 8 + 1, 0);
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    const auto file = ow::db::DbcFile::load(std::move(buf));
    REQUIRE(file.has_value());
    const auto types = ow::db::inferColumnTypes(*file);
    REQUIRE(types.size() == 1); // not 3: fields 2 and 3 have no bytes behind them

    // A record with no room for a 4-byte field at all (CharBaseInfo.dbc: 2 fields in 2 bytes).
    const ow::db::DbcHeader tiny{
        .magic = 0x43424457,
        .recordCount = 1,
        .fieldCount = 2,
        .recordSize = 2,
        .stringBlockSize = 1,
    };
    std::vector<std::uint8_t> tinyBuf(sizeof(tiny) + 3, 0);
    std::memcpy(tinyBuf.data(), &tiny, sizeof(tiny));
    const auto tinyFile = ow::db::DbcFile::load(std::move(tinyBuf));
    REQUIRE(tinyFile.has_value());
    CHECK(ow::db::inferColumnTypes(*tinyFile).empty());
}

TEST_CASE("dbc: a string field stops at the block's end when there is no terminator") {
    // The string block is "ab" with no NUL: a view built as {data + off} would send the caller
    // scanning past the end of the file.
    const ow::db::DbcHeader hdr{
        .magic = 0x43424457,
        .recordCount = 1,
        .fieldCount = 1,
        .recordSize = 4,
        .stringBlockSize = 2,
    };
    std::vector<std::uint8_t> buf(sizeof(hdr) + 4 + 2, 0);
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    const std::uint32_t strOff = 1;
    std::memcpy(buf.data() + sizeof(hdr), &strOff, 4);
    buf[sizeof(hdr) + 4] = 'a';
    buf[sizeof(hdr) + 5] = 'b'; // no NUL anywhere
    const auto file = ow::db::DbcFile::load(std::move(buf));
    REQUIRE(file.has_value());
    const auto rec = file->record(0);
    const auto text = rec.getString(0);
    CHECK(text == "b");
    // An offset past the block is empty, and the NUL one before the text is not part of it.
    CHECK(rec.getString(0).data() == file->stringBlock().data() + 1);
    CHECK(rec.getString(0).size() == 1);
}

TEST_CASE("dbc: a field read past the record gives 0 instead of reading past it") {
    const auto file = ow::db::DbcFile::load(createSyntheticDbc());
    REQUIRE(file.has_value());
    const auto rec = file->record(0);
    REQUIRE(rec.size() == 12);
    CHECK(rec.getUInt32(0) == 42);
    CHECK(rec.getFloat(4) == doctest::Approx(3.14f));
    // 12..15 is past the record; 13 is not even a whole field.
    CHECK(rec.getUInt32(12) == 0);
    CHECK(rec.getInt32(13) == 0);
    CHECK(rec.getFloat(100) == 0.0f);
    CHECK(rec.getUInt8(12) == 0);
    CHECK(rec.getUInt8(0) == 42); // the record's own bytes are still readable
    // And a string field read with a bad offset is empty rather than a wild view.
    CHECK(rec.getString(12).empty());
}

TEST_CASE("dbc: the shipped tables whose field count disagrees with their record size infer cleanly" *
          doctest::skip(!ow::test::clientDir())) {
    // 5 of the 246 client tables are packed: CharStartOutfit.dbc (77 fields in 296 bytes),
    // SpellChainEffects.dbc (48 in 177), CharBaseInfo.dbc (2 in 2), PowerDisplay.dbc (6 in 15) and
    // SpellItemEnchantmentCondition.dbc (31 in 64). Inference must stop at the record, not at the header.
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    for (const char* name : {"CharStartOutfit.dbc", "SpellChainEffects.dbc", "CharBaseInfo.dbc", "PowerDisplay.dbc",
                             "SpellItemEnchantmentCondition.dbc"}) {
        const auto data = fs.read(std::string("DBFilesClient\\") + name);
        REQUIRE(data.has_value());
        const auto file = ow::db::DbcFile::load(*data);
        REQUIRE(file.has_value());
        const auto types = ow::db::inferColumnTypes(*file);
        CHECK(types.size() <= file->recordSize() / 4);
    }
}

TEST_CASE("dbc: loads synthetic valid WDBC buffer") {
    auto buf = createSyntheticDbc();
    auto result = ow::db::DbcFile::load(std::move(buf));
    REQUIRE(result.has_value());

    const auto& dbc = *result;
    CHECK(dbc.recordCount() == 2);
    CHECK(dbc.fieldCount() == 3);
    CHECK(dbc.recordSize() == 12);
    CHECK(dbc.stringBlockSize() == 20);

    // Record 0
    auto const rec0 = dbc.record(0);
    CHECK(rec0.getUInt32(0) == 42);
    CHECK(rec0.getInt32(0) == 42);
    CHECK(rec0.getFloat(4) == doctest::Approx(3.14f));
    CHECK(rec0.getString(8) == "TestString");

    // Record 1
    auto const rec1 = dbc.record(1);
    CHECK(rec1.getUInt32(0) == 100);
    CHECK(rec1.getFloat(4) == doctest::Approx(-1.0f));
    CHECK(rec1.getString(8) == "Second");
}

TEST_CASE("dbc: rejects invalid buffers") {
    // Too small
    std::vector<std::uint8_t> tooSmall(10, 0);
    CHECK(ow::db::DbcFile::load(std::move(tooSmall)).error() == ow::db::DbcError::TooSmall);

    // Bad magic
    auto badMagic = createSyntheticDbc();
    badMagic[0] = 'X';
    CHECK(ow::db::DbcFile::load(std::move(badMagic)).error() == ow::db::DbcError::BadMagic);

    // Truncated (size mismatch)
    auto truncated = createSyntheticDbc();
    truncated.pop_back();
    CHECK(ow::db::DbcFile::load(std::move(truncated)).error() == ow::db::DbcError::SizeMismatch);

    // Extra bytes (size mismatch)
    auto extra = createSyntheticDbc();
    extra.push_back(0);
    CHECK(ow::db::DbcFile::load(std::move(extra)).error() == ow::db::DbcError::SizeMismatch);
}

TEST_CASE("dbc: RecordView bounds check on string offsets") {
    auto buf = createSyntheticDbc();
    auto result = ow::db::DbcFile::load(std::move(buf));
    REQUIRE(result.has_value());

    auto const rec = result->record(0);
    // Offset 0 has id=42, which is > stringBlockSize (19). getString should return empty.
    CHECK(rec.getString(0).empty());
}

TEST_CASE("dbc: DbcStore indexed lookup") {
    ow::db::DbcStore<TestSchema> store;
    auto const res = store.load(createSyntheticDbc());
    REQUIRE(res.has_value());
    CHECK(store.size() == 2);
    CHECK(store.loaded());

    // Find existing records
    auto r42 = store.find(42);
    REQUIRE(r42.has_value());
    CHECK(r42->getString(8) == "TestString"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 247.

    auto r100 = store.find(100);
    REQUIRE(r100.has_value());
    CHECK(r100->getString(8) == "Second"); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 251.

    // Non-existent ID
    CHECK_FALSE(store.find(999).has_value());

    // Iteration
    std::vector<std::uint32_t> ids;
    for (auto const rec : store) {
        ids.push_back(rec.getUInt32(0));
    }
    CHECK(ids.size() == 2);
    CHECK(ids[0] == 42);
    CHECK(ids[1] == 100);
}

TEST_CASE("dbc: spot-checks on real client data" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);

    // Map.dbc spot-check: ID 0 = "Azeroth" (Eastern Kingdoms)
    {
        auto data = fs.read("DBFilesClient\\Map.dbc");
        REQUIRE(data.has_value());

        ow::db::DbcStore<ow::db::schema::Map> maps;
        auto const err = maps.load(std::move(*data));
        REQUIRE(err.has_value());

        auto azeroth = maps.find(0);
        REQUIRE(azeroth.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 281.
        CHECK(azeroth->getString(ow::db::schema::Map::kDirectory) == "Azeroth");
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 281.
        CHECK(azeroth->getLocString(ow::db::schema::Map::kMapName, ow::db::Locale::EnUs) == "Eastern Kingdoms");

        // Map ID 1 = Kalimdor
        auto kalimdor = maps.find(1);
        REQUIRE(kalimdor.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 289.
        CHECK(kalimdor->getString(ow::db::schema::Map::kDirectory) == "Kalimdor");
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 289.
        CHECK(kalimdor->getLocString(ow::db::schema::Map::kMapName, ow::db::Locale::EnUs) == "Kalimdor");
    }

    // ChrClasses.dbc spot-check: ID 1 = Warrior
    {
        auto data = fs.read("DBFilesClient\\ChrClasses.dbc");
        REQUIRE(data.has_value());

        ow::db::DbcStore<ow::db::schema::ChrClasses> classes;
        REQUIRE(classes.load(std::move(*data)).has_value());

        auto warrior = classes.find(1);
        REQUIRE(warrior.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 305.
        CHECK(warrior->getString(ow::db::schema::ChrClasses::kFilename) == "WARRIOR");
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 305.
        CHECK(warrior->getLocString(ow::db::schema::ChrClasses::kName, ow::db::Locale::EnUs) == "Warrior");
    }

    // ChrRaces.dbc spot-check: ID 1 = Human
    {
        auto data = fs.read("DBFilesClient\\ChrRaces.dbc");
        REQUIRE(data.has_value());

        ow::db::DbcStore<ow::db::schema::ChrRaces> races;
        REQUIRE(races.load(std::move(*data)).has_value());

        auto human = races.find(1);
        REQUIRE(human.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 321.
        CHECK(human->getString(ow::db::schema::ChrRaces::kClientFileString) == "Human");
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 321.
        CHECK(human->getLocString(ow::db::schema::ChrRaces::kName, ow::db::Locale::EnUs) == "Human");
    }

    // AreaTable.dbc spot-check: ID 1 = Dun Morogh
    {
        auto data = fs.read("DBFilesClient\\AreaTable.dbc");
        REQUIRE(data.has_value());

        ow::db::DbcStore<ow::db::schema::AreaTable> areas;
        REQUIRE(areas.load(std::move(*data)).has_value());

        auto dunMorogh = areas.find(1);
        REQUIRE(dunMorogh.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 337.
        CHECK(dunMorogh->getLocString(ow::db::schema::AreaTable::kAreaName, ow::db::Locale::EnUs) == "Dun Morogh");
    }

    // Spell.dbc spot-check: ID 133 = Fireball (Rank 1). The fields on both sides of the 64-bit stance
    // masks and of the four locstrings, which is where the pre-3.3.5 layout went wrong (T-0112).
    {
        auto data = fs.read("DBFilesClient\\Spell.dbc");
        REQUIRE(data.has_value());

        using S = ow::db::schema::Spell;
        ow::db::DbcStore<S> spells;
        REQUIRE(spells.load(std::move(*data)).has_value());

        auto fireball = spells.find(133);
        REQUIRE(fireball.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kCastingTimeIndex) == 16);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kRangeIndex) == 35);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getFloat(S::kSpeed) == doctest::Approx(24.0f));
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kEffect0) == 2);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kEffect0 + 4) == 6);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kEffectApplyAuraName0 + 4) == 3);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kEffectAmplitude0 + 4) == 2000);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kSpellIconId) == 185);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getLocString(S::kSpellName) == "Fireball");
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getLocString(S::kRank) == "Rank 1");
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getLocString(S::kDescription)
                  .starts_with(
                      "Hurls a fiery ball")); // NOLINT(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kStartRecoveryCategory) == 133);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kStartRecoveryTime) == 1500);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kSpellFamilyName) == 3);
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 353.
        CHECK(fireball->getUInt32(S::kSchoolMask) == 4);
    }
    // What Fireball's indices point at.
    {
        namespace sc = ow::db::schema;
        auto times = fs.read("DBFilesClient\\SpellCastTimes.dbc");
        auto ranges = fs.read("DBFilesClient\\SpellRange.dbc");
        auto icons = fs.read("DBFilesClient\\SpellIcon.dbc");
        REQUIRE((times && ranges && icons));
        ow::db::DbcStore<sc::SpellCastTimes> castTimes;
        ow::db::DbcStore<sc::SpellRange> spellRanges;
        ow::db::DbcStore<sc::SpellIcon> spellIcons;
        REQUIRE(castTimes.load(std::move(*times)).has_value());
        REQUIRE(spellRanges.load(std::move(*ranges)).has_value());
        REQUIRE(spellIcons.load(std::move(*icons)).has_value());
        const auto t = castTimes.find(16);
        REQUIRE(t.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 401.
        CHECK(t->getInt32(sc::SpellCastTimes::kBase) == 1500);
        const auto r = spellRanges.find(35);
        REQUIRE(r.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 405.
        CHECK(r->getFloat(sc::SpellRange::kRangeMax0) == doctest::Approx(35.0f));
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 405.
        CHECK(r->getLocString(sc::SpellRange::kDisplayName) == "Medium-Long Range");
        const auto i = spellIcons.find(185);
        REQUIRE(i.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 411.
        CHECK(i->getString(sc::SpellIcon::kTextureFilename) == "Interface\\Icons\\Spell_Fire_FlameBolt");
        // line 410.
    }
}

TEST_CASE("dbc: all 245 DBCs load and match schema record sizes" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);

    std::size_t loadedCount = 0;
    std::size_t removedCount = 0;

    for (const auto& schemaEntry : ow::db::schema::kAllSchemas) {
        std::string path = "DBFilesClient\\";
        path += schemaEntry.filename;

        auto data = fs.read(path);
        if (schemaEntry.recordSize == 0) {
            // CharVariations.dbc: patch-enUS.MPQ deletes it (an MPQ delete marker), so it does not exist.
            CHECK_FALSE(data.has_value());
            ++removedCount;
            continue;
        }
        REQUIRE_MESSAGE(data.has_value(), "Missing DBC file in client: ", schemaEntry.filename);

        auto dbc = ow::db::DbcFile::load(std::move(*data));
        REQUIRE_MESSAGE(dbc.has_value(), "Failed to load DBC: ", schemaEntry.filename);

        // Acceptance criteria: every DBC loads with matching record size and field count!
        CHECK_MESSAGE(dbc->fieldCount() == schemaEntry.fieldCount, "Field count mismatch in ", schemaEntry.filename);
        CHECK_MESSAGE(dbc->recordSize() == schemaEntry.recordSize, "Record size mismatch in ", schemaEntry.filename);

        ++loadedCount;
    }

    // 245 DBCs load; the 246th name the archives list (CharVariations.dbc) is deleted by a patch.
    CHECK(loadedCount == 245);
    CHECK(removedCount == 1);
    CHECK(loadedCount + removedCount == 246);
}

namespace {
// A table that no client ships, to exercise the failure paths.
struct MissingSchema {
    static constexpr const char* kDbcFile = "NoSuchTable.dbc";
    static constexpr std::uint32_t kFieldCount = 0;
    static constexpr std::uint32_t kRecordSize = 0;
};
} // namespace

TEST_CASE("database: a missing table is an error naming the file, every time") {
    const ow::vfs::FileSystem empty; // nothing mounted
    const ow::db::Database db(empty);
    auto maps = db.table<ow::db::schema::Map>();
    REQUIRE_FALSE(maps.has_value());
    CHECK(maps.error() == "Map.dbc not found");
    CHECK(db.table<ow::db::schema::Map>().error() == "Map.dbc not found"); // remembered, not retried
    CHECK_FALSE(ow::db::loadDbc<ow::db::schema::Map>(empty).has_value());
}

TEST_CASE("database: tables are loaded once and shared" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);

    auto first = db.table<ow::db::schema::Map>();
    REQUIRE(first.has_value());
    auto second = db.table<ow::db::schema::Map>();
    REQUIRE(second.has_value());
    CHECK(&first->get() == &second->get()); // the same store, not a second copy
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) TEST_CASE REQUIRE line 479.
    CHECK(first->get().find(1)->getString(ow::db::schema::Map::kDirectory) == "Kalimdor");

    auto both = db.tables<ow::db::schema::Map, ow::db::schema::ChrRaces>();
    REQUIRE(both.has_value());
    const auto& [maps, races] = *both;
    CHECK(&maps == &first->get());
    CHECK(races.find(1).has_value());

    // All or nothing, and the error is the first failing table's.
    auto partial = db.tables<ow::db::schema::Map, MissingSchema, ow::db::schema::ChrRaces>();
    REQUIRE_FALSE(partial.has_value());
    CHECK(partial.error() == "NoSuchTable.dbc not found");
}

namespace {
// A one-row-per-value DBC with a single column, for column inference.
std::expected<ow::db::DbcFile, ow::db::DbcError> singleColumnDbc(std::span<const std::uint32_t> values,
                                                                 std::string_view strings) {
    const ow::db::DbcHeader hdr{
        .magic = 0x43424457,
        .recordCount = static_cast<std::uint32_t>(values.size()),
        .fieldCount = 1,
        .recordSize = 4,
        .stringBlockSize = static_cast<std::uint32_t>(strings.size()),
    };
    std::vector<std::uint8_t> buf(sizeof(hdr) + values.size_bytes() + strings.size());
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    std::memcpy(buf.data() + sizeof(hdr), values.data(), values.size_bytes());
    std::memcpy(buf.data() + sizeof(hdr) + values.size_bytes(), strings.data(), strings.size());
    return ow::db::DbcFile::load(std::move(buf));
}

ow::db::ColumnType inferSingle(std::span<const std::uint32_t> values, std::string_view strings) {
    const auto dbc = singleColumnDbc(values, strings);
    REQUIRE(dbc.has_value());
    const auto types = ow::db::inferColumnTypes(*dbc);
    REQUIRE(types.size() == 1);
    return types[0];
}
} // namespace

TEST_CASE("dbc: column types are inferred from the whole column") {
    using enum ow::db::ColumnType;
    const auto synthetic = ow::db::DbcFile::load(createSyntheticDbc());
    REQUIRE(synthetic.has_value());
    CHECK(ow::db::inferColumnTypes(*synthetic) == std::vector{Int, Float, String});

    constexpr std::string_view kBlock{"\0Ab\0Second line\nthird\0", 22}; // without the literal's own terminator
    // A flag that is always 1 points at "Ab" by accident; one repeated small value is not evidence.
    CHECK(inferSingle(std::array<std::uint32_t, 3>{0, 1, 1}, kBlock) == Int);
    // Two different string starts are, even when both are small; newlines are allowed in text.
    CHECK(inferSingle(std::array<std::uint32_t, 3>{1, 0, 4}, kBlock) == String);
    // 2 is inside "Ab", so the column is not strings even though 1 and 4 are.
    CHECK(inferSingle(std::array<std::uint32_t, 3>{1, 2, 4}, kBlock) == Int);
    CHECK(inferSingle(std::array<std::uint32_t, 2>{0xFFFFFFFF, 3}, kBlock) == Int);            // -1 and a count
    CHECK(inferSingle(std::array<std::uint32_t, 2>{0x3F800000, 0xC2C80000}, kBlock) == Float); // 1.0, -100.0
    CHECK(inferSingle(std::array<std::uint32_t, 2>{0, 0}, kBlock) == Int);
    // Out-of-block offsets are integers.
    CHECK(inferSingle(std::array<std::uint32_t, 2>{1, 400}, kBlock) == Int);
}

TEST_CASE("dbc: inferred column types on real client data" * doctest::skip(!ow::test::clientDir())) {
    using enum ow::db::ColumnType;
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const auto types = [&](std::string_view name) {
        auto data = fs.read(std::string("DBFilesClient\\") + std::string(name));
        REQUIRE(data.has_value());
        auto dbc = ow::db::DbcFile::load(std::move(*data));
        REQUIRE(dbc.has_value());
        return ow::db::inferColumnTypes(*dbc);
    };
    namespace schema = ow::db::schema;

    CHECK(types("Item.dbc") == std::vector<ow::db::ColumnType>(8, Int)); // T-0094's acceptance case

    const auto area = types("AreaTable.dbc");
    REQUIRE(area.size() == schema::AreaTable::kFieldCount);
    CHECK(area[schema::AreaTable::kAreaName / 4] == String);
    CHECK(area[schema::AreaTable::kMinElevation / 4] == Float);
    CHECK(area[schema::AreaTable::kAmbientMultiplier / 4] == Float);
    CHECK(area[schema::AreaTable::kLightId / 4] == Int);

    const auto map = types("Map.dbc");
    CHECK(map[schema::Map::kDirectory / 4] == String);
    CHECK(map[schema::Map::kMapName / 4] == String);
    CHECK(map[23] == String); // the Alliance description: multi-line text

    // Spell: speed, then name, rank, description and tooltip (enUS slots; 3.3.5 layout).
    const auto spell = types("Spell.dbc");
    CHECK(spell[schema::Spell::kSpeed / 4] == Float);
    for (const std::uint32_t field :
         {schema::Spell::kSpellName, schema::Spell::kRank, schema::Spell::kDescription, schema::Spell::kToolTip})
        CHECK(spell[field / 4] == String);
}

// ChrRaces' mixed schema misclassified in the T-0117 front end: IDs and flags whose values land in
// the string block printed as text ("RMAL" is offset 12 inside "NORMAL"). The dump must print them
// as the numbers they are, and only the schema's string/locstring columns as strings.
// Sources for the expected types (independent of our inference): wowdev.wiki/DB/ChrRaces and
// /DB/ChrClasses (3.3.5 field types), cross-checked against db::schema's named constants.
TEST_CASE("dbc: ChrRaces and ChrClasses dumps use the schema's declared types" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    namespace schema = ow::db::schema;
    using ow::db::ColumnType;

    // Red on master: the empty locale slots of the locstrings inferred as Int (every value 0), the
    // masks and the numeric columns the inference already got right.
    const auto types = [&](std::string_view name) {
        auto data = fs.read(std::string("DBFilesClient\\") + std::string(name));
        REQUIRE(data.has_value());
        auto dbc = ow::db::DbcFile::load(std::move(*data));
        REQUIRE(dbc.has_value());
        return ow::db::columnTypes(*dbc, std::string("DBFilesClient\\") + std::string(name));
    };

    const auto races = types("ChrRaces.dbc");
    REQUIRE(races.size() == schema::ChrRaces::kRecordSize / 4);
    // kClientPrefix, kClientFileString, the three customization strings.
    CHECK(races[schema::ChrRaces::kClientPrefix / 4] == ColumnType::String);
    CHECK(races[schema::ChrRaces::kClientFileString / 4] == ColumnType::String);
    for (const std::uint32_t field :
         {schema::ChrRaces::kFacialHairCustomization0, schema::ChrRaces::kFacialHairCustomization1,
          schema::ChrRaces::kHairCustomization})
        CHECK(races[field / 4] == ColumnType::String);
    // The locstrings: every locale slot is a string offset (wowdev: 16 locales + 1 mask column).
    for (const std::uint32_t base :
         {schema::ChrRaces::kName, schema::ChrRaces::kNameFemale, schema::ChrRaces::kNameMale}) {
        for (std::uint32_t locale = 0; locale < ow::db::kLocStringFieldCount - 1; ++locale)
            CHECK_MESSAGE(races[base / 4 + locale] == ColumnType::String, "ChrRaces locstring slot ", base, "+",
                          locale * 4);
        CHECK(races[base / 4 + ow::db::kLocStringFieldCount - 1] == ColumnType::Int); // the mask
    }
    // The numeric columns: kId, kFlags, display ids, kBaseLanguage, kCreatureType etc. Values like 12
    // point mid-string into the block ("NORMAL" -> "RMAL"); they must not print as text.
    for (std::size_t const column : {0, 1, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13, 68}) {
        CHECK(races[column] == ColumnType::Int);
    }

    const auto classes = types("ChrClasses.dbc");
    REQUIRE(classes.size() == schema::ChrClasses::kRecordSize / 4);
    CHECK(classes[0] == ColumnType::Int);
    CHECK(classes[schema::ChrClasses::kPowerType / 4] == ColumnType::Int);
    CHECK(classes[schema::ChrClasses::kPetNameToken / 4] == ColumnType::String);
    CHECK(classes[schema::ChrClasses::kFilename / 4] == ColumnType::String);
    for (const std::uint32_t base :
         {schema::ChrClasses::kName, schema::ChrClasses::kNameFemale, schema::ChrClasses::kNameMale})
        for (std::uint32_t locale = 0; locale < ow::db::kLocStringFieldCount - 1; ++locale)
            CHECK_MESSAGE(classes[base / 4 + locale] == ColumnType::String, "ChrClasses locstring slot ", base, "+",
                          locale * 4);
    CHECK(classes[schema::ChrClasses::kName / 4 + ow::db::kLocStringFieldCount - 1] == ColumnType::Int);

    // The second file's layout must agree with the first: both name/female/male locstrings end in an
    // int mask at the same relative position (wowdev's locstring convention), and both carry their
    // string fields where db::schema says they are.
    SUBCASE("the two files' schemas agree on the locstring convention") {
        for (const std::uint32_t base :
             {schema::ChrRaces::kName, schema::ChrRaces::kNameFemale, schema::ChrRaces::kNameMale}) {
            CHECK(races[base / 4] == ColumnType::String);           // enUS (and enGB)
            CHECK(races[base / 4 + 68 / 4 - 1] == ColumnType::Int); // the mask
        }
        for (const std::uint32_t base :
             {schema::ChrClasses::kName, schema::ChrClasses::kNameFemale, schema::ChrClasses::kNameMale}) {
            CHECK(classes[base / 4] == ColumnType::String);
            CHECK(classes[base / 4 + 68 / 4 - 1] == ColumnType::Int);
        }
    }
}

// Tables without a declared layout keep their inferred types.
TEST_CASE("dbc: a table with no declared layout falls back to inference" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    auto data = fs.read("DBFilesClient\\Map.dbc");
    REQUIRE(data.has_value());
    auto dbc = ow::db::DbcFile::load(std::move(*data));
    REQUIRE(dbc.has_value());
    const auto declared = ow::db::columnTypes(*dbc, "DBFilesClient\\Map.dbc");
    CHECK(declared == ow::db::inferColumnTypes(*dbc));
}

// The synthetic file has no layout either, and an unknown filename must not find one.
TEST_CASE("dbc: unknown filenames never match a declared layout") {
    const auto file = ow::db::DbcFile::load(createSyntheticDbc());
    REQUIRE(file.has_value());
    const auto declared = ow::db::columnTypes(*file, "Test.dbc");
    CHECK(declared == ow::db::inferColumnTypes(*file));
}

// A mixed schema must not print an integer as text: the T-0117 ChrRaces case. The dump's field
// types come from the schema, so a column the schema says is a string prints as one only there.
TEST_CASE("dbc: the schema's declared layout wins for tables that have one") {
    // ChrRaces.dbc without any real data: 69 int columns of 0. Inference alone reports all-zero
    // columns as Int; the declared layout must mark the locstring/string columns.
    const ow::db::DbcHeader hdr{
        .magic = 0x43424457,
        .recordCount = 2,
        .fieldCount = 69,
        .recordSize = 276,
        .stringBlockSize = 1,
    };
    std::vector<std::uint8_t> buf(sizeof(hdr) + (2UZ * 276) + 1, 0);
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    const auto file = ow::db::DbcFile::load(std::move(buf));
    REQUIRE(file.has_value());
    const auto types = ow::db::columnTypes(*file, "DBFilesClient\\ChrRaces.dbc");
    REQUIRE(types.size() == 69);
    namespace schema = ow::db::schema;
    CHECK(types[schema::ChrRaces::kClientPrefix / 4] == ow::db::ColumnType::String);
    CHECK(types[schema::ChrRaces::kName / 4] == ow::db::ColumnType::String);
    CHECK(types[0] == ow::db::ColumnType::Int);
    // MPQ paths are case-insensitive, so the lookup is too.
    CHECK(ow::db::columnTypes(*file, "dbfilesclient/chrraces.DBC") == types);
    CHECK(ow::db::findTableLayout("CHRCLASSES.dbc") == ow::db::findTableLayout("ChrClasses.dbc"));
    CHECK(ow::db::findTableLayout("DBFilesClientChrRaces.dbc") == nullptr);
}
// NOLINTEND(bugprone-throwing-static-initialization,cert-err58-cpp)
