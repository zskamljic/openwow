/// @file quest_dialog_test.cpp
/// The quest dialog, progress and questcache packets (T-0335; docs/protocol/quests.md): the layouts the client's
/// handlers read (0x006D0240 .. 0x006D1110, 0x006D8030, 0x007F70E0), with their lenient counts.
#include "ow/core/bytes.hpp"
#include "ow/net/opcodes.hpp"
#include "ow/net/quest.hpp"

#include <doctest/doctest.h>

#include <format>
#include <string>

using ow::core::ByteWriter;
namespace op = ow::net::opcode;

namespace {

void items(ByteWriter& w, std::uint32_t count, std::uint32_t first) {
    w.put(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        w.put(first + i).put(std::uint32_t{1}).put(100 + i);
    }
}

void rewardTail(ByteWriter& w, bool offer) {
    w.put(std::int32_t{25}).put(std::uint32_t{170}).put(std::uint32_t{0}).put(0.0f);
    if (offer) {
        w.put(std::uint32_t{8}); // read and dropped
    }
    w.put(std::uint32_t{133}).put(std::int32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0});
    w.put(std::uint32_t{0}); // reputation mask
    for (int i = 0; i < 15; ++i) {
        w.put(std::uint32_t{0});
    }
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity) doctest CHECK expansions

TEST_CASE("quest list: greeting, emote, and the quests, a byte count kept to 32") {
    ByteWriter w;
    w.put(std::uint64_t{0xF130000337000325ull}).cstring("Greetings, $N.").put(std::uint32_t{0}).put(std::uint32_t{1});
    w.put(std::uint8_t{40});
    for (std::uint32_t i = 0; i < 40; ++i) {
        w.put(100 + i).put(i == 0 ? std::uint32_t{4} : std::uint32_t{8}).put(std::int32_t{3}).put(std::uint32_t{0});
        w.put(std::uint8_t{0}).cstring(std::format("Quest {}", i));
    }
    const auto list = ow::net::parseQuestList(std::move(w).data());
    REQUIRE(list);
    CHECK(list->greeting == "Greetings, $N.");
    CHECK(list->emote.emote == 1);
    REQUIRE(list->quests.size() == 32);
    CHECK(list->quests[0].icon == 4);
    CHECK(list->quests[31].title == "Quest 31");
}

TEST_CASE("quest details: texts, both bytes, rows past the client's arrays dropped, the rewards") {
    ByteWriter w;
    w.put(std::uint64_t{1}).put(std::uint64_t{0}).put(std::uint32_t{7});
    w.cstring("Kobold Camp Cleanup").cstring("Details").cstring("Kill 10 Kobold Vermin.");
    w.put(std::uint8_t{1}).put(std::uint32_t{0x1000}).put(std::uint32_t{0}).put(std::uint8_t{2});
    items(w, 7, 500); // seven choices: six kept
    items(w, 5, 600); // five rewards: four kept
    rewardTail(w, false);
    w.put(std::uint32_t{2}).put(std::uint32_t{1}).put(std::uint32_t{0}).put(std::uint32_t{5}).put(std::uint32_t{60});
    const auto d = ow::net::parseQuestDetails(std::move(w).data());
    REQUIRE(d);
    CHECK(d->quest == 7);
    CHECK(d->objectives == "Kill 10 Kobold Vermin.");
    CHECK(d->activateAccept);
    CHECK(d->autoAccept == 2);
    CHECK(d->rewards.choices.size() == 6);
    CHECK(d->rewards.rewards.size() == 4);
    CHECK(d->rewards.money == 25);
    CHECK(d->rewards.xp == 170);
    CHECK(d->rewards.spell == 133);
    REQUIRE(d->emotes.size() == 2);
    CHECK(d->emotes[1].emote == 5); // emote, then delay
    CHECK(d->emotes[1].delay == 60);
}

