/// @file glue_characters.cpp
/// The character screen's functions (orig: the table at 0x00AC4378, registered by 0x004DA5F0, and EnterWorld,
/// DisconnectFromServer and IsConnectedToServer from 0x00AC3E00), over FrameScript::environment.glue. The host
/// fills the list (setGlueCharacters) and answers EnterWorld, DisconnectFromServer and GetCharacterListUpdate.
/// docs/re/ui.md "The character screen".

#include "lua_helpers.hpp"

#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

namespace ow::ui {

namespace {

using lua::accept, lua::owner;

// Customize flags (CHAR_ENUM's +0x174) and character flags (+0x170) the screen reads.
constexpr std::uint32_t kFlagLockedForTransfer = 0x4;
constexpr std::uint32_t kFlagGhost = 0x2000;
constexpr std::uint32_t kFlagRename = 0x4000;
constexpr std::uint32_t kFlagLockedByBilling = 0x1000000;
constexpr std::uint32_t kCustomize = 0x1;
constexpr std::uint32_t kCustomizeFaction = 0x10000;
constexpr std::uint32_t kCustomizeRace = 0x100000;

FrameScript::GlueCharacters& glue(lua_State* L) { return owner(L).environment().glue; }

// The listed character at a 0-based index, or null.
const FrameScript::GlueCharacter* character(const FrameScript::GlueCharacters& glue, int index) {
    if (index < 0 || std::cmp_greater_equal(index, glue.characters.size())) {
        return nullptr;
    }
    return &glue.characters[static_cast<std::size_t>(index)];
}

template <typename Row> const Row* findRow(const std::vector<Row>& rows, int id) {
    const auto it = std::ranges::find(rows, id, &Row::id);
    return it != rows.end() ? &*it : nullptr;
}

// A race's or class's name for a sex (orig: 0x00715970, 0x007159E0): 0 male, 1 female, anything else the
// plain name.
template <typename Row> std::string_view sexedName(const Row& row, int sex) {
    if (sex != 0 && sex != 1) {
        return row.name;
    }
    return sexName(sex == 1, row.female, row.male, row.name);
}

void pushStringOrEmpty(lua_State* L, const std::string* text) {
    if (text != nullptr) {
        lua_pushlstring(L, text->data(), text->size());
    } else {
        lua_pushstring(L, "");
    }
}

// The model frame changed what it shows (orig: 0x004E3CD0 builds the character's model; openwow draws none yet),
// then UPDATE_SELECTED_CHARACTER with the 1-based index (orig: event 8, "%d").
// The selection's model is built again (orig: 0x004E3CD0, from SelectCharacter and the list's arrival): its
// facing starts at 0. A selection not listed (an empty list) builds nothing and keeps the facing.
void rebuildModel(FrameScript::GlueCharacters& g) {
    if (character(g, g.selected) != nullptr) {
        g.facing = 0.0f;
    }
}

void signalSelected(FrameScript& script) {
    const std::array<EventArg, 1> args{static_cast<double>(script.environment().glue.selected + 1)};
    script.fireEvent("UPDATE_SELECTED_CHARACTER", args);
}

// GetNumCharacters() (orig: 0x004E3140).
int getNumCharacters(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(glue(L).characters.size()));
    return 1;
}

// GetCharacterInfo(index) (orig: 0x004E3170): name, race, class, level, zone, sex (2 male, 3 female, the table
// at 0x009F3CD0), ghost, then whether a customize, race change or faction change is paid for (booleans).
// Out of range: nil, nil, nil, 0, 0 and five nils.
int getCharacterInfo(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetCharacterInfo(index)") - 1;
    const FrameScript& script = owner(L);
    const FrameScript::GlueCharacter* c = character(script.environment().glue, index);
    if (c == nullptr) {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        for (int i = 0; i < 5; ++i) {
            lua_pushnil(L);
        }
        return 10;
    }
    lua_pushlstring(L, c->name.data(), c->name.size());
    const auto* race = findRow(script.environment().races, c->race);
    const std::string_view raceName = race != nullptr ? sexedName(*race, c->sex) : std::string_view{};
    lua_pushlstring(L, raceName.data(), raceName.size());
    const auto* cls = findRow(script.environment().classes, c->classId);
    const std::string_view className = cls != nullptr ? sexedName(*cls, c->sex) : std::string_view{};
    lua_pushlstring(L, className.data(), className.size());
    lua_pushnumber(L, c->level);
    if (c->zone) {
        lua_pushlstring(L, c->zone->data(), c->zone->size());
    } else {
        lua_pushnil(L);
    }
    // The client indexes a two-entry table with the sex byte; 2 + sex is that table for 0 and 1 (a larger
    // byte reads past it in the client).
    lua_pushnumber(L, 2 + c->sex);
    lua::pushBoolean(L, static_cast<int>((c->flags & kFlagGhost) != 0));
    lua::pushBoolean(L, static_cast<int>((c->customizeFlags & kCustomize) != 0));
    lua::pushBoolean(L, static_cast<int>((c->customizeFlags & kCustomizeRace) != 0));
    lua::pushBoolean(L, static_cast<int>((c->customizeFlags & kCustomizeFaction) != 0));
    return 10;
}

// SelectCharacter(index) (orig: 0x004E4580): the 1-based index, anything not listed selecting the first; then
// UPDATE_SELECTED_CHARACTER.
int selectCharacter(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: SelectCharacter(index)") - 1;
    FrameScript& script = owner(L);
    FrameScript::GlueCharacters& g = script.environment().glue;
    g.selected = character(g, index) != nullptr ? index : 0;
    rebuildModel(g);
    signalSelected(script);
    return 0;
}

// GetSelectBackgroundModel(index) (orig: 0x004E3620): the background scene's name for the character. A death
// knight has the class's own (ChrClasses 6's file name), a gnome the dwarves' (3), a troll the orcs' (2), any
// other race its ChrRaces file name; an index not listed is the orcs'. "" without a row.
// Not modelled: the client answers "CharacterSelect" while the two flags at 0x00B38180 are both set
// (0x00428010); nothing in openwow sets them.
int getSelectBackgroundModel(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetSelectBackgroundModel(index)") - 1;
    const FrameScript& script = owner(L);
    const auto& env = script.environment();
    const std::string* file = nullptr;
    constexpr int kDeathKnight = 6;
    constexpr int kDwarf = 3;
    constexpr int kGnome = 7;
    constexpr int kTroll = 8;
    constexpr int kOrc = 2;
    if (const FrameScript::GlueCharacter* c = character(env.glue, index); c == nullptr) {
        const auto* race = findRow(env.races, kOrc);
        file = race != nullptr ? &race->file : nullptr;
    } else if (c->classId == kDeathKnight) {
        const auto* cls = findRow(env.classes, kDeathKnight);
        file = cls != nullptr ? &cls->file : nullptr;
    } else {
        int raceId = c->race;
        if (raceId == kGnome) {
            raceId = kDwarf;
        } else if (raceId == kTroll) {
            raceId = kOrc;
        }
        const auto* race = findRow(env.races, raceId);
        file = race != nullptr ? &race->file : nullptr;
    }
    pushStringOrEmpty(L, file);
    return 1;
}

// EnterWorld() (orig: 0x004DC510 -> 0x004D9BD0): connected and with a character selected, a locked one opens the
// OKAY dialog (CHAR_LOGIN_LOCKED_FOR_TRANSFER, CHAR_LOGIN_LOCKED_BY_BILLING), one that must be renamed fires
// FORCE_RENAME_CHARACTER, one whose race or class needs more than the account's expansion says
// CHAR_LOGIN_DISABLED; else lastCharacterIndex becomes the selection and the host logs the character in.
// Not modelled: the client's declension check (FORCE_DECLINE_CHARACTER), which only a Russian client makes.
int enterWorld(lua_State* L) {
    FrameScript& script = owner(L);
    const auto& env = script.environment();
    const FrameScript::GlueCharacter* c = character(env.glue, env.glue.selected);
    if (!env.glue.connected || c == nullptr) {
        return 0;
    }
    const auto okay = [&](std::string_view text) {
        const std::array<std::string, 2> args{"OKAY", script.globalText(text)};
        script.fireEvent("OPEN_STATUS_DIALOG", args);
        return 0;
    };
    if ((c->flags & kFlagLockedForTransfer) != 0) {
        return okay("CHAR_LOGIN_LOCKED_FOR_TRANSFER");
    }
    if ((c->flags & kFlagLockedByBilling) != 0) {
        return okay("CHAR_LOGIN_LOCKED_BY_BILLING");
    }
    if ((c->flags & kFlagRename) != 0) {
        const std::array<std::string, 1> args{"CHAR_RENAME_DESCRIPTION"};
        script.fireEvent("FORCE_RENAME_CHARACTER", args);
        return 0;
    }
    const auto* race = findRow(env.races, c->race);
    const auto* cls = findRow(env.classes, c->classId);
    if (race == nullptr || race->expansion > env.expansion || cls == nullptr || cls->expansion > env.expansion) {
        return okay("CHAR_LOGIN_DISABLED");
    }
    if (env.cvars != nullptr) {
        env.cvars->setInt("lastCharacterIndex", env.glue.selected);
    }
    if (script.enterWorld) {
        script.enterWorld(static_cast<std::size_t>(env.glue.selected));
    }
    return 0;
}

// DisconnectFromServer() (orig: 0x004DDA10): the realm connection closes; the host drops its session.
int disconnectFromServer(lua_State* L) {
    FrameScript& script = owner(L);
    script.environment().glue.connected = false;
    if (script.disconnectFromServer) {
        script.disconnectFromServer();
    }
    return 0;
}

// IsConnectedToServer() (orig: 0x004DDA50): 1 at a realm, else nil.
int isConnectedToServer(lua_State* L) {
    lua::pushFlag(L, glue(L).connected);
    return 1;
}

// GetCharacterListUpdate() (orig: 0x004E4530): the list is emptied and asked for again: the CANCEL status dialog
// says CHAR_LIST_RETRIEVING (0x004D95C0) and the host sends CMSG_CHAR_ENUM, answering with setGlueCharacters.
int getCharacterListUpdate(lua_State* L) {
    FrameScript& script = owner(L);
    script.environment().glue.characters.clear();
    const std::array<std::string, 2> args{"CANCEL", script.globalText("CHAR_LIST_RETRIEVING")};
    script.fireEvent("OPEN_STATUS_DIALOG", args);
    if (script.characterListUpdate) {
        script.characterListUpdate();
    }
    return 0;
}

// SetCharSelectModelFrame("frameName") (orig: 0x004E2F60): the Model frame the background goes into, when there
// is a frame of that name.
int setCharSelectModelFrame(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: SetCharSelectModelFrame("frameName"))");
    }
    FrameScript& script = owner(L);
    const char* name = lua_tostring(L, 1);
    if (script.registry().findFrame(name) != nullptr) {
        script.environment().glue.modelFrame = name;
    }
    return 0;
}

