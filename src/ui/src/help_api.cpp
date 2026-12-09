/// @file help_api.cpp
/// The help frame's functions (T-0623): GM tickets (the client's table 0x00ACFAF8, GMTicketInfo.cpp), the knowledge
/// base (table 0x00ACD488, KnowledgeBase.cpp) and Stuck, with HelpState's loaders and events. docs/re/help.md.

#include "lua_helpers.hpp"

#include "ow/ui/frame_script.hpp"
#include "ow/ui/help_state.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace ow::ui {

namespace {

using Loader = HelpState::Loader;

// ---- the GM tickets -------------------------------------------------------------------------------------------

bool hasPlayer(const GameWorld* world) { return world != nullptr && world->objects().find(world->player()) != nullptr; }

/// The text check of create and update (orig: 0x005AC170): more than 500 UTF-8 characters (String_Utf8Length
/// 0x0076EEA0: the bytes up to the NUL that are not continuation bytes) is ERR_TICKET_TEXT_TOO_LONG (0x16E); an empty
/// first token (String_NextToken with " \t\r\n", 0x00A16860: nothing but those) is ERR_TICKET_NO_TEXT (0x16D).
bool ticketTextAllowed(GameWorld& world, std::string_view text) {
    constexpr std::size_t kMaxCharacters = 500;
    std::size_t characters = 0;
    for (const char c : text) {
        if ((static_cast<unsigned char>(c) & 0xC0U) != 0x80U) {
            ++characters;
        }
    }
    if (characters > kMaxCharacters) {
        world.postChatLine(uiErrorLine("ERR_TICKET_TEXT_TOO_LONG"));
        return false;
    }
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        world.postChatLine(uiErrorLine("ERR_TICKET_NO_TEXT"));
        return false;
    }
    return true;
}

/// The text argument as the client reads it (lua_tolstring, then used as a C string: up to its first NUL).
std::string_view textArg(lua_State* L) {
    const char* text = lua_tostring(L, 1);
    return text != nullptr ? std::string_view{text, std::strlen(text)} : std::string_view{};
}

constexpr int kTicketProtection = 0x11; // Script_CheckProtected's kind for the ticket functions

/// 0x005AC8F0: a new ticket (needMoreHelp 0) needs none open; asking for more help needs a response waiting. Then
/// the active player and the text check, then CMSG_GMTICKET_CREATE with the chat ring.
void createTicket(lua_State* L, std::string_view text, bool needResponse, bool needMoreHelp) {
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return;
    }
    if (needMoreHelp ? world->gmResponseId() == 0 : world->gmTicketId() != 0) {
        return;
    }
    if (!hasPlayer(world) || !ticketTextAllowed(*world, text)) {
        return;
    }
    const auto lines = lua::owner(L).environment().chat.ticketChatLines(world->unixTime());
    world->createGmTicket(text, needResponse, needMoreHelp, lines);
}

// GetGMTicket() (orig: 0x005AD070 -> 0x005ACBF0): asks the server; UPDATE_TICKET answers.
int getGMTicket(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->requestGmTicket();
    }
    return 0;
}

// NewGMTicket(text, needResponse) (orig: 0x005AD080): a string and a boolean, then Script_CheckProtected(0x11).
int newGMTicket(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_type(L, 2) != LUA_TBOOLEAN) {
        return lua::raise(L, "Usage: NewGMTicket(ticketDescription, needResponse)");
    }
    if (!lua::allowProtected(L, kTicketProtection)) {
        return 0;
    }
    createTicket(L, textArg(L), lua_toboolean(L, 2) != 0, false);
    return 0;
}

// UpdateGMTicket(text) (orig: 0x005AD0F0 -> 0x005ACB50): with a ticket and no response waiting, the text check, then
// CMSG_GMTICKET_UPDATETEXT.
int updateGMTicket(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: UpdateGMTicket(ticketDescription)");
    }
    if (!lua::allowProtected(L, kTicketProtection)) {
        return 0;
    }
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr || world->gmTicketId() == 0 || world->gmResponseId() != 0) {
        return 0;
    }
    if (const std::string_view text = textArg(L); ticketTextAllowed(*world, text)) {
        world->updateGmTicketText(text);
    }
    return 0;
}

// DeleteGMTicket() (orig: 0x005AD140 -> 0x005ACC60): with a ticket and no response waiting.
int deleteGMTicket(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world != nullptr && world->gmTicketId() != 0 && world->gmResponseId() == 0) {
        world->deleteGmTicket();
    }
    return 0;
}

// GMResponseNeedMoreHelp(text) (orig: 0x005AD150): a new ticket on the response (0x005AC8F0 with needResponse and
// needMoreHelp 1).
int gmResponseNeedMoreHelp(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: GMResponseNeedMoreHelp(newTicketDescription)");
    }
    if (!lua::allowProtected(L, kTicketProtection)) {
        return 0;
    }
    createTicket(L, textArg(L), true, true);
    return 0;
}

// GMResponseResolve() (orig: 0x005AD1B0 -> 0x005ACCE0): with a response waiting, CMSG_GMRESPONSE_RESOLVE.
int gmResponseResolve(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world != nullptr && world->gmResponseId() != 0) {
        world->resolveGmResponse();
    }
    return 0;
}

