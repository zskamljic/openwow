// Macros (T-0195): the account data packets, the macros-cache format (0x005668F0), reading a macro's lines, and
// Session fetching and keeping the macros.

#include "session_fixture.hpp"
#include "test_env.hpp"

#include "ow/app/macro.hpp"
#include "ow/client/macros.hpp"
#include "ow/core/bytes.hpp"
#include "ow/db/database.hpp"
#include "ow/net/account_data.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/spell.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>
#include <zlib.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using namespace ow::net;

namespace {

constexpr std::string_view kMacros = "MACRO 16777217 \"Hello\" INV_Misc_QuestionMark\r\n"
                                     "#showtooltip\r\n"
                                     "/say hello there\r\n"
                                     "/cast Fireball\r\n"
                                     "END\r\n"
                                     "MACRO 16777218 \"Empty\" Ability_Ambush\r\n"
                                     "END\r\n";

// SMSG_UPDATE_ACCOUNT_DATA as the server sends a stored file: guid, type, time, size, zlib data.
std::vector<std::uint8_t> updateAccountData(std::uint64_t guid, std::uint32_t type, std::string_view text) {
    std::vector<std::uint8_t> packed(compressBound(static_cast<uLong>(text.size())));
    auto packedLen = static_cast<uLongf>(packed.size());
    REQUIRE(compress(packed.data(), &packedLen, ow::core::asBytes(text).data(), static_cast<uLong>(text.size())) ==
            Z_OK);
    packed.resize(packedLen);
    ow::core::ByteWriter w;
    w.put(guid).put(type).put(std::uint32_t{1792700000}).put(static_cast<std::uint32_t>(text.size()));
    w.bytes(packed);
    return std::move(w).data();
}

} // namespace

TEST_CASE("account data: SMSG_ACCOUNT_DATA_TIMES lists one time per type in its mask") {
    // The original's capture at login: server time, 1, mask 0x15 (types 0, 2, 4), three times of 0.
    const std::vector<std::uint8_t> login{
        0xa5, 0xef, 0xc9, 0x6a, 0x01, 0x15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    };
    const auto times = parseAccountDataTimes(login);
    REQUIRE(times);
    CHECK(times->serverTime == 0x6ac9efa5);
    CHECK(times->mask == 0x15);
    CHECK(times->times[account_data::kGlobalMacros] == 0);
    CHECK_FALSE(parseAccountDataTimes(std::span(login).first(login.size() - 1)));
    CHECK(buildRequestAccountData(account_data::kCharacterMacros) == std::vector<std::uint8_t>{5, 0, 0, 0});
}

TEST_CASE("account data: SMSG_UPDATE_ACCOUNT_DATA inflates the file") {
    const auto data = parseUpdateAccountData(updateAccountData(0x3EB, account_data::kCharacterMacros, kMacros));
    REQUIRE(data);
    CHECK(data->guid == 0x3EB);
    CHECK(data->type == account_data::kCharacterMacros);
    CHECK(data->text == kMacros);
    // A stored empty file is size 0 and no data.
    ow::core::ByteWriter empty;
    empty.put(std::uint64_t{0}).put(account_data::kGlobalMacros).put(std::uint32_t{0}).put(std::uint32_t{0});
    const auto none = parseUpdateAccountData(std::move(empty).data());
    REQUIRE(none);
    CHECK(none->text.empty());
    // An unknown type, and data that does not inflate to the size it claims, are refused.
    CHECK_FALSE(parseUpdateAccountData(updateAccountData(0, 9, kMacros)));
    auto lying = updateAccountData(0, account_data::kGlobalMacros, kMacros);
    lying[16] = 0xFF; // the size's low byte
    CHECK_FALSE(parseUpdateAccountData(lying));
}