// SetCharSelectBackground("filename") (orig: 0x004E44E0 -> 0x004E3C10): the model frame shows the file, unless
// the path is empty or already what it shows (compared without case).
int setCharSelectBackground(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: SetCharSelectBackground("filename"))");
    }
    const FrameScript& script = owner(L);
    const std::string path = lua_tostring(L, 1);
    Frame* frame = script.environment().glue.modelFrame.empty()
                       ? nullptr
                       : script.registry().findFrame(script.environment().glue.modelFrame);
    if (frame == nullptr || path.empty() || core::iequals(frame->model.file, path)) {
        return 0;
    }
    script.setModel(*frame, path);
    return 0;
}

// GetCharacterSelectFacing() (orig: 0x004E3000): the facing in degrees.
int getCharacterSelectFacing(lua_State* L) {
    lua_pushnumber(L, glue(L).facing * 180.0f / std::numbers::pi_v<float>);
    return 1;
}

// SetCharacterSelectFacing(degrees) (orig: 0x004E3030 -> 0x004E2E70): kept while a character is listed (the
// client keeps it while it has a character model), and turns the model (app::GlueModelScene). Answers its
// argument, as the client's return count leaves it.
int setCharacterSelectFacing(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: SetCharacterSelectFacing(degrees)");
    }
    auto& g = glue(L);
    if (!g.characters.empty()) {
        g.facing = static_cast<float>(lua_tonumber(L, 1)) * std::numbers::pi_v<float> / 180.0f;
    }
    return 1;
}