// GetGMStatus() (orig: 0x005AD1C0): CMSG_GMTICKET_SYSTEMSTATUS; UPDATE_GM_STATUS answers.
int getGMStatus(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->requestGmStatus();
    }
    return 0;
}

// GMReportLag(type) (orig: 0x005AD020 -> 0x005ACF30): a number, truncated; sent with the active player.
int gmReportLag(lua_State* L) {
    const int type = lua::truncatedArg(L, 1, "Usage: GMReportLag(number)");
    GameWorld* world = lua::worldOf(L);
    if (hasPlayer(world)) {
        world->reportGmLag(type);
    }
    return 0;
}

// Stuck() (orig: 0x00510410): Spell_C_CastSpellAsPlayer(g_stuckSpell, 0, 0, 0). The client casts even a 0, which
// Spell_C_CastSpell 0x0080CCE0 drops at once (no Spell.dbc record, 0x004CFD20), so we skip it.
int stuck(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return 0;
    }
    if (const std::uint32_t spell = world->stuckSpell(); spell != 0) {
        world->castSpell(spell);
    }
    return 0;
}

// ---- the knowledge base ---------------------------------------------------------------------------------------

HelpState& helpOf(lua_State* L) { return lua::owner(L).environment().help; }

// KBSetup_BeginLoading(numArticles, page) (orig: 0x00551720 -> 0x00550E10): the numbers (lua_tonumber, unchecked) go
// into the URL only.
int kbSetupBeginLoading(lua_State* L) {
    helpOf(L).beginLoading(Loader::Setup);
    return 0;
}

// KBArticle_BeginLoading(id, searchType) (orig: 0x00551D60 -> 0x00551430): likewise, without a setup check.
int kbArticleBeginLoading(lua_State* L) {
    helpOf(L).beginLoading(Loader::Article);
    return 0;
}

// KBSetup_IsLoaded, KBQuery_IsLoaded, KBArticle_IsLoaded (orig: 0x00551760, 0x00551B90, 0x00551DA0): a real boolean
// (lua_pushboolean 0x0084E4D0) of state == 2.
int isLoaded(lua_State* L, Loader loader) {
    lua::pushBoolean(L, helpOf(L).loaded(loader));
    return 1;
}
int kbSetupIsLoaded(lua_State* L) { return isLoaded(L, Loader::Setup); }
int kbQueryIsLoaded(lua_State* L) { return isLoaded(L, Loader::Query); }
int kbArticleIsLoaded(lua_State* L) { return isLoaded(L, Loader::Article); }

// The getters raise their error unless their loader is loaded (each checks it first); the loaded side reads the XML
// documents the HTTP requests bring, which never come here (docs/re/help.md).
constexpr auto kNotLoaded = std::to_array<std::string_view>({
    "KBSetup_GetLanguageCount() failed because setup is not loaded",
    "KBSetup_GetLanguageData() failed because setup is not loaded",
    "KBSetup_GetCategoryCount() failed because setup is not loaded",
    "KBSetup_GetCategoryData() failed because setup is not loaded",
    "KBSetup_GetSubCategoryCount() failed because setup is not loaded",
    "KBSetup_GetSubCategoryData() failed because setup is not loaded",
    "KBSetup_GetArticleHeaderCount() failed because setup is not loaded",
    "KBSetup_GetArticleHeaderData() failed because setup is not loaded",
    "KBSetup_GetTotalArticleCount() failed because setup is not loaded",
    "KBQuery_BeginLoading() failed because setup is not loaded",
    "KBQuery_GetArticleHeaderCount() failed because query is not loaded",
    "KBQuery_GetArticleHeaderData() failed because query is not loaded",
    "KBQuery_GetTotalArticleCount() failed because query is not loaded",
    "KBArticle_GetData() failed because article is not loaded",
});

template <Loader L, std::size_t Message> int notLoaded(lua_State* state) {
    if (helpOf(state).loaded(L)) {
        return 0; // unreachable: no loader reaches the loaded state
    }
    return lua::raise(state, "{}", kNotLoaded.at(Message));
}

// KBSystem_GetMOTD, KBSystem_GetServerStatus, KBSystem_GetServerNotice (orig: 0x00551FB0, 0x00551FD0, 0x00551FF0)
// push 0x00BEA804, 0x00BEA810 and 0x00BEA81C, which nothing in Wow.exe writes: nil.

