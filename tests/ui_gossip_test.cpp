/// @file ui_gossip_test.cpp
/// The gossip state GossipFrame reads (T-0334): the menu (0x0058B1B0), the text pick and its codes (0x0058AC30,
/// 0x00579590), the Lua answers (0x0058A900..0x0058B670) and the events. docs/re/gossip.md.
#include "ui_fixture.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/quest_text.hpp"

#include <doctest/doctest.h>

#include <format>
#include <map>
#include <string>
#include <vector>

using ow::test::UiFixture;
namespace uf = ow::net::uf;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kNpc = 0xF130000337000325ull;
constexpr std::uint64_t kOtherNpc = 0xF130000337000326ull;

ow::net::NpcText oneText(std::string male, std::string female) {
    ow::net::NpcText text;
    text.entries[0].probability = 1.0f;
    text.entries[0].text = {std::move(male), std::move(female)};
    return text;
}

ow::net::GossipMessage menu(std::uint64_t npc, std::uint32_t textId) {
    ow::net::GossipMessage m{.guid = npc, .menuId = 1290, .textId = textId, .options = {}, .quests = {}};
    m.options.push_back({
        .id = 0,
        .icon = 5,
        .coded = false,
        .boxMoney = 0,
        .text = "Make this inn your home.",
        .boxText = "Are you sure?",
    });
    m.options.push_back({.id = 1, .icon = 1, .coded = false, .boxMoney = 0, .text = "Let me browse.", .boxText = {}});
    m.options.push_back({.id = 2, .icon = 30, .coded = true, .boxMoney = 0, .text = "Code?", .boxText = {}});
    m.quests.push_back({.id = 33, .icon = 2, .level = 2, .flags = 0, .repeatable = false, .title = "Grey"});
    m.quests.push_back({.id = 34, .icon = 8, .level = 12, .flags = 0x1000, .repeatable = true, .title = "Daily"});
    m.quests.push_back({.id = 35, .icon = 4, .level = 12, .flags = 0, .repeatable = false, .title = "Doing"});
    return m;
}

struct GossipWorld : ow::ui::GameWorld {
    ow::object::ObjectManager manager;
    std::vector<std::optional<ow::net::GossipMessage>> inbox;
    std::map<std::uint32_t, std::optional<ow::net::NpcText>> texts; // nullopt: the server has none
    std::vector<std::string> sent;
    bool holds = true;
    std::uint64_t npcGuid = 0;

