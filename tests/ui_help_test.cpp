/// @file ui_help_test.cpp
/// The help frame's functions (T-0623; the client's tables 0x00ACFAF8 GM tickets, 0x00ACD488 the knowledge base, and
/// Stuck 0x00510410), HelpState's events and the chat ring a ticket sends. docs/re/help.md.
#include "ui_fixture.hpp"

#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/help_state.hpp"
#include "ow/ui/interface.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

using ow::test::UiFixture;
using GmKind = ow::ui::GameWorld::GmEvent::Kind;

namespace {

constexpr std::uint64_t kPlayer = 0x11;

struct HelpWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::uint32_t ticketId = 0, responseId = 0, stuck = 0;
    std::int64_t now = 1000;
    std::vector<std::string> done;
    std::vector<ow::net::TicketChatLine> lines;
    std::vector<ow::ui::ChatLineView> posted;
    std::vector<GmEvent> pending;

    void addPlayer() {
        ow::net::UpdateBlock block;
        block.type = ow::net::UpdateType::CreateObject2;
        block.guid = kPlayer;
        block.objectType = ow::net::ObjectTypeId::Player;
        manager.apply(block);
    }
    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return 0; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& /*unit*/) const override { return {}; }
    int reaction(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override { return 4; }
    bool canAttack(const ow::object::Object& /*unit*/, const ow::object::Object& /*other*/) const override {
        return false;
    }
    const ow::net::CreatureName* creature(const ow::object::Object& /*unit*/) const override { return nullptr; }
    std::int64_t unixTime() const override { return now; }
    void postChatLine(const ow::ui::ChatLineView& line) override { posted.push_back(line); }

    std::vector<GmEvent> takeGmEvents() override { return std::exchange(pending, {}); }
    std::uint32_t gmTicketId() const override { return ticketId; }
    std::uint32_t gmResponseId() const override { return responseId; }
    void requestGmTicket() override { done.emplace_back("get"); }
    void createGmTicket(std::string_view text, bool needResponse, bool needMoreHelp,
                        std::span<const ow::net::TicketChatLine> chat) override {
        done.push_back("create " + std::string(text) + " " + std::to_string(int{needResponse}) + " " +
                       std::to_string(int{needMoreHelp}));
        lines.assign(chat.begin(), chat.end());
    }
    void updateGmTicketText(std::string_view text) override { done.push_back("update " + std::string(text)); }
    void deleteGmTicket() override { done.emplace_back("delete"); }
    void resolveGmResponse() override { done.emplace_back("resolve"); }
    void requestGmStatus() override { done.emplace_back("status"); }
    void reportGmLag(std::int32_t type) override { done.push_back("lag " + std::to_string(type)); }
    std::uint32_t stuckSpell() const override { return stuck; }
    void castSpell(std::uint32_t spell) override { done.push_back("cast " + std::to_string(spell)); }
};