constexpr auto kHelpGlobals = std::to_array<luaL_Reg>({
    {.name = "GetGMTicket", .func = getGMTicket},
    {.name = "NewGMTicket", .func = newGMTicket},
    {.name = "UpdateGMTicket", .func = updateGMTicket},
    {.name = "DeleteGMTicket", .func = deleteGMTicket},
    {.name = "GMResponseNeedMoreHelp", .func = gmResponseNeedMoreHelp},
    {.name = "GMResponseResolve", .func = gmResponseResolve},
    {.name = "GetGMStatus", .func = getGMStatus},
    {.name = "GMReportLag", .func = gmReportLag},
    {.name = "Stuck", .func = stuck},
    {.name = "KBSetup_BeginLoading", .func = kbSetupBeginLoading},
    {.name = "KBSetup_IsLoaded", .func = kbSetupIsLoaded},
    {.name = "KBSetup_GetLanguageCount", .func = notLoaded<Loader::Setup, 0>},
    {.name = "KBSetup_GetLanguageData", .func = notLoaded<Loader::Setup, 1>},
    {.name = "KBSetup_GetCategoryCount", .func = notLoaded<Loader::Setup, 2>},
    {.name = "KBSetup_GetCategoryData", .func = notLoaded<Loader::Setup, 3>},
    {.name = "KBSetup_GetSubCategoryCount", .func = notLoaded<Loader::Setup, 4>},
    {.name = "KBSetup_GetSubCategoryData", .func = notLoaded<Loader::Setup, 5>},
    {.name = "KBSetup_GetArticleHeaderCount", .func = notLoaded<Loader::Setup, 6>},
    {.name = "KBSetup_GetArticleHeaderData", .func = notLoaded<Loader::Setup, 7>},
    {.name = "KBSetup_GetTotalArticleCount", .func = notLoaded<Loader::Setup, 8>},
    {.name = "KBQuery_BeginLoading", .func = notLoaded<Loader::Setup, 9>},
    {.name = "KBQuery_IsLoaded", .func = kbQueryIsLoaded},
    {.name = "KBQuery_GetArticleHeaderCount", .func = notLoaded<Loader::Query, 10>},
    {.name = "KBQuery_GetArticleHeaderData", .func = notLoaded<Loader::Query, 11>},
    {.name = "KBQuery_GetTotalArticleCount", .func = notLoaded<Loader::Query, 12>},
    {.name = "KBArticle_BeginLoading", .func = kbArticleBeginLoading},
    {.name = "KBArticle_IsLoaded", .func = kbArticleIsLoaded},
    {.name = "KBArticle_GetData", .func = notLoaded<Loader::Article, 13>},
    {.name = "KBSystem_GetMOTD", .func = lua::returnNil},
    {.name = "KBSystem_GetServerStatus", .func = lua::returnNil},
    {.name = "KBSystem_GetServerNotice", .func = lua::returnNil},
});

} // namespace

// ---- HelpState --------------------------------------------------------------------------------------------------

HelpState::State HelpState::state(Loader loader) const { return m_loaders.at(static_cast<std::size_t>(loader)).state; }

void HelpState::beginLoading(Loader loader) {
    auto& l = m_loaders.at(static_cast<std::size_t>(loader));
    if (l.state == State::Loading || l.queued) {
        return;
    }
    l.state = State::Loading;
    l.queued = true;
}

std::vector<HelpState::Event> HelpState::sync(GameWorld& world) {
    std::vector<Event> out;
    using Kind = GameWorld::GmEvent::Kind;
    for (auto& e : world.takeGmEvents()) {
        switch (e.kind) {
        case Kind::Error: world.postChatLine(uiErrorLine(std::move(e.error))); break;
        case Kind::UpdateTicket:
            // orig: 0x005AD240 "%d%s%f%f%f%d%d"
            if (e.ticket) {
                const auto& t = *e.ticket;
                out.push_back({
                    .name = "UPDATE_TICKET",
                    .args =
                        {
                            static_cast<double>(t.category),
                            t.text,
                            static_cast<double>(t.age),
                            static_cast<double>(t.oldestTicket),
                            static_cast<double>(t.updateTime),
                            static_cast<double>(t.assigned),
                            static_cast<double>(t.opened),
                        },
                });
            } else {
                out.push_back({.name = "UPDATE_TICKET", .args = {}});
            }
            break;
        case Kind::UpdateGmStatus:
            out.push_back({.name = "UPDATE_GM_STATUS", .args = {static_cast<double>(e.status)}});
            break;
        case Kind::SurveyDisplay: out.push_back({.name = "GMSURVEY_DISPLAY", .args = {}}); break;
        case Kind::ResponseReceived:
            out.push_back({.name = "GMRESPONSE_RECEIVED", .args = {std::move(e.text), std::move(e.response)}});
            break;
        }
    }
    // 0x00550A80: every queued loader that is no longer loading leaves the queue and fires; ours never got a request
    // going, so each fails here (vtable +0xC: 0x00552120, 0x00552320, 0x00552360).
    constexpr std::array<const char*, 3> kFailure{
        "KNOWLEDGE_BASE_SETUP_LOAD_FAILURE",
        "KNOWLEDGE_BASE_QUERY_LOAD_FAILURE",
        "KNOWLEDGE_BASE_ARTICLE_LOAD_FAILURE",
    };
    for (std::size_t i = 0; i < m_loaders.size(); ++i) {
        auto& l = m_loaders.at(i);
        if (!l.queued) {
            continue;
        }
        l.state = State::Failed;
        l.queued = false;
        out.push_back({.name = kFailure.at(i), .args = {}});
    }
    return out;
}

void FrameScript::registerHelpApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kHelpGlobals); }

} // namespace ow::ui