TEST_CASE("macros: a macro slot is the top nibble 4, and the macro id the low 28 bits") {
    // What the original stored for a character macro placed on a button (2026-10-21): type 0x41, action 1.
    constexpr std::uint32_t kSlot = 0x41000001;
    CHECK(isMacroAction(kSlot));
    CHECK(macroId(kSlot) == 16777217); // the MACRO line's id in the file
    CHECK(isMacroAction(0x40000005));
    CHECK_FALSE(isMacroAction(0x00000085)); // a spell
    CHECK_FALSE(isMacroAction(0x80001234)); // an item
}

TEST_CASE("macros: the macros-cache format, CR LF or not") {
    const auto macros = ow::client::parseMacros(kMacros);
    REQUIRE(macros.size() == 2);
    CHECK(macros[0].id == 16777217);
    CHECK(macros[0].name == "Hello");
    CHECK(macros[0].icon == "INV_Misc_QuestionMark");
    CHECK(macros[0].body == "#showtooltip\n/say hello there\n/cast Fireball");
    CHECK(macros[1].name == "Empty");
    CHECK(macros[1].body.empty());
    CHECK(ow::client::parseMacros("MACRO 3 \"Unix\" X\n/y hi\nEND\n").at(0).body == "/y hi");
    // A broken header skips that macro up to its END, and the next one still reads.
    const auto mixed = ow::client::parseMacros("MACRO x \"Bad\" X\r\n/say no\r\nEND\r\nMACRO 4 \"Ok\" X\r\nEND\r\n");
    REQUIRE(mixed.size() == 1);
    CHECK(mixed[0].id == 4);
}

TEST_CASE("macros: what each line does") {
    using ow::app::MacroLine;
    using ow::app::parseMacroLine;
    CHECK(parseMacroLine("").kind == MacroLine::Kind::Skip);
    CHECK(parseMacroLine("#showtooltip Fireball").kind == MacroLine::Kind::Skip);
    const auto cast = parseMacroLine("/cast Fireball(Rank 2)");
    CHECK(cast.kind == MacroLine::Kind::Cast);
    CHECK(cast.arg == "Fireball(Rank 2)");
    CHECK(parseMacroLine("/USE Fireball").kind == MacroLine::Kind::Cast);
    CHECK(parseMacroLine("/cast [target=focus] Polymorph").kind == MacroLine::Kind::Unsupported);
    const auto target = parseMacroLine("  /tar Kobold Vermin ");
    CHECK(target.kind == MacroLine::Kind::Target);
    CHECK(target.arg == "Kobold Vermin");
    CHECK(parseMacroLine("/cleartarget").kind == MacroLine::Kind::ClearTarget);
    CHECK(parseMacroLine("/startattack").kind == MacroLine::Kind::StartAttack);
    CHECK(parseMacroLine("/stopattack").kind == MacroLine::Kind::StopAttack);
    CHECK(parseMacroLine("/y charge!").kind == MacroLine::Kind::Chat);
    CHECK(parseMacroLine("/2 lfg").kind == MacroLine::Kind::Chat);
    CHECK(parseMacroLine("just words").kind == MacroLine::Kind::Chat);
    CHECK(parseMacroLine("/dance").kind == MacroLine::Kind::Unsupported);
}

