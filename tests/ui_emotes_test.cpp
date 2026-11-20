/// @file ui_emotes_test.cpp
/// Text emotes (T-0365): EmotesText.dbc name lookup, the chat line the client builds from SMSG_TEXT_EMOTE,
/// and the DoEmote Lua global the slash commands call. The data tests use the original client's DBCs.
#include "test_env.hpp"
#include "ui_fixture.hpp"

#include "ow/db/database.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/emotes.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using ow::test::UiFixture;

namespace {

constexpr std::uint64_t kPlayer = 0x3EB;
constexpr std::uint64_t kOther = 0x3EC;

struct EmoteWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    const ow::db::Database* db = nullptr;
    std::uint64_t targetGuid = 0;
    std::vector<std::string> sent;

    EmoteWorld() {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = kOther;
        create.objectType = ow::net::ObjectTypeId::Player;
        manager.apply(create);
    }
    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return targetGuid; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& unit) const override {
        return unit.guid() == kOther ? "Owshield" : "Owtwo";
    }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 3; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    std::string_view playerName(std::uint64_t guid) const override {
        if (guid == kPlayer) {
            return "Owtwo";
        }
        if (guid == kOther) {
            return "Owshield";
        }
        return {};
    }
    std::uint32_t defaultLanguage() const override { return 7; }
    const ow::db::Database* database() const override { return db; }
    void doEmote(std::uint32_t emoteId, std::uint32_t language, std::optional<std::uint64_t> target) override {
        sent.push_back(std::format("{} {} {}", emoteId, language, target.value_or(0)));
    }
};

struct EmoteUi : UiFixture {
    EmoteWorld world;
    EmoteUi() : UiFixture(ow::ui::kGameFrameTypes) {
        script->registerGameApi();
        script->environment().world = &world;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

} // namespace

TEST_CASE("emotes: the DBC lookups and formatted lines from the original tables" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    EmoteWorld world;
    world.db = &db;

    // Script_DoEmote compares case-insensitively and ignores a name the table does not hold.
    CHECK(ow::ui::textEmoteId(db, "WAVE") == 101);
    CHECK(ow::ui::textEmoteId(db, "wave") == 101);
    CHECK(ow::ui::textEmoteId(db, "BoW") == 17);
    CHECK_FALSE(ow::ui::textEmoteId(db, "NO_SUCH_EMOTE").has_value());

    auto line = ow::ui::textEmoteLine(db, world, kOther, 101, "Owtwo");
    REQUIRE(line);
    CHECK(line->text == "Owshield waves at you.");
    CHECK(line->senderName == "Owshield");
    line = ow::ui::textEmoteLine(db, world, kPlayer, 101, "Owshield");
    REQUIRE(line);
    CHECK(line->text == "You wave at Owshield.");
    line = ow::ui::textEmoteLine(db, world, kOther, 101, "");
    REQUIRE(line);
    CHECK(line->text == "Owshield waves.");
    line = ow::ui::textEmoteLine(db, world, kPlayer, 101, "");
    REQUIRE(line);
    CHECK(line->text == "You wave.");
    CHECK_FALSE(ow::ui::textEmoteLine(db, world, kOther, 0xFFFFFFFFu, "").has_value());
}

TEST_CASE("emotes: DoEmote finds the emote by name and resolves its target (T-0365)" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    const ow::db::Database db(fs);
    EmoteUi ui;
    ui.world.db = &db;
    ui.world.targetGuid = kOther;

    CHECK(ui.eval("DoEmote('BoW') DoEmote('WAVE', 'target') DoEmote('NO_SUCH_EMOTE') "
                  "DoEmote('WAVE', 'player') out = 'done'") == "done");
    CHECK(ui.world.sent == std::vector<std::string>{"17 7 0", "101 7 1004", "101 7 0"});
    // lua_isstring accepts a number (Lua converts it), and no DBC row is named "7": nothing is sent.
    CHECK(ui.eval("DoEmote(7) out = 'ok'") == "ok");
    CHECK(ui.eval("DoEmote({})").contains("Usage: DoEmote"));
    CHECK(ui.world.sent.size() == 3);
}

TEST_CASE("chat: TEXT_EMOTE has its own CHAT_MSG event") {
    CHECK(ow::ui::chatEventName(0x0B) == "CHAT_MSG_TEXT_EMOTE");
}
