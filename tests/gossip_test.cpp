// The gossip packets (ow/net/gossip.hpp) and the session's gossip queue and npccache. Byte layouts:
// docs/protocol/gossip.md.

#include "ow/net/gossip.hpp"
#include "session_fixture.hpp"

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <vector>

// NOLINTBEGIN(readability-function-cognitive-complexity,bugprone-unchecked-optional-access) doctest CHECK
// expansions; every optional is behind a REQUIRE, which tidy does not see
namespace {

using namespace ow;
namespace opcode = net::opcode;

constexpr std::uint64_t kNpc = 0xF130000337000325ULL;

void putOption(core::ByteWriter& w, std::uint32_t id, std::uint8_t icon, std::string_view text,
               std::string_view box = {}, std::uint8_t coded = 0, std::uint32_t money = 0) {
    w.put(id).put(icon).put(coded).put(money).cstring(text).cstring(box);
}

void putQuest(core::ByteWriter& w, std::uint32_t id, std::uint32_t icon, std::int32_t level, std::string_view title) {
    w.put(id).put(icon).put(level).put(std::uint32_t{0}).put(std::uint8_t{0}).cstring(title);
}

// An innkeeper's menu as AzerothCore writes it (GossipDef.cpp SendGossipMenu): two options, one quest.
std::vector<std::uint8_t> innkeeper() {
    core::ByteWriter w;
    w.put(kNpc).put(std::uint32_t{1290}).put(std::uint32_t{1853}).put(std::uint32_t{2});
    putOption(w, 0, 5, "Make this inn your home.", "Are you sure?");
    putOption(w, 1, 1, "I want to browse your goods.");
    w.put(std::uint32_t{1});
    putQuest(w, 5544, 8, 10, "A Quest");
    return std::move(w).data();
}

std::vector<std::uint8_t> npcText(std::uint32_t id, std::string_view male, std::string_view female) {
    core::ByteWriter w;
    w.put(id);
    for (int i = 0; i < 8; ++i) {
        w.put(i == 0 ? 1.0f : 0.0f).cstring(i == 0 ? male : "").cstring(i == 0 ? female : "").put(std::uint32_t{0});
        for (int k = 0; k < 3; ++k) {
            w.put(std::uint32_t{0}).put(std::uint32_t{0});
        }
    }
    return std::move(w).data();
}

} // namespace

TEST_CASE("net: SMSG_GOSSIP_MESSAGE reads as 0x0058B1B0 does") {
    const auto menu = net::parseGossipMessage(innkeeper());
    REQUIRE(menu);
    CHECK(menu->guid == kNpc);
    CHECK(menu->menuId == 1290);
    CHECK(menu->textId == 1853);
    REQUIRE(menu->options.size() == 2);
    CHECK(menu->options[0].icon == 5);
    CHECK(menu->options[0].boxText == "Are you sure?");
    CHECK(menu->options[1].text == "I want to browse your goods.");
    CHECK(menu->options[1].boxText.empty());
    REQUIRE(menu->quests.size() == 1);
    CHECK(menu->quests[0].id == 5544);
    CHECK(menu->quests[0].level == 10);
    CHECK(menu->quests[0].title == "A Quest");
}

TEST_CASE("net: SMSG_GOSSIP_MESSAGE is as lenient as the client") {
    SUBCASE("more than 32 options: the 33rd is read as the quest count") {
        core::ByteWriter w;
        w.put(kNpc).put(std::uint32_t{1}).put(std::uint32_t{2}).put(std::uint32_t{33});
        for (std::uint32_t i = 0; i < 32; ++i) {
            putOption(w, i, 0, "x");
        }
        w.put(std::uint32_t{0}); // the 33rd option's id, read as "no quests"
        const auto menu = net::parseGossipMessage(std::move(w).data());
        REQUIRE(menu);
        CHECK(menu->options.size() == 32);
        CHECK(menu->quests.empty());
    }
    SUBCASE("more than 32 quests: the table's 32 are kept") {
        core::ByteWriter w;
        w.put(kNpc).put(std::uint32_t{1}).put(std::uint32_t{2}).put(std::uint32_t{0}).put(std::uint32_t{40});
        for (std::uint32_t i = 0; i < 40; ++i) {
            putQuest(w, i + 1, 2, 5, "q");
        }
        const auto menu = net::parseGossipMessage(std::move(w).data());
        REQUIRE(menu);
        CHECK(menu->quests.size() == 32);
    }
    SUBCASE("a text too long for the 0x800 buffer: it and the rest read empty, the packet is kept") {
        core::ByteWriter w;
        w.put(kNpc).put(std::uint32_t{1}).put(std::uint32_t{2}).put(std::uint32_t{2});
        putOption(w, 7, 0, std::string(0x800, 'a'));
        putOption(w, 8, 0, "lost");
        const auto menu = net::parseGossipMessage(std::move(w).data());
        REQUIRE(menu);
        REQUIRE(menu->options.size() == 2);
        CHECK(menu->options[0].id == 7);
        CHECK(menu->options[0].text.empty());
        CHECK(menu->options[1].id == 0);
        CHECK(menu->options[1].text.empty());
    }
    SUBCASE("no header: an error") { CHECK_FALSE(net::parseGossipMessage(std::vector<std::uint8_t>(10))); }
}