TEST_CASE("macros: a body runs line by line, in order, as Hud::runMacro takes it") {
    using Kind = ow::app::MacroLine::Kind;
    struct Ran {
        std::string text;
        Kind kind;
        std::string arg;
    };
    std::vector<Ran> ran;
    ow::app::forEachMacroLine("#showtooltip\n/target Hogger\n\n/cast Fireball\n/startattack\n/say go\n/dance\n",
                              [&](std::string_view text, const ow::app::MacroLine& line) {
                                  ran.push_back({.text = std::string(text), .kind = line.kind, .arg = line.arg});
                              });
    REQUIRE(ran.size() == 7); // the empty line too; nothing after the last newline
    CHECK(ran[0].kind == Kind::Skip);
    CHECK(ran[1].kind == Kind::Target);
    CHECK(ran[1].arg == "Hogger"); // targets first, so the cast after it goes at Hogger
    CHECK(ran[2].kind == Kind::Skip);
    CHECK(ran[3].kind == Kind::Cast);
    CHECK(ran[3].arg == "Fireball");
    CHECK(ran[4].kind == Kind::StartAttack);
    CHECK(ran[5].kind == Kind::Chat);
    CHECK(ran[5].arg == "/say go"); // the chat box gets the line as it is
    CHECK(ran[6].kind == Kind::Unsupported);
    CHECK(ran[6].text == "/dance"); // the text, for the log line

    std::size_t calls = 0;
    ow::app::forEachMacroLine("/cleartarget", [&](std::string_view, const ow::app::MacroLine& line) {
        ++calls;
        CHECK(line.kind == Kind::ClearTarget); // a last line without a newline still runs
    });
    CHECK(calls == 1);
    ow::app::forEachMacroLine("", [&](std::string_view, const ow::app::MacroLine&) { ++calls; });
    CHECK(calls == 1);
}

TEST_CASE("macros: /cast picks the highest rank known, or the one named" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);
    const ow::app::Spellbook book(db, fs);
    const std::vector<std::uint32_t> known{133, 143, 145, 168}; // Fireball ranks 1..3, Frost Armor
    CHECK(ow::app::spellByName("Fireball", known, book) == 145u);
    CHECK(ow::app::spellByName("fireball(Rank 2)", known, book) == 143u);
    CHECK(ow::app::spellByName("Frost Armor", known, book) == 168u);
    CHECK_FALSE(ow::app::spellByName("Fireball(Rank 9)", known, book));
    CHECK_FALSE(ow::app::spellByName("Pyroblast", known, book));
}

TEST_CASE("spellRankNumber: first contiguous decimal run, 0 without digits (orig 0x0053B540)") {
    // The client reads the spell name at +0x224 and returns the first contiguous decimal digit run,
    // stopping at the first non-digit after it (0x0053B540).
    CHECK(ow::app::spellRankNumber("") == 0u);
    CHECK(ow::app::spellRankNumber("Rank 3") == 3u);
    CHECK(ow::app::spellRankNumber("Rank 12") == 12u);
    CHECK(ow::app::spellRankNumber("Passive") == 0u);
    CHECK(ow::app::spellRankNumber("Rank 1a2") == 1u); // stops at first non-digit after a digit
    CHECK(ow::app::spellRankNumber("a1b2") == 1u);     // first contiguous run only
    CHECK(ow::app::spellRankNumber("Summon 2") == 2u);
}

TEST_CASE("macros: Session asks for the character's macros the server has, and keeps them") {
    ow::test::SessionFixture f;
    const auto& s = f.session();
    // On entering the world: our ready, which brings the account's times.
    CHECK(f.sent(opcode::CMSG_READY_FOR_ACCOUNT_DATA_TIMES).size() == 1);
    // The character's times: macros (type 5) stored, the rest not.
    ow::core::ByteWriter times;
    times.put(std::uint32_t{1792700000}).put(std::uint8_t{1}).put(std::uint32_t{0xEA});
    for (const std::uint32_t t : {0u, 0u, 1792600000u, 0u, 0u}) {
        times.put(t); // types 1, 3, 5, 6, 7
    }
    f.deliver(opcode::SMSG_ACCOUNT_DATA_TIMES, std::move(times).data());
    const auto asked = f.sent(opcode::CMSG_REQUEST_ACCOUNT_DATA);
    REQUIRE(asked.size() == 1);
    CHECK(asked[0] == buildRequestAccountData(account_data::kCharacterMacros));

    f.deliver(opcode::SMSG_UPDATE_ACCOUNT_DATA,
              updateAccountData(ow::test::SessionFixture::kSelf, account_data::kCharacterMacros, kMacros));
    const auto* hello = s.macro(16777217);
    REQUIRE(hello);
    CHECK(hello->name == "Hello");
    CHECK_FALSE(s.macro(42));
}