TEST_CASE("offer reward: emotes delay first, the unused word before the spell") {
    ByteWriter w;
    w.put(std::uint64_t{1}).put(std::uint32_t{18}).cstring("Brotherhood of Thieves").cstring("Well done.");
    w.put(std::uint8_t{0}).put(std::uint32_t{0}).put(std::uint32_t{0});
    w.put(std::uint32_t{1}).put(std::uint32_t{0}).put(std::uint32_t{4}); // one emote: delay 0, emote 4
    items(w, 5, 2224);
    items(w, 0, 0);
    rewardTail(w, true);
    const auto o = ow::net::parseQuestOfferReward(std::move(w).data());
    REQUIRE(o);
    REQUIRE(o->emotes.size() == 1);
    CHECK(o->emotes[0].emote == 4);
    CHECK(o->rewards.choices.size() == 5);
    CHECK(o->rewards.choices[1].item == 2225);
    CHECK(o->rewards.spell == 133);
}

TEST_CASE("request items: the four completion words") {
    for (const std::uint32_t last : {1u, 0u}) {
        ByteWriter w;
        w.put(std::uint64_t{1}).put(std::uint32_t{18}).cstring("T").cstring("Got them?");
        for (int i = 0; i < 5; ++i) {
            w.put(std::uint32_t{0});
        }
        w.put(std::int32_t{0});
        items(w, 1, 752);
        w.put(std::uint32_t{3}).put(std::uint32_t{4}).put(std::uint32_t{8}).put(last);
        const auto r = ow::net::parseQuestRequestItems(std::move(w).data());
        REQUIRE(r);
        CHECK(r->items.size() == 1);
        CHECK(r->completable == (last != 0));
    }
}

TEST_CASE("quest updates and the questcache record") {
    ByteWriter kill;
    kill.put(std::uint32_t{7}).put(std::int32_t{6}).put(std::uint32_t{3}).put(std::uint32_t{10}).put(std::uint64_t{9});
    const auto u = ow::net::parseQuestUpdate(op::SMSG_QUESTUPDATE_ADD_KILL, std::move(kill).data());
    REQUIRE(u);
    CHECK(u->entry == 6);
    CHECK(u->count == 3);
    CHECK(u->needed == 10);
    CHECK(u->guid == 9);

    ByteWriter q;
    q.put(std::uint32_t{7});
    for (int i = 0; i < 17; ++i) {               // method .. rewardHonor
        q.put(std::uint32_t{i == 3 ? 12u : 0u}); // +0x10 zoneOrSort 12 (Elwynn)
    }
    q.put(0.0f);
    for (int i = 0; i < 2 + 5 + 8 + 12 + 15; ++i) { // source item .. reputations
        q.put(std::uint32_t{0});
    }
    q.put(std::uint32_t{0}).put(0.0f).put(0.0f).put(std::uint32_t{0});
    q.cstring("Kobold Camp Cleanup").cstring("Kill 10 Kobold Vermin.").cstring("Details").cstring("").cstring("Done");
    for (int i = 0; i < 4; ++i) {
        q.put(std::int32_t{i == 0 ? 6 : 0})
            .put(std::uint32_t{i == 0 ? 10u : 0u})
            .put(std::uint32_t{0})
            .put(std::uint32_t{0});
    }
    for (int i = 0; i < 12; ++i) {
        q.put(std::uint32_t{0});
    }
    for (int i = 0; i < 4; ++i) {
        q.cstring("");
    }
    const auto r = ow::net::parseQuestQueryResponse(std::move(q).data());
    REQUIRE(r);
    REQUIRE(r->record);
    // NOLINTBEGIN(bugprone-unchecked-optional-access) REQUIRE above
    CHECK(r->record->zoneOrSort == 12);
    CHECK(r->record->title == "Kobold Camp Cleanup");
    CHECK(r->record->completedText == "Done");
    CHECK(r->record->requiredNpcOrGo[0] == 6);
    CHECK(r->record->requiredNpcOrGoCount[0] == 10);
    // NOLINTEND(bugprone-unchecked-optional-access)

    ByteWriter missing;
    missing.put(std::uint32_t{99999});
    const auto none = ow::net::parseQuestQueryResponse(std::move(missing).data());
    REQUIRE(none);
    CHECK_FALSE(none->record); // no title: no such quest
}

TEST_CASE("quest invalid reasons map to the client's game errors") {
    CHECK(ow::net::questInvalidError(1) == 0x97);
    CHECK(ow::net::questInvalidError(0x12) == 0x9E);
    CHECK(ow::net::questInvalidError(0x1A) == 0x22E);
    CHECK(ow::net::questInvalidError(999) == 0x9D);
}
// NOLINTEND(readability-function-cognitive-complexity)