constexpr auto kCharacterGlobals = std::to_array<luaL_Reg>({
    {.name = "SetCharSelectModelFrame", .func = setCharSelectModelFrame},
    {.name = "SetCharSelectBackground", .func = setCharSelectBackground},
    {.name = "GetCharacterListUpdate", .func = getCharacterListUpdate},
    {.name = "GetNumCharacters", .func = getNumCharacters},
    {.name = "GetCharacterInfo", .func = getCharacterInfo},
    {.name = "SelectCharacter", .func = selectCharacter},
    // orig: 0x004E2FD0: the character model's animation; openwow's model plays Stand
    {.name = "UpdateSelectionCustomizationScene", .func = accept},
    {.name = "GetCharacterSelectFacing", .func = getCharacterSelectFacing},
    {.name = "SetCharacterSelectFacing", .func = setCharacterSelectFacing},
    {.name = "GetSelectBackgroundModel", .func = getSelectBackgroundModel},
    {.name = "EnterWorld", .func = enterWorld},
    {.name = "DisconnectFromServer", .func = disconnectFromServer},
    {.name = "IsConnectedToServer", .func = isConnectedToServer},
    // the client sends CMSG_REALM_SPLIT; openwow does not ask yet, so the realm split notice never shows
    {.name = "RequestRealmSplitInfo", .func = accept},
});

} // namespace

void FrameScript::setGlueCharacters(std::vector<GlueCharacter> characters) {
    GlueCharacters& g = m_environment.glue;
    g.characters = std::move(characters);
    const int index =
        m_environment.cvars != nullptr ? m_environment.cvars->getInt("lastCharacterIndex").value_or(0) : 0;
    g.selected = character(g, index) != nullptr ? index : 0;
    rebuildModel(g);
    signalSelected(*this);
    fireEvent("CHARACTER_LIST_UPDATE");
}

void FrameScript::registerGlueCharacterApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kCharacterGlobals); }

} // namespace ow::ui