    GossipWorld() {
        for (const auto& [guid, type] : {
                 std::pair{kPlayer, ow::net::ObjectTypeId::Player},
                 std::pair{kNpc, ow::net::ObjectTypeId::Unit},
                 std::pair{kOtherNpc, ow::net::ObjectTypeId::Unit},
             }) {
            ow::net::UpdateBlock create;
            create.type = ow::net::UpdateType::CreateObject2;
            create.guid = guid;
            create.objectType = type;
            manager.apply(create);
        }
        manager.find(kPlayer)->setField(uf::UNIT_FIELD_LEVEL, 12);
        manager.find(kPlayer)->setField(uf::PLAYER_FIELD_COINAGE, 50);
        manager.find(kNpc)->setField(uf::UNIT_NPC_FLAGS, 0x10081); // gossip, vendor, innkeeper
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
    std::vector<std::optional<ow::net::GossipMessage>> takeGossip() override { return std::exchange(inbox, {}); }
    NpcTextLookup npcText(std::uint32_t id, std::uint64_t /*npc*/) override {
        const auto it = texts.find(id);
        if (it == texts.end()) {
            return {};
        }
        return {.answered = true, .text = it->second ? &*it->second : nullptr};
    }
    void selectGossipOption(std::uint64_t npc, std::uint32_t menuId, std::uint32_t optionId,
                            const std::optional<std::string>& code) override {
        sent.push_back(std::format("select {:#x} {} {} {}", npc, menuId, optionId, code.value_or("-")));
    }
    void questGiverQueryQuest(std::uint64_t /*npc*/, std::uint32_t quest) override {
        sent.push_back(std::format("query {}", quest));
    }
    void questGiverCompleteQuest(std::uint64_t /*npc*/, std::uint32_t quest) override {
        sent.push_back(std::format("complete {}", quest));
    }
    std::uint64_t npcUnit() const override { return npcGuid; }
    void setNpcUnit(std::uint64_t guid) override { npcGuid = guid; }
    bool npcInteractionHolds(std::uint64_t npc) const override { return holds && manager.find(npc) != nullptr; }
};

struct GossipUi : UiFixture {
    GossipWorld world;
    float random = 0.0f;
    GossipUi() {
        script->environment().gossip = ow::ui::GossipFrame([this] { return random; });
        script->registerGameApi();
        script->environment().world = &world;
        files["T.toc"] = "A.lua\n";
        files["A.lua"] = R"(
seen = ""
local f = CreateFrame("Frame")
for _, e in ipairs({"GOSSIP_SHOW", "GOSSIP_CONFIRM", "GOSSIP_CONFIRM_CANCEL", "GOSSIP_ENTER_CODE", "GOSSIP_CLOSED"}) do
    f:RegisterEvent(e)
end
f:SetScript("OnEvent", function(self, event, ...)
    seen = seen .. event
    for i = 1, select("#", ...) do seen = seen .. ":" .. tostring((select(i, ...))) end
    seen = seen .. " "
end)
)";
        load("T.toc");
        CHECK(vm.errors().empty());
    }
    std::string sync() {
        const auto who = [] {
            return ow::ui::QuestTextSubject{.name = "Owcastbar", .className = "Mage", .raceName = "Human", .sex = 1};
        };
        for (const auto& e : script->environment().gossip.sync(world, who)) {
            script->fireEvent(e.name, std::span<const ow::ui::EventArg>(e.args));
        }
        std::string seen = global("seen");
        CHECK(vm.run("seen = ''", "reset"));
        return seen;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

} // namespace

TEST_CASE("gossip: a menu waits for its text, then shows it for the player") {
    GossipUi ui;
    ui.world.inbox.emplace_back(menu(kNpc, 1853));
    CHECK(ui.sync().empty()); // the npccache has not answered
    CHECK(ui.eval("SelectGossipOption(2) out = ''").empty());
    CHECK(ui.world.sent.empty()); // refused while the text is out (0x00C00BE8)
    ui.world.texts[1853] = oneText("Hello, $N.", "Hello, $Glad:lady; $N the $c.");
    CHECK(ui.sync() == "GOSSIP_SHOW ");
    CHECK(ui.eval("out = GetGossipText()") == "Hello, Owcastbar."); // a male NPC: the first text
    CHECK(ui.world.npcGuid == kNpc);
    CHECK(ui.eval("out = UnitExists('npc') and 'yes' or 'no'") == "yes");
}

TEST_CASE("gossip: the female text for a female NPC; options and quests as GossipFrame reads them") {
    GossipUi ui;
    ui.world.manager.find(kNpc)->setField(uf::UNIT_FIELD_BYTES_0, 1u << 16); // byte 2: female
    ui.world.texts[1853] = oneText("male", "Hello, $Glad:lady; $N the $c.");
    ui.world.inbox.emplace_back(menu(kNpc, 1853));
    CHECK(ui.sync() == "GOSSIP_SHOW ");
    CHECK(ui.eval("out = GetGossipText()") == "Hello, lady Owcastbar the mage.");
    CHECK(ui.eval("out = GetNumGossipOptions() .. GetNumGossipAvailableQuests() .. GetNumGossipActiveQuests()") ==
          "321");
    CHECK(ui.eval("out = table.concat({GetGossipOptions()}, '|', 1, 4) .. '|' .. tostring(select(6, "
                  "GetGossipOptions()))") == "Make this inn your home.|binder|Let me browse.|vendor|nil");
    // title, level, trivial (2 + 4 < 12), daily, repeatable
    CHECK(ui.eval("local t = {GetGossipAvailableQuests()} for i = 1, 10 do t[i] = tostring(t[i]) end "
                  "out = table.concat(t, ',')") == "Grey,2,1,nil,nil,Daily,12,nil,1,1");
    CHECK(ui.eval("local t = {GetGossipActiveQuests()} for i = 1, 4 do t[i] = tostring(t[i]) end "
                  "out = table.concat(t, ',')") == "Doing,12,nil,nil");
}

TEST_CASE("gossip: selecting asks to confirm, for a code, then sends and clears the options") {
    GossipUi ui;
    ui.world.texts[1853] = oneText("Hi", "Hi");
    ui.world.inbox.emplace_back(menu(kNpc, 1853));
    CHECK(ui.sync() == "GOSSIP_SHOW ");
    CHECK(ui.eval("SelectGossipOption(1) out = seen seen = ''") == "GOSSIP_CONFIRM:1:Are you sure?:0 ");
    CHECK(ui.eval("SelectGossipOption(3) out = seen seen = ''") == "GOSSIP_ENTER_CODE:3 ");
    CHECK(ui.world.sent.empty());
    CHECK(ui.eval("SelectGossipOption(3, 'abc') out = seen seen = ''") == "GOSSIP_CONFIRM_CANCEL ");
    CHECK(ui.world.sent == std::vector<std::string>{"select 0xf130000337000325 1290 2 abc"});
    CHECK(ui.eval("out = GetNumGossipOptions() .. select('#', GetGossipOptions())") == "00");
    CHECK(ui.eval("out = UnitExists('npc') and 'yes' or 'no'") == "yes"); // still talking
}

TEST_CASE("gossip: picking quests sends the client's packets") {
    GossipUi ui;
    ui.world.texts[1853] = oneText("Hi", "Hi");
    auto m = menu(kNpc, 1853);
    m.quests[0].icon = 0; // an available quest with icon 0 is handed in
    ui.world.inbox.emplace_back(std::move(m));
    CHECK(ui.sync() == "GOSSIP_SHOW ");
    CHECK(ui.eval("SelectGossipAvailableQuest(1) SelectGossipAvailableQuest(2) SelectGossipActiveQuest(1) "
                  "SelectGossipActiveQuest(2) out = ''")
              .empty());
    CHECK(ui.world.sent == std::vector<std::string>{"complete 33", "query 34", "complete 35"});
}

TEST_CASE("gossip: closing") {
    GossipUi ui;
    ui.world.texts[1853] = oneText("Hi", "Hi");
    ui.world.inbox.emplace_back(menu(kNpc, 1853));
    CHECK(ui.sync() == "GOSSIP_SHOW ");

    SUBCASE("CloseGossip and SMSG_GOSSIP_COMPLETE: the npc unit's release closes it first, then SetGossipNpc") {
        CHECK(ui.eval("CloseGossip() out = seen seen = ''") == "GOSSIP_CLOSED GOSSIP_CLOSED ");
        CHECK(ui.world.npcGuid == 0);
        CHECK(ui.eval("CloseGossip() out = seen") == ""); // nothing open
        ui.world.inbox.emplace_back(menu(kNpc, 1853));
        CHECK(ui.sync() == "GOSSIP_SHOW ");
        ui.world.inbox.emplace_back(std::nullopt);
        CHECK(ui.sync() == "GOSSIP_CLOSED GOSSIP_CLOSED ");
    }
    SUBCASE("another NPC's menu closes this one once") {
        ui.world.inbox.emplace_back(menu(kOtherNpc, 1853));
        CHECK(ui.sync() == "GOSSIP_CLOSED GOSSIP_SHOW ");
        CHECK(ui.world.npcGuid == kOtherNpc);
    }
    SUBCASE("out of reach (0x0051FDE0): once") {
        ui.world.holds = false;
        CHECK(ui.sync() == "GOSSIP_CLOSED ");
        CHECK(ui.world.npcGuid == 0);
    }
    SUBCASE("the NPC loses its gossip flag (0x0071A0B0)") {
        ui.world.manager.find(kNpc)->setField(uf::UNIT_NPC_FLAGS, 0x80);
        CHECK(ui.sync() == "GOSSIP_CLOSED GOSSIP_CLOSED ");
    }
    SUBCASE("a menu whose text the server does not have") {
        ui.world.texts[99] = std::nullopt;
        ui.world.inbox.emplace_back(menu(kNpc, 99));
        CHECK(ui.sync() == "GOSSIP_CLOSED GOSSIP_CLOSED ");
    }
}

TEST_CASE("gossip: the text is picked by probability among the sex's texts") {
    GossipUi ui;
    ow::net::NpcText text;
    text.entries[0] = {.probability = 30.0f, .text = {"first", ""}, .language = 0, .delay = {}, .emote = {}};
    text.entries[1] = {.probability = 50.0f, .text = {"", "female only"}, .language = 0, .delay = {}, .emote = {}};
    text.entries[2] = {.probability = 70.0f, .text = {"third", ""}, .language = 0, .delay = {}, .emote = {}};
    ui.world.texts[5] = text;
    // r = 1 + random; the first text whose running sum (30, 100) reaches (2 - r) * 100.
    for (const auto& [random, expected] :
         {std::pair{0.0f, "third"}, std::pair{0.75f, "first"}, std::pair{0.5f, "third"}, std::pair{0.99f, "first"}}) {
        ui.random = random;
        ui.world.inbox.emplace_back(menu(kNpc, 5));
        CHECK(ui.sync().find("GOSSIP_SHOW") != std::string::npos);
        CHECK(ui.eval("out = GetGossipText()") == expected);
    }
}

TEST_CASE("quest text: the codes of 0x00578F20") {
    const ow::ui::QuestTextSubject male{.name = "Bob", .className = "Warrior", .raceName = "Night Elf", .sex = 0};
    const ow::ui::QuestTextSubject female{.name = "Ann", .className = "Mage", .raceName = "Human", .sex = 1};
    using ow::ui::expandQuestText;
    CHECK(expandQuestText("Greetings $N", male) == "Greetings Bob");
    CHECK(expandQuestText("A $r $c, $C!", male) == "A night elf warrior, Warrior!");
    CHECK(expandQuestText("Line$BTwo$bThree", male) == "Line\nTwo\nThree");
    CHECK(expandQuestText("Hello $gsir:madam;.", male) == "Hello sir.");
    CHECK(expandQuestText("Hello $G  sir : madam ;.", female) == "Hello madam.");
    CHECK(expandQuestText("$Ga:b:c; x", female) == "b x"); // the middle part when there are three
    CHECK(expandQuestText("$Tlord:lady; $n", female) == "lady Ann");
    CHECK(expandQuestText("Cost: $5Xq", male) == "Cost: $Xq"); // unknown: '$', the digits go, the letter stays
    CHECK(expandQuestText("$Gnone", male) == "one");           // no ':': the G and one more character go
    CHECK(expandQuestText("trailing $", male) == "trailing $");
    CHECK(expandQuestText("no codes", male) == "no codes");
}