TEST_CASE("net: SMSG_NPC_TEXT_UPDATE and SMSG_GOSSIP_POI") {
    const auto text = net::parseNpcTextUpdate(npcText(1853, "Welcome, $N.", "Welcome, lady $N."));
    REQUIRE(text);
    CHECK(text->id == 1853);
    REQUIRE(text->text);
    CHECK(text->text->entries[0].probability == 1.0f);
    CHECK(text->text->entries[0].text[1] == "Welcome, lady $N.");
    CHECK(text->text->entries[7].text[0].empty());

    core::ByteWriter missing;
    missing.put(std::uint32_t{0x80000000 | 77});
    const auto none = net::parseNpcTextUpdate(std::move(missing).data());
    REQUIRE(none);
    CHECK(none->id == 77);
    CHECK_FALSE(none->text);

    core::ByteWriter poi;
    poi.put(std::uint32_t{6}).put(-8867.5f).put(673.25f).put(std::uint32_t{7}).put(std::uint32_t{0}).cstring("Bank");
    const auto point = net::parseGossipPoi(std::move(poi).data());
    REQUIRE(point);
    CHECK(point->x == -8867.5f);
    CHECK(point->name == "Bank");
}

TEST_CASE("net: the gossip builders") {
    core::ByteWriter coded;
    coded.put(kNpc).put(std::uint32_t{1290}).put(std::uint32_t{3}).cstring("1234");
    CHECK(net::buildGossipSelectOption(kNpc, 1290, 3, std::string("1234")) == std::move(coded).data());
    CHECK(net::buildGossipSelectOption(kNpc, 1290, 3, std::nullopt).size() == 16);
    core::ByteWriter query;
    query.put(std::uint32_t{1853}).put(kNpc);
    CHECK(net::buildNpcTextQuery(1853, kNpc) == std::move(query).data());
    CHECK(net::buildQuestGiverQueryQuest(kNpc, 5544).size() == 13); // guid, quest, u8 1
    CHECK(net::buildQuestGiverQueryQuest(kNpc, 5544).back() == 1);
    CHECK(net::buildQuestGiverCompleteQuest(kNpc, 5544).size() == 12);
}

TEST_CASE("client: the session queues the gossip packets and keeps the npccache") {
    test::SessionFixture f;
    auto& s = f.session();
    f.deliver(opcode::SMSG_GOSSIP_MESSAGE, innkeeper());
    f.deliver(opcode::SMSG_GOSSIP_COMPLETE, {});
    auto queued = s.takeGossip();
    REQUIRE(queued.size() == 2);
    REQUIRE(queued[0]);
    CHECK(queued[0]->menuId == 1290);
    CHECK_FALSE(queued[1]);
    CHECK(s.takeGossip().empty());

    // The first lookup asks, the next ones wait for the answer.
    CHECK_FALSE(s.npcText(1853, kNpc).answered);
    CHECK_FALSE(s.npcText(1853, kNpc).answered);
    CHECK(f.sent(opcode::CMSG_NPC_TEXT_QUERY).size() == 1);
    f.deliver(opcode::SMSG_NPC_TEXT_UPDATE, npcText(1853, "Hi", "Hi"));
    const auto found = s.npcText(1853, kNpc);
    REQUIRE(found.text != nullptr);
    CHECK(found.text->entries[0].text[0] == "Hi");

    // "No such text": answered once, then asked again, as the client's dropped cache entry is.
    CHECK_FALSE(s.npcText(77, kNpc).answered);
    core::ByteWriter missing;
    missing.put(std::uint32_t{0x80000000 | 77});
    f.deliver(opcode::SMSG_NPC_TEXT_UPDATE, std::move(missing).data());
    const auto none = s.npcText(77, kNpc);
    CHECK(none.answered);
    CHECK(none.text == nullptr);
    CHECK_FALSE(s.npcText(77, kNpc).answered);
    CHECK(f.sent(opcode::CMSG_NPC_TEXT_QUERY).size() == 3);

    s.selectGossipOption(kNpc, 1290, 1, std::nullopt);
    CHECK(f.sent(opcode::CMSG_GOSSIP_SELECT_OPTION).size() == 1);
}
// NOLINTEND(readability-function-cognitive-complexity,bugprone-unchecked-optional-access)