struct HelpUi : UiFixture {
    HelpWorld world;
    HelpUi() : UiFixture(ow::ui::kGameFrameTypes) {
        script->registerGameApi();
        script->environment().world = &world;
    }
    std::string eval(const std::string& code) {
        if (!vm.run("out = nil " + code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
    std::string done() {
        std::string out;
        for (const auto& d : world.done) {
            out += (out.empty() ? "" : ", ") + d;
        }
        world.done.clear();
        return out;
    }
    std::vector<ow::ui::HelpState::Event> sync() { return script->environment().help.sync(world); }
};

std::string names(const std::vector<ow::ui::HelpState::Event>& events) {
    std::string out;
    for (const auto& e : events) {
        out += (out.empty() ? "" : " ") + e.name;
    }
    return out;
}

} // namespace

TEST_CASE("help: NewGMTicket and GMResponseNeedMoreHelp (0x005AD080, 0x005AD150 -> 0x005AC8F0)") {
    HelpUi ui;
    CHECK(ui.eval("NewGMTicket('x')").find("Usage: NewGMTicket(ticketDescription, needResponse)") != std::string::npos);
    CHECK(ui.eval("NewGMTicket('x', 1)").starts_with("error: ")); // the second must be a boolean
    // No active player: nothing, not even the text check.
    CHECK(ui.eval("NewGMTicket('   ', true)") == "<nil>");
    CHECK(ui.done().empty());
    CHECK(ui.world.posted.empty());

    ui.world.addPlayer();
    CHECK(ui.eval("NewGMTicket(' \\t\\r\\n', true)") == "<nil>");
    REQUIRE(ui.world.posted.size() == 1);
    CHECK(ui.world.posted[0].notice == "ERR_TICKET_NO_TEXT");
    // 500 characters pass; 501 do not. A two-byte character counts once.
    CHECK(ui.eval("NewGMTicket(string.rep('\\195\\169', 500), false)") == "<nil>");
    std::string accented;
    for (int i = 0; i < 500; ++i) {
        accented += "\xC3\xA9";
    }
    CHECK(ui.done() == "create " + accented + " 0 0");
    CHECK(ui.eval("NewGMTicket(string.rep('a', 501), true)") == "<nil>");
    CHECK(ui.world.posted.back().notice == "ERR_TICKET_TEXT_TOO_LONG");
    CHECK(ui.done().empty());

    CHECK(ui.eval("NewGMTicket('stuck in a wall', true)") == "<nil>");
    CHECK(ui.done() == "create stuck in a wall 1 0");
    // A ticket open: NewGMTicket does nothing; GMResponseNeedMoreHelp wants a response waiting.
    ui.world.ticketId = 7;
    CHECK(ui.eval("NewGMTicket('again', true)") == "<nil>");
    CHECK(ui.eval("GMResponseNeedMoreHelp('more')") == "<nil>");
    CHECK(ui.done().empty());
    ui.world.responseId = 2;
    CHECK(ui.eval("GMResponseNeedMoreHelp('more')") == "<nil>");
    CHECK(ui.done() == "create more 1 1");
    CHECK(ui.eval("GMResponseNeedMoreHelp()").find("Usage: GMResponseNeedMoreHelp(newTicketDescription)") !=
          std::string::npos);
}

TEST_CASE("help: the other ticket functions") {
    HelpUi ui;
    ui.world.addPlayer();
    CHECK(ui.eval("GetGMTicket() GetGMStatus()") == "<nil>");
    CHECK(ui.done() == "get, status");

    // Update and delete want a ticket and no response; resolve wants a response.
    CHECK(ui.eval("UpdateGMTicket('t') DeleteGMTicket() GMResponseResolve()") == "<nil>");
    CHECK(ui.done().empty());
    ui.world.ticketId = 7;
    CHECK(ui.eval("UpdateGMTicket('t') DeleteGMTicket() GMResponseResolve()") == "<nil>");
    CHECK(ui.done() == "update t, delete");
    CHECK(ui.eval("UpdateGMTicket('')") == "<nil>");
    CHECK(ui.world.posted.back().notice == "ERR_TICKET_NO_TEXT");
    ui.world.responseId = 3;
    CHECK(ui.eval("UpdateGMTicket('t') DeleteGMTicket() GMResponseResolve()") == "<nil>");
    CHECK(ui.done() == "resolve");
    CHECK(ui.eval("UpdateGMTicket()").find("Usage: UpdateGMTicket(ticketDescription)") != std::string::npos);

    CHECK(ui.eval("GMReportLag(2.9)") == "<nil>");
    CHECK(ui.done() == "lag 2");
    CHECK(ui.eval("GMReportLag('x')").find("Usage: GMReportLag(number)") != std::string::npos);

    // Stuck casts the known STUCK spell; without one, nothing.
    CHECK(ui.eval("Stuck()") == "<nil>");
    CHECK(ui.done().empty());
    ui.world.stuck = 7355;
    CHECK(ui.eval("Stuck()") == "<nil>");
    CHECK(ui.done() == "cast 7355");
}

TEST_CASE("help: the GM events (UPDATE_TICKET, UPDATE_GM_STATUS, GMSURVEY_DISPLAY, GMRESPONSE_RECEIVED)") {
    HelpUi ui;
    ow::ui::GameWorld::GmEvent e;
    e.kind = GmKind::UpdateTicket;
    e.ticket.emplace();
    e.ticket->category = 1;
    e.ticket->text = "help";
    e.ticket->age = 0.5f;
    e.ticket->oldestTicket = 2.0f;
    e.ticket->updateTime = 0.25f;
    e.ticket->opened = 1;
    ui.world.pending.push_back(e);
    ow::ui::GameWorld::GmEvent error;
    error.kind = GmKind::Error;
    error.error = "ERR_TICKET_DB_ERROR";
    ui.world.pending.push_back(error);
    ui.world.pending.push_back(ow::ui::GameWorld::GmEvent{});
    ow::ui::GameWorld::GmEvent status;
    status.kind = GmKind::UpdateGmStatus;
    status.status = 1;
    ui.world.pending.push_back(status);
    ow::ui::GameWorld::GmEvent survey;
    survey.kind = GmKind::SurveyDisplay;
    ui.world.pending.push_back(survey);
    ow::ui::GameWorld::GmEvent response;
    response.kind = GmKind::ResponseReceived;
    response.text = "help";
    response.response = "done";
    ui.world.pending.push_back(response);

    const auto events = ui.sync();
    CHECK(names(events) == "UPDATE_TICKET UPDATE_TICKET UPDATE_GM_STATUS GMSURVEY_DISPLAY GMRESPONSE_RECEIVED");
    REQUIRE(events[0].args.size() == 7); // "%d%s%f%f%f%d%d"
    CHECK(std::get<double>(events[0].args[0]) == 1.0);
    CHECK(std::get<std::string>(events[0].args[1]) == "help");
    CHECK(std::get<double>(events[0].args[2]) == 0.5);
    CHECK(std::get<double>(events[0].args[4]) == 0.25);
    CHECK(std::get<double>(events[0].args[6]) == 1.0);
    CHECK(events[1].args.empty());
    CHECK(std::get<double>(events[2].args.at(0)) == 1.0);
    CHECK(events[3].args.empty());
    REQUIRE(events[4].args.size() == 2);
    CHECK(std::get<std::string>(events[4].args[1]) == "done");
    REQUIRE(ui.world.posted.size() == 1);
    CHECK(ui.world.posted[0].notice == "ERR_TICKET_DB_ERROR");
    CHECK_FALSE(ui.world.posted[0].errorInChat); // kind 2: UI_ERROR_MESSAGE
}

TEST_CASE("help: the knowledge base without its service") {
    HelpUi ui;
    CHECK(ui.eval("out = tostring(KBSetup_IsLoaded())") == "false");
    CHECK(ui.eval("KBSetup_GetCategoryCount()").find("KBSetup_GetCategoryCount() failed because setup is not loaded") !=
          std::string::npos);
    CHECK(ui.eval("KBQuery_BeginLoading('x', 0, 0, 10, 0)")
              .find("KBQuery_BeginLoading() failed because setup is not loaded") != std::string::npos);
    CHECK(ui.eval("KBQuery_GetTotalArticleCount()")
              .find("KBQuery_GetTotalArticleCount() failed because query is not loaded") != std::string::npos);
    CHECK(ui.eval("KBArticle_GetData()").find("KBArticle_GetData() failed because article is not loaded") !=
          std::string::npos);
    CHECK(ui.eval("out = tostring(KBSystem_GetMOTD()) .. tostring(KBSystem_GetServerNotice()) .. "
                  "tostring(KBSystem_GetServerStatus())") == "nilnilnil");

    // A load is queued; a second one while it is ignored; the next update fails it, once.
    CHECK(ui.eval("KBSetup_BeginLoading(20, 0) KBSetup_BeginLoading(20, 0) KBArticle_BeginLoading(5, 0)") == "<nil>");
    CHECK(names(ui.sync()) == "KNOWLEDGE_BASE_SETUP_LOAD_FAILURE KNOWLEDGE_BASE_ARTICLE_LOAD_FAILURE");
    CHECK(ui.sync().empty());
    CHECK(ui.eval("out = tostring(KBSetup_IsLoaded()) .. tostring(KBArticle_IsLoaded())") == "falsefalse");
    // A failed loader starts again.
    CHECK(ui.eval("KBSetup_BeginLoading(20, 0)") == "<nil>");
    CHECK(names(ui.sync()) == "KNOWLEDGE_BASE_SETUP_LOAD_FAILURE");
}

TEST_CASE("help: the chat ring a ticket sends (0x004FDD80, 0x005AC8F0)") {
    HelpUi ui;
    auto& chat = ui.script->environment().chat;
    const auto global = [](std::string_view key) { return std::string(key); };
    ow::ui::ChatLineView say;
    say.type = 1; // SAY
    say.sender = 0x22;
    say.senderName = "Bob";
    say.text = "hello";
    (void)chat.lineEvents(ui.world, say, global);
    ow::ui::ChatLineView system; // SYSTEM (0) is not kept
    system.text = "notice";
    (void)chat.lineEvents(ui.world, system, global);
    ui.world.now = 1030;
    auto lines = chat.ticketChatLines(ui.world.now);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].text == "Type: [1], Channel: [], Player Name: [Bob], Sender GUID: [0000000000000022], Active "
                           "player: [0000000000000011], Text: [hello]");
    CHECK(lines[0].age == 30);

    // 60 slots: the 61st line pushes out the first; oldest first.
    for (int i = 0; i < 60; ++i) {
        say.text = "line " + std::to_string(i);
        (void)chat.lineEvents(ui.world, say, global);
    }
    lines = chat.ticketChatLines(ui.world.now);
    REQUIRE(lines.size() == 60);
    CHECK(lines.front().text.ends_with("Text: [line 0]"));
    CHECK(lines.back().text.ends_with("Text: [line 59]"));

    // NewGMTicket sends them.
    ui.world.addPlayer();
    CHECK(ui.eval("NewGMTicket('help', false)") == "<nil>");
    CHECK(ui.world.lines.size() == 60);
}
