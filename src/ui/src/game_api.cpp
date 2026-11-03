/// @file game_api.cpp
/// The in-game global Lua API (orig: CGGameUI's script registration 0x005120E0: the table at 0x00AC80B0
/// and 63 more, ~2000 functions; names in docs/re/lua-api.md). This file has the functions FrameXML calls
/// while it loads and through VARIABLES_LOADED, PLAYER_LOGIN and PLAYER_ENTERING_WORLD.
///
/// The systems most of them read (the object manager, the party, the battlegrounds, the LFG queue, the
/// chat channels, voice) are not wired to the UI yet. Each function answers the way its original does
/// when that system holds nothing: no player object, no group, no queue. Where the original falls back to
/// the character the glue screens selected (UnitName("player") and the like before the player object
/// exists), so do we, through FrameScript::Environment::character. docs/re/ui.md "The in-game API".

#include "lua_helpers.hpp"

#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ow::ui {

namespace {

using lua::accept, lua::owner, lua::returnFalse, lua::returnNil, lua::returnZero;

void pushNils(lua_State* L, int count) {
    for (int i = 0; i < count; ++i) {
        lua_pushnil(L);
    }
}
void pushZeros(lua_State* L, int count) {
    for (int i = 0; i < count; ++i) {
        lua_pushnumber(L, 0);
    }
}
/// 1 or nil, the client's usual boolean.
void pushFlag(lua_State* L, bool value) {
    if (value) {
        lua_pushnumber(L, 1);
    } else {
        lua_pushnil(L);
    }
}
/// The usage check most functions start with: raise `usage` unless argument 1 is a string (a number
/// counts, as lua_isstring says).
const char* checkString(lua_State* L, int index, const char* usage) {
    if (lua_isstring(L, index) == 0) {
        lua::raise(L, "{}", usage);
    }
    return lua_tostring(L, index);
}
int checkInt(lua_State* L, int index, const char* usage) {
    if (lua_isnumber(L, index) == 0) {
        lua::raise(L, "{}", usage);
    }
    return static_cast<int>(std::lround(lua_tonumber(L, index)));
}

bool isPlayer(std::string_view unit) { return core::iequals(unit, "player"); }

// A class's or race's name for a sex (orig: 0x007159E0): that sex's name, else the other's, else the plain one.
std::string_view sexName(bool female, std::string_view femaleName, std::string_view maleName, std::string_view plain) {
    const std::string_view first = female ? femaleName : maleName;
    const std::string_view second = female ? maleName : femaleName;
    if (!first.empty()) {
        return first;
    }
    return !second.empty() ? second : plain;
}

// --- the client and its CVars --------------------------------------------------------------------

// The CVar `name` as GetCVar sees it: a registered one without the 0x40 flag (hidden from scripts; orig:
// the test `(flags >> 6 & 1) == 0` in 0x00510040), else none.
const core::CVar* scriptCVar(lua_State* L, const char* name) {
    const core::CVarRegistry* cvars = owner(L).environment.cvars;
    const core::CVar* var = cvars != nullptr ? cvars->find(name) : nullptr;
    return var != nullptr && (var->flags() & 0x40U) == 0 ? var : nullptr;
}
// GetCVar("cvar") (orig: 0x00510040): the value, nil for an unknown one.
int getCVar(lua_State* L) {
    const core::CVar* var = scriptCVar(L, checkString(L, 1, "Usage: GetCVar(\"cvar\")"));
    if (var == nullptr) {
        return returnNil(L);
    }
    lua_pushlstring(L, var->value().data(), var->value().size());
    return 1;
}
// GetCVarBool("cvar") (orig: 0x005100C0): 1 when the value reads as true, else nil.
int getCVarBool(lua_State* L) {
    const core::CVar* var = scriptCVar(L, checkString(L, 1, "Usage: GetCVarBool(\"cvar\")"));
    pushFlag(L, var != nullptr && var->getBool());
    return 1;
}
// GetCVarDefault("cvar") (orig: 0x00510150): the registration's default; an unknown one is an error.
int getCVarDefault(lua_State* L) {
    const char* name = checkString(L, 1, "Usage: GetCVarDefault(\"cvar\")");
    const core::CVar* var = scriptCVar(L, name);
    if (var == nullptr) {
        return lua::raise(L, "Couldn't find CVar named '{}'", name);
    }
    lua_pushlstring(L, var->defaultValue().data(), var->defaultValue().size());
    return 1;
}
// GetCVarMin/GetCVarMax("cvar") (orig: 0x00514D40, 0x00514E30): only farclip has a range (177 to 1277) and
// extShadowQuality a minimum (0); any other CVar answers nil, an unknown one is an error.
int cvarBound(lua_State* L, const char* usage, bool maximum) {
    const char* name = checkString(L, 1, usage);
    if (scriptCVar(L, name) == nullptr) {
        return lua::raise(L, "Couldn't find CVar named '{}'", name);
    }
    if (core::iequals(name, "farclip")) {
        lua_pushnumber(L, maximum ? 1277.0 : 177.0);
    } else if (core::iequals(name, "extShadowQuality") && !maximum) {
        lua_pushnumber(L, 0.0);
    } else {
        lua_pushnil(L);
    }
    return 1;
}
int getCVarMin(lua_State* L) { return cvarBound(L, "Usage: GetCVarMin(\"cvar\")", false); }
int getCVarMax(lua_State* L) { return cvarBound(L, "Usage: GetCVarMax(\"cvar\")", true); }
// SetCVar("cvar", value[, "scriptCvar"]) (orig: 0x00514C10); an unknown CVar is an error.
int setCVar(lua_State* L) {
    const char* name = checkString(L, 1, R"(Usage: SetCVar("cvar", value [, "scriptCvar"))");
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: SetCVar("cvar", value [, "scriptCvar"))");
    }
    core::CVarRegistry* cvars = owner(L).environment.cvars;
    if (scriptCVar(L, name) == nullptr || cvars == nullptr) {
        return lua::raise(L, "Couldn't find CVar named '{}'", name);
    }
    (void)cvars->set(name, lua_tostring(L, 2)); // a callback may refuse the value; the client says nothing then
    return 0;
}
// RegisterForSave("variable") (orig: 0x0052B470): saved with the character's SavedVariables.lua, which
// openwow does not write yet.
int registerForSave(lua_State* L) {
    checkString(L, 1, "Usage: RegisterForSave(\"variable\")");
    return 0;
}
// GetTime() (orig: 0x006081F0): OsGetAsyncTimeMs, the milliseconds since the machine started, in
// seconds; the steady clock counts from the same point on Linux.
int getTime(lua_State* L) {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    lua_pushnumber(L, std::chrono::duration<double>(now).count());
    return 1;
}
// GetExistingLocales() (orig: 0x00511C80): every locale the install has data for; ours is the client's own.
int getExistingLocales(lua_State* L) {
    lua_pushstring(L, owner(L).environment.locale.c_str());
    return 1;
}
// GetExpansionLevel and GetAccountExpansionLevel are one function (orig: 0x004DDC20): the account's.
int getExpansionLevel(lua_State* L) {
    lua_pushnumber(L, owner(L).environment.expansion);
    return 1;
}
// GetScreenWidth/GetScreenHeight (orig: 0x0051AEF0, 0x0051AF50): the screen in UIParent's units.
int getScreenWidth(lua_State* L) {
    const auto& environment = owner(L).environment;
    lua_pushnumber(L, environment.screenWidth / environment.uiParentScale);
    return 1;
}
int getScreenHeight(lua_State* L) {
    const auto& environment = owner(L).environment;
    lua_pushnumber(L, environment.screenHeight / environment.uiParentScale);
    return 1;
}
// PlaySound("sound") (orig: 0x009858B0): a SoundEntries name; there is no sound yet (T-0127).
int playSound(lua_State* L) {
    checkString(L, 1, "Usage: PlaySound(\"sound\")");
    return 0;
}
// TriggerTutorial("tutorial") (orig: 0x005308D0): tutorials are not shown.
int triggerTutorial(lua_State* L) {
    checkString(L, 1, "Usage: Trigger(\"tutorial\")");
    return 0;
}

// --- add-ons -------------------------------------------------------------------------------------

// The add-on LoadAddOn/IsAddOnLoaded name: by name, or by index into the list (orig: 0x00528920).
const char* addOnName(lua_State* L, const char* usage) {
    if (lua_isnumber(L, 1) == 0) {
        return checkString(L, 1, usage);
    }
    // The list is in the host's order; openwow does not number add-ons, so an index is out of range.
    return lua::raise(L, "AddOn index must be in the range of 1 to {}", 0), nullptr;
}
// LoadAddOn(index or "name") (orig: 0x00528920): 1 when it is loaded (now or before), else nil and the
// reason ("MISSING", "DISABLED", "DEP_..."; the table at 0x00AD17B4).
int loadAddOn(lua_State* L) {
    const std::string name = addOnName(L, R"(Usage: LoadAddOn(index or "name"))");
    const FrameScript& script = owner(L);
    const std::string reason = script.loadAddOn ? script.loadAddOn(name) : "MISSING";
    if (reason.empty()) {
        lua_pushnumber(L, 1);
        lua_pushnil(L);
        return 2;
    }
    lua_pushnil(L);
    lua_pushstring(L, reason.c_str());
    return 2;
}
// IsAddOnLoaded(index or "name") (orig: 0x00511B30): whether it is loaded, and whether it finished loading.
int isAddOnLoaded(lua_State* L) {
    const std::string name = addOnName(L, R"(Usage: IsAddOnLoaded(index or "name"))");
    const FrameScript& script = owner(L);
    const bool loaded = script.addOnLoaded && script.addOnLoaded(name);
    pushFlag(L, loaded);
    pushFlag(L, loaded);
    return 2;
}

// --- static tables -------------------------------------------------------------------------------

// FillLocalizedClassList(classTable[, isFemale]) (orig: 0x0060A510): classTable[file] = the class's name,
// for every ChrClasses row; the name for the sex asked for, else the other one, else the plain name
// (orig: 0x007159E0). Returns the table.
int fillLocalizedClassList(lua_State* L) {
    if (lua_type(L, 1) != LUA_TTABLE) {
        return lua::raise(L, "Usage: FillLocalizedClassList(classTable[, isFemale])");
    }
    const bool female = lua_toboolean(L, 2) != 0;
    lua_settop(L, 1);
    for (const auto& c : owner(L).environment.classes) {
        const std::string_view name = sexName(female, c.female, c.male, c.name);
        lua_pushstring(L, c.file.c_str());
        lua_pushlstring(L, name.data(), name.size());
        lua_settable(L, 1);
    }
    return 1;
}
// RegisterStaticConstants(table) (orig: 0x005AC320): the table at 0x00ACFAC0.
int registerStaticConstants(lua_State* L) {
    if (lua_type(L, 1) != LUA_TTABLE) {
        return lua::raise(L, "Usage: RegisterStaticConstants(table)");
    }
    static constexpr std::array<std::string_view, 7> kNames{
        "STATIC_CONSTANTS", "Loot", "AuctionHouse", "Mail", "Chat", "Movement", "Spell",
    };
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        lua_pushlstring(L, kNames[i].data(), kNames[i].size());
        lua_pushnumber(L, static_cast<double>(i));
        lua_settable(L, 1);
    }
    return 0;
}
// GetItemQualityColor(quality) (orig: 0x00510E20): r, g, b and the "|cff..." escape from the tables at
// 0x00AD2D84 and 0x00AD2A84; a quality past 7 is 1 (white).
int getItemQualityColor(lua_State* L) {
    struct Quality {
        unsigned char r, g, b;
        const char* escape;
    };
    static constexpr std::array<Quality, 8> kQualities{
        {
            {.r = 157, .g = 157, .b = 157, .escape = "|cff9d9d9d"},
            {.r = 255, .g = 255, .b = 255, .escape = "|cffffffff"},
            {.r = 30, .g = 255, .b = 0, .escape = "|cff1eff00"},
            {.r = 0, .g = 112, .b = 221, .escape = "|cff0070dd"},
            {.r = 163, .g = 53, .b = 238, .escape = "|cffa335ee"},
            {.r = 255, .g = 128, .b = 0, .escape = "|cffff8000"},
            {.r = 230, .g = 204, .b = 128, .escape = "|cffe6cc80"},
            {.r = 230, .g = 204, .b = 128, .escape = "|cffe6cc80"},
        },
    };
    const auto index = static_cast<unsigned>(checkInt(L, 1, "Usage: GetItemQualityColor(index)"));
    const Quality& q = kQualities[index < kQualities.size() ? index : 1];
    for (const unsigned char c : {q.r, q.g, q.b}) {
        lua_pushnumber(L, c / 255.0);
    }
    lua_pushstring(L, q.escape);
    return 4;
}
// GetInventorySlotInfo("slotName") (orig: 0x005E7D60): the slot's id and empty-slot texture from
// PaperDollItemFrame.dbc, and 1 for the ranged slot (18; its relic check); an unknown name is an error.
int getInventorySlotInfo(lua_State* L) {
    if (lua_isstring(L, 1) != 0) {
        const std::string_view name = lua_tostring(L, 1);
        for (const auto& slot : owner(L).environment.inventorySlots) {
            if (!core::iequals(slot.name, name)) {
                continue;
            }
            lua_pushnumber(L, slot.id);
            lua_pushstring(L, slot.texture.c_str());
            pushFlag(L, slot.id == 18);
            return 3;
        }
    }
    return lua::raise(L, "Invalid inventory slot in GetInventorySlotInfo");
}

// --- the player and other units ------------------------------------------------------------------
// The unit functions find the unit's object first (0x0060ABF0 resolves the token, the object manager the
// GUID). There are no objects yet, so every unit is missing; "player" falls back to the selected
// character where the original does.

// UnitName("unit") (orig: 0x0060E740): "player" is the selected character's name and nil; a unit
// that does not resolve is nil, nil.
int unitName(lua_State* L) {
    if (isPlayer(checkString(L, 1, "Usage: UnitName(\"unit\")"))) {
        lua_pushstring(L, owner(L).environment.character.name.c_str());
        lua_pushnil(L);
        return 2;
    }
    pushNils(L, 2);
    return 2;
}
// The class row with id `id`, or null.
const FrameScript::ClassInfo* findClass(lua_State* L, int id) {
    for (const auto& c : owner(L).environment.classes) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}
// UnitClass("unit") (orig: 0x0060FEC0): "player" is the selected character's class (its name for the
// character's sex, 0x007159E0, and its file name); anything else without an object is nil, nil.
int unitClass(lua_State* L) {
    const auto& character = owner(L).environment.character;
    const FrameScript::ClassInfo* c =
        isPlayer(checkString(L, 1, "Usage: UnitClass(\"unit\")")) ? findClass(L, character.classId) : nullptr;
    if (c == nullptr) {
        pushNils(L, 2);
        return 2;
    }
    const std::string_view name = sexName(character.sex == 1, c->female, c->male, c->name);
    lua_pushlstring(L, name.data(), name.size());
    lua_pushstring(L, c->file.c_str());
    return 2;
}
// The selected character's race row, or null (none, or not "player").
const FrameScript::RaceInfo* playerRace(lua_State* L, const char* unit) {
    if (!isPlayer(unit)) {
        return nullptr;
    }
    for (const auto& r : owner(L).environment.races) {
        if (r.id == owner(L).environment.character.race) {
            return &r;
        }
    }
    return nullptr;
}
// UnitRace("unit") (orig: 0x0060FD40): "player" is the selected character's race, its name for the
// character's sex and its file name (the in-memory row's +0x2C); without one nil, nil.
int unitRace(lua_State* L) {
    const FrameScript::RaceInfo* r = playerRace(L, checkString(L, 1, "Usage: UnitRace(\"unit\")"));
    if (r == nullptr) {
        pushNils(L, 2);
        return 2;
    }
    const std::string_view name = sexName(owner(L).environment.character.sex == 1, r->female, r->male, r->name);
    lua_pushlstring(L, name.data(), name.size());
    lua_pushstring(L, r->file.c_str());
    return 2;
}
// UnitFactionGroup("unit") (orig: 0x0060D0A0): "player" is the selected character's race's faction group,
// its internal and its localised name; without one nil, nil.
int unitFactionGroup(lua_State* L) {
    const FrameScript::RaceInfo* r = playerRace(L, checkString(L, 1, "Usage: UnitFactionGroup(\"unit\")"));
    if (r == nullptr || r->factionGroup.empty()) {
        pushNils(L, 2);
        return 2;
    }
    lua_pushstring(L, r->factionGroup.c_str());
    lua_pushstring(L, r->factionName.c_str());
    return 2;
}
// UnitLevel("unit") (orig: 0x0060F9E0): the selected character's level for "player", 0 without a unit.
int unitLevel(lua_State* L) {
    const bool player = isPlayer(checkString(L, 1, "Usage: UnitLevel(\"unit\")"));
    lua_pushnumber(L, player ? owner(L).environment.character.level : 0);
    return 1;
}
// The unit functions that answer one number, 0 without the unit's object: UnitXP (0x0060EA60), UnitXPMax
// (0x0060EAE0), UnitHealthMax (0x0060EC60), UnitPowerMax (0x0060EF40), UnitPVPRank (0x00611C40).
int unitZero(lua_State* L, const char* usage) {
    checkString(L, 1, usage);
    lua_pushnumber(L, 0);
    return 1;
}
int unitXP(lua_State* L) { return unitZero(L, "Usage: UnitXP(\"unit\")"); }
int unitXPMax(lua_State* L) { return unitZero(L, "Usage: UnitXPMax(\"unit\")"); }
int unitHealthMax(lua_State* L) { return unitZero(L, "Usage: UnitHealthMax(\"unit\")"); }
int unitPowerMax(lua_State* L) { return unitZero(L, R"(Usage: UnitPowerMax("unit"[, type]))"); }
int unitPVPRank(lua_State* L) { return unitZero(L, "Usage: UnitPVPRank(\"unit\")"); }
// UnitPowerType("unit"[, index]) (orig: 0x0060F100): 0 and "" without the unit.
int unitPowerType(lua_State* L) {
    checkString(L, 1, "Usage: UnitPowerType(\"unit\"[, index])");
    lua_pushnumber(L, 0);
    lua_pushstring(L, "");
    return 2;
}
// UnitAura, UnitCastingInfo, UnitChannelInfo (orig: 0x00614D40, 0x00611DF0, 0x00612090): nothing without
// the unit.
int unitAura(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: UnitAura("unit", [index] or ["name", "rank"][, "filter"]))");
    }
    return 0;
}
int unitCastingInfo(lua_State* L) {
    checkString(L, 1, "Usage: UnitCastingInfo(\"unit\")");
    return 0;
}
int unitChannelInfo(lua_State* L) {
    checkString(L, 1, "Usage: UnitChannelInfo(\"unit\")");
    return 0;
}
// SetPortraitTexture(texture, "unit") (orig: 0x006113E0): without the unit the texture is cleared and the
// answer is false.
int setPortraitTexture(lua_State* L) {
    checkString(L, 2, R"(Usage: SetPortraitTexture(texture, "unit"))");
    if (auto* region = dynamic_cast<Region*>(FrameScript::toObject(L, 1))) {
        region->texture.clear();
    }
    lua_pushboolean(L, 0);
    return 1;
}
// GetMoney (orig: 0x0060FBA0): the player's coins; 0 without the player.
// GetCursorMoney (orig: 0x00515A50): the coins on the cursor; none.

// --- action bars, pets, totems -------------------------------------------------------------------

// GetActionBarPage() (orig: 0x005A7FD0): the page, 1-based; 1 while a bonus bar overrides it.
int getActionBarPage(lua_State* L) {
    lua_pushnumber(L, 1);
    return 1;
}
// The action-slot queries (orig: HasAction 0x005A8220, GetActionTexture 0x005A9B30, GetActionText 0x005A7D90,
// IsEquippedAction 0x005A8BC0, IsConsumableAction 0x005A9C80, IsStackableAction 0x005A8720): an empty slot
// is nil. The action bar is not wired to the UI yet, so every slot is empty.
int emptyActionSlot(lua_State* L, const char* usage) {
    checkInt(L, 1, usage);
    return returnNil(L);
}
int hasAction(lua_State* L) { return emptyActionSlot(L, "Usage: HasAction(slot)"); }
int getActionTexture(lua_State* L) { return emptyActionSlot(L, "Usage: GetActionTexture(slot)"); }
int getActionText(lua_State* L) { return emptyActionSlot(L, "Usage: GetActionText(slot)"); }
int isEquippedAction(lua_State* L) { return emptyActionSlot(L, "Usage: IsEquippedAction(slot)"); }
int isConsumableAction(lua_State* L) { return emptyActionSlot(L, "Usage: IsConsumableAction(slot)"); }
int isStackableAction(lua_State* L) { return emptyActionSlot(L, "Usage: IsStackableAction(slot)"); }
// GetActionBarToggles() (orig: 0x005A8790): the four extra bars, off.
int getActionBarToggles(lua_State* L) {
    pushNils(L, 4);
    return 4;
}
// GetPetActionInfo(index) (orig: 0x005D4EC0): seven nils without a pet.
int getPetActionInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetPetActionInfo(index)");
    pushNils(L, 7);
    return 7;
}
// IsPetAttackAction(index) (orig: 0x005D5A10): false without a pet.
int isPetAttackAction(lua_State* L) {
    checkInt(L, 1, "Usage: IsPetAttackAction(index)");
    return returnFalse(L);
}
// GetPetActionCooldown(index) (orig: 0x005D5280): start, duration and enable, all 0 without a pet.
int getPetActionCooldown(lua_State* L) {
    checkInt(L, 1, "Usage: GetPetActionCooldown(index)");
    pushZeros(L, 3);
    return 3;
}
// GetMultiCastBarOffset() (orig: 0x005B71E0): the totem bar's first action page, 6 (0x00A0B708).
int getMultiCastBarOffset(lua_State* L) {
    lua_pushnumber(L, 6);
    return 1;
}
// GetTotemInfo(slot) (orig: 0x0051D330): false, "", 0, 0, "" for an empty slot; slots are 1 to 4.
int getTotemInfo(lua_State* L) {
    const int slot = checkInt(L, 1, "Usage: GetTotemInfo(slot)");
    if (slot < 1 || slot > 4) {
        return lua::raise(L, "Totem slot must be in range of 1 to {}", 4);
    }
    lua_pushboolean(L, 0);
    lua_pushstring(L, "");
    pushZeros(L, 2);
    lua_pushstring(L, "");
    return 5;
}
// GetRuneType(slot) (orig: 0x006131E0): nothing without a rune in the slot.
int getRuneType(lua_State* L) {
    checkInt(L, 1, "Usage: Script_GetRuneType(slot)");
    return 0;
}
// UnitHasVehicleUI (orig: 0x00613740) and IsPossessBarVisible (orig: 0x005A8820): false without a vehicle.

// --- spells, skills, inventory, quests -----------------------------------------------------------

// GetSpellTabInfo(index) (orig: 0x0053BE70): a tab that does not exist is nil, nil, 0, 0, 0, 0.
int getSpellTabInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetSpellTabInfo(index)");
    pushNils(L, 2);
    pushZeros(L, 4);
    return 6;
}
// HasPetSpells() (orig: 0x0053DD30): nil, nil without pet spells.
int hasPetSpells(lua_State* L) {
    pushNils(L, 2);
    return 2;
}
// GetCompanionInfo(type, index) (orig: 0x0053E2C0): nothing for a companion that does not exist.
int getCompanionInfo(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: GetCompanionInfo(type, index)");
    }
    return 0;
}
// SetSelectedSkill(index) (orig: 0x005CD860): selects nothing without skill lines.
int setSelectedSkill(lua_State* L) {
    checkInt(L, 1, "Usage: SetSelectedSkill(index)");
    return 0;
}
// SelectQuestLogEntry(index) (orig: 0x005E02F0).
int selectQuestLogEntry(lua_State* L) {
    checkInt(L, 1, "Usage: SelectQuestLogEntry(index)");
    return 0;
}
// GetContainerNumFreeSlots(index) (orig: 0x005D7590): 0 for a bag that is not there.
int getContainerNumFreeSlots(lua_State* L) {
    checkInt(L, 1, "Usage: GetContainerFreeSlots(index)");
    return returnZero(L);
}
// GetInventoryAlertStatus(index) (orig: 0x005E7FA0): 0, nothing is damaged.
int getInventoryAlertStatus(lua_State* L) {
    checkInt(L, 1, "Usage: GetInventoryAlertStatus(index)");
    return returnZero(L);
}
// GetNumBankSlots() (orig: 0x0057BAB0): no slots bought, and nil (not full).
int getNumBankSlots(lua_State* L) {
    lua_pushnumber(L, 0);
    lua_pushnil(L);
    return 2;
}

// --- money and honour ----------------------------------------------------------------------------

// GetHonorCurrency / GetArenaCurrency (orig: 0x0060FC40, 0x0060FCC0): the player's points and the cap
// (75000 at 0x00A23358, 10000 at 0x00A1AD58).
int getHonorCurrency(lua_State* L) {
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 75000);
    return 2;
}
int getArenaCurrency(lua_State* L) {
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 10000);
    return 2;
}
// The PvP statistics (orig: GetPVPSessionStats 0x00611A20, GetPVPYesterdayStats 0x00611AD0,
// GetPVPLifetimeStats 0x00611B80): 0, 0 without the player.
int twoZeros(lua_State* L) {
    pushZeros(L, 2);
    return 2;
}
// GetPVPRankInfo(rank[, unit]) (orig: 0x00611CB0): the global string PVP_RANK_<rank>_<faction> for ranks 1
// to 18 and the rank's number (rank - 5 below 5, else rank - 4); without that string nil and 0. The
// faction comes from the unit or the player, so without one it is 0.
int getPVPRankInfo(lua_State* L) {
    const int rank = checkInt(L, 1, "Usage: GetPVPRankInfo(rank [, unit])");
    if (rank >= 1 && rank <= 18) {
        lua_getfield(L, LUA_GLOBALSINDEX, std::format("PVP_RANK_{}_0", rank).c_str());
        if (lua_type(L, -1) == LUA_TSTRING && lua_objlen(L, -1) > 0) {
            lua_pushnumber(L, rank < 5 ? rank - 5 : rank - 4);
            return 2;
        }
        lua_pop(L, 1);
    }
    lua_pushnil(L);
    lua_pushnumber(L, 0);
    return 2;
}
// GetArenaTeam(team) (orig: 0x005A3860): no team: nil and 21 zeros.
int getArenaTeam(lua_State* L) {
    checkInt(L, 1, "Usage: GetArenaTeam(team)");
    lua_pushnil(L);
    pushZeros(L, 21);
    return 22;
}

// --- the world and the map -----------------------------------------------------------------------

// GetZonePVPInfo() (orig: 0x0051BA50): nothing for an area without flags while the player is missing.
// GetSubZoneText / GetMinimapZoneText (orig: 0x005155D0, 0x00515600): "" before the first zone change.
int emptyString(lua_State* L) {
    lua_pushstring(L, "");
    return 1;
}
// GetGameTime() (orig: 0x00608230): the server's hour and minute, 0 and 0 until the login sets them.
// IsInInstance() (orig: 0x005156A0): nil and "none" outside a known map.
int isInInstance(lua_State* L) {
    lua_pushnil(L);
    lua_pushstring(L, "none");
    return 2;
}
// GetBattlefieldStatus(index) (orig: 0x0054BC30): the queue slots (1 and 2) start "none" with no map, no
// numbers and no "registered" flag; any other index answers nil instead of "none".
int getBattlefieldStatus(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: GetBattlefieldStatus(index)");
    if (index == 1 || index == 2) {
        lua_pushstring(L, "none");
    } else {
        lua_pushnil(L);
    }
    lua_pushnil(L);
    pushZeros(L, 4);
    lua_pushnil(L);
    return 7;
}
// GetWorldPVPQueueStatus(index) (orig: 0x0054C8A0): queue 1 is "none", no zone, 0, 0; others nothing.
int getWorldPVPQueueStatus(lua_State* L) {
    if (checkInt(L, 1, "Usage: GetWorldPVPQueueStatus(index)") != 1) {
        return 0;
    }
    lua_pushstring(L, "none");
    lua_pushnil(L);
    pushZeros(L, 2);
    return 4;
}
// GetTrackingTexture() (orig: 0x0057F4F0): without a tracking spell, the default icon.
int getTrackingTexture(lua_State* L) {
    lua_pushstring(L, R"(Interface\Minimap\Tracking\None)");
    return 1;
}
// IsActiveBattlefieldArena() (orig: 0x00549AD0): nil, nil outside an arena.
int nils2(lua_State* L) {
    pushNils(L, 2);
    return 2;
}
// GetRestState() (orig: 0x0051B8B0): nil three times without the player's rest state.
int nils3(lua_State* L) {
    pushNils(L, 3);
    return 3;
}
// GetMirrorTimerInfo(index) (orig: 0x0051CC10): the slot's type name (0x00513E00), value, max, scale,
// paused and label (MirrorTimer_GetLabel 0x005199A0, the global "<TYPE>_LABEL") for slots 1 to 3. The
// client clears the slots to type 3 ("UNKNOWN") when the player arrives (MirrorTimer_StopAll 0x00513EA0)
// and the UI does not see the timers yet, so every slot is that.
int getMirrorTimerInfo(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: GetMirrorTimerInfo(index)");
    if (index < 1 || index > 3) {
        return lua::raise(L, "Usage: GetMirrorTimerInfo(index)");
    }
    lua_pushstring(L, "UNKNOWN");
    pushZeros(L, 4);
    const std::string label = owner(L).globalText("UNKNOWN_LABEL");
    lua_pushstring(L, label.c_str());
    return 6;
}

// --- groups, LFG, friends, chat ------------------------------------------------------------------

// GetPartyMember(1-4) (orig: 0x0052C1D0): nil without a group.
int getPartyMember(lua_State* L) {
    const int index = lua_isnumber(L, 1) != 0 ? static_cast<int>(lua_tonumber(L, 1)) : 0;
    if (index < 1 || index > 4) {
        return lua::raise(L, "Usage: GetPartyMember(1-4)");
    }
    return returnNil(L);
}
// GetLFGInfoServer() (orig: 0x00552F30): not in a group, then the default LFG state at 0x00ACD9A0
// (all clear): false five times, "", 0, 0, 0, 0.
int getLFGInfoServer(lua_State* L) {
    for (int i = 0; i < 5; ++i) {
        lua_pushboolean(L, 0);
    }
    lua_pushstring(L, "");
    pushZeros(L, 4);
    return 10;
}
// GetLFGRoleUpdate() (orig: 0x00554610): whether a role check is in progress (state 2), and two counts.
int getLFGRoleUpdate(lua_State* L) {
    lua_pushboolean(L, 0);
    pushZeros(L, 2);
    return 3;
}
// GetLFGRoles() (orig: 0x00552E10): nil four times without the player.
int nils4(lua_State* L) {
    pushNils(L, 4);
    return 4;
}
// GetAvailableRoles() (orig: 0x005548F0): what the class can be (tank, healer, damage); no class: none.
int getAvailableRoles(lua_State* L) {
    for (int i = 0; i < 3; ++i) {
        lua_pushboolean(L, 0);
    }
    return 3;
}
// GetLFGQueuedList(table) (orig: 0x00557520): fills nothing while not queued and answers nil.
int getLFGQueuedList(lua_State* L) {
    if (lua_type(L, 1) != LUA_TTABLE) {
        return lua::raise(L, "Usage: GetLFGQueuedList(table)");
    }
    return returnNil(L);
}
// BNGetNumFriends() (orig: 0x00534590): 0, 0 without Battle.net.
// GetNumFriends() (orig: 0x006B4060): 0, 0 before the friend list arrives.
// GetChatTypeIndex(type) (orig: 0x004FEEE0): the type's index in the chat type table, 0 for an unknown one.
// The table (0x00B746E8) is filled at run time and not read yet.
int getChatTypeIndex(lua_State* L) {
    checkString(L, 1, "Usage: GetChatTypeIndex(type)");
    return returnZero(L);
}
// The ten chat windows (orig: the table at 0x00BCF0B0, 0x100 bytes each), filled from chat-cache.txt.
// GetChatWindowInfo(index) (orig: 0x004FBD90): name, font size, r, g, b, alpha, shown, locked, docked,
// uninteractable. Nothing has been loaded, so the window is as the client's zeroed table has it.
int getChatWindowInfo(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: GetChatWindowInfo(index)");
    if (index < 1 || index > 10) {
        return 0;
    }
    const auto& window = owner(L).environment.chatWindows[static_cast<std::size_t>(index - 1)];
    lua_pushstring(L, window.name.c_str());
    pushZeros(L, 5);
    pushNils(L, 4);
    return 10;
}
// SetChatWindowName(index, "name") (orig: 0x004FC330).
int setChatWindowName(lua_State* L) {
    const int index = checkInt(L, 1, R"(Usage: SetChatWindowName(index, "name"))");
    if (index < 1 || index > 10) {
        return 0;
    }
    const char* name = lua_isstring(L, 2) != 0 ? lua_tostring(L, 2) : "";
    owner(L).environment.chatWindows[static_cast<std::size_t>(index - 1)].name = std::string(name).substr(0, 127);
    return 0;
}
// GetChatWindowSavedDimensions(index) (orig: 0x004FC020): 0, 0 until saved.
int getChatWindowSavedDimensions(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: GetChatWindowSavedDimensions(index)");
    if (index < 1 || index > 10) {
        return 0;
    }
    pushZeros(L, 2);
    return 2;
}
// GetChatWindowSavedPosition(index) (orig: 0x004FBF60): nothing until saved.
int getChatWindowSavedPosition(lua_State* L) {
    checkInt(L, 1, "Usage: GetChatWindowSavedPosition(index)");
    return 0;
}
// GetModifiedClick("action") (orig: 0x0055FC20): the modifier bound to the action (Bindings.xml's
// <ModifiedClick>); none are loaded yet: nil.
int getModifiedClick(lua_State* L) {
    checkString(L, 1, "Usage: GetModifiedClick(\"action\")");
    return returnNil(L);
}
// GetBindingKey("COMMAND"[, mode]) (orig: 0x0055E9B0): every key bound to the command; none are loaded yet.
int getBindingKey(lua_State* L) {
    checkString(L, 1, R"(Usage: GetBindingKey("COMMAND"[, mode]))");
    return 0;
}

// --- the second round: what the load reaches once the first round answers --------------------------

// CalendarGetDate() (orig: 0x005B8160): weekday, month, day, year from the server's date (each stored from
// 0, the year from 2000); before the login sets it, 1, 1, 1, 2000.
int calendarGetDate(lua_State* L) {
    for (const double v : {1.0, 1.0, 1.0, 2000.0}) {
        lua_pushnumber(L, v);
    }
    return 4;
}
// CombatLog_Object_IsA(flags, mask) (orig: 0x0074D600): the flags masked; nil when no bit above 0xFFFF is
// left and one of the four groups (affiliation 0xF, reaction 0xF0, control 0x300, type 0xFC00) is empty,
// else 1. The numbers go through a 64-bit round and keep their low 32 bits, as the client's do.
int combatLogObjectIsA(lua_State* L) {
    const auto flags = static_cast<std::uint32_t>(std::llround(lua_tonumber(L, 1)));
    const auto mask = static_cast<std::uint32_t>(std::llround(lua_tonumber(L, 2)));
    const std::uint32_t m = flags & mask;
    const bool groupEmpty = (m & 0xFU) == 0 || (m & 0xF0U) == 0 || (m & 0x300U) == 0 || (m & 0xFC00U) == 0;
    pushFlag(L, (m & 0xFFFF0000U) != 0 || !groupEmpty);
    return 1;
}
// CreateWorldMapArrowFrame(parent) (orig: 0x00545E60 -> 0x00544750): makes the player's arrows on the world
// map once, two Model frames on `parent` named PlayerArrowFrame and PlayerArrowEffectFrame showing
// Interface\Minimap\MinimapArrow.mdx. Placing and turning them with the player is not done yet.
int createWorldMapArrowFrame(lua_State* L) {
    if (lua_type(L, 1) != LUA_TTABLE) {
        return lua::raise(L, "Usage: CreateWorldMapArrowFrame(parent)");
    }
    ScriptObject* object = FrameScript::toObject(L, 1);
    if (object == nullptr) {
        return lua::raise(L, "CreateWorldMapArrowFrame(): Couldn't find 'this' in parent object");
    }
    auto* parent = dynamic_cast<Frame*>(object);
    if (parent == nullptr) {
        return lua::raise(L, "CreateWorldMapArrowFrame(): Wrong object type, expected frame");
    }
    const FrameScript& script = owner(L);
    for (const char* name : {"PlayerArrowFrame", "PlayerArrowEffectFrame"}) {
        if (script.registry().findFrame(name) != nullptr || script.frameFactory == nullptr) {
            continue;
        }
        if (Frame* arrow = script.frameFactory->createFrameFromLua("Model", name, parent, "")) {
            arrow->model.file = "Interface\\Minimap\\MinimapArrow.mdx";
        }
    }
    return 0;
}
// UnitIsConnected("unit") (orig: 0x0060F790): nil without the unit.
int unitIsConnected(lua_State* L) {
    checkString(L, 1, "Usage: UnitIsConnected(\"unit\")");
    return returnNil(L);
}
// UnitPower("unit"[, type]) (orig: 0x0060ED40): 0 without the unit, or for a type outside 0 to 7.
int unitPower(lua_State* L) {
    checkString(L, 1, "Usage: UnitPower(\"unit\"[, type])");
    return returnZero(L);
}
// UnitCharacterPoints("unit") (orig: 0x00610FB0): talent and skill points, 0 and 0 without the player.
int unitCharacterPoints(lua_State* L) {
    checkString(L, 1, "Usage: UnitCharacterPoints(\"unit\")");
    pushZeros(L, 2);
    return 2;
}
// UnitStat("unit", index) (orig: 0x00610300): base, effective, positive and negative; 0 four times without
// the unit.
int unitStat(lua_State* L) {
    pushZeros(L, 4);
    return 4;
}
// GetChannelDisplayInfo(index) (orig: 0x004FF580): nothing past the channel list, which is empty.
int getChannelDisplayInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetChannelDisplayInfo(index)");
    return 0;
}
// GetLanguageByIndex(index) (orig: 0x00500810): nothing without the player.
int getLanguageByIndex(lua_State* L) {
    checkInt(L, 1, "Usage: GetLanguageByIndex(index)");
    return 0;
}
// GetMasterLootCandidate(index) (orig: 0x00588920): nil without a loot master.
int getMasterLootCandidate(lua_State* L) {
    checkInt(L, 1, "Usage: GetMasterLootCandidate(index)");
    return returnNil(L);
}
// GetPossessInfo(index) (orig: 0x005D5820): nothing while not possessing.
int getPossessInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetPossessInfo(index)");
    return 0;
}
// SetGuildRosterSelection(index) (orig: 0x005CAF40): nothing to select without a guild.
int setGuildRosterSelection(lua_State* L) {
    checkInt(L, 1, "Usage: SetGuildRosterSelection(index)");
    return 0;
}

// InitWorldMapPing(parent) (orig: InitWorldMapPing, the table at 0x00AC80B0): the map's ping model, like
// CreateWorldMapArrowFrame: checked, nothing made.
int initWorldMapPing(lua_State* L) {
    if (lua_type(L, 1) != LUA_TTABLE) {
        return lua::raise(L, "Usage: InitWorldMapPing(parent)");
    }
    const ScriptObject* parent = FrameScript::toObject(L, 1);
    if (parent == nullptr) {
        return lua::raise(L, "InitWorldMapPing(): Couldn't find 'this' in parent object");
    }
    if (!parent->isFrame()) {
        return lua::raise(L, "InitWorldMapPing(): Wrong object type, expected frame");
    }
    return 0;
}
// UnitIsDead / UnitIsPlayer / UnitInBattleground("unit"): nil without the unit.
int unitIsDead(lua_State* L) {
    checkString(L, 1, "Usage: UnitIsDead(\"unit\")");
    return returnNil(L);
}
// UnitThreatSituation("unit"[, "mob"]) (orig: UnitThreatSituation): nothing without the unit.
int unitThreatSituation(lua_State* L) {
    checkString(L, 1, R"(Usage: UnitThreatSituation("unit" [, "mob"]))");
    return 0;
}
// GetAttackPowerForStat(stat, value) (orig: GetAttackPowerForStat): 0 without the player.
int getAttackPowerForStat(lua_State* L) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: Script_GetAttackPowerForStat(stat, value)");
    }
    return returnZero(L);
}
// GetSendMailPrice() (orig: GetSendMailPrice, the table at 0x00ACE610): 30 copper an attachment, at least
// 30; nothing is attached.
int getSendMailPrice(lua_State* L) {
    lua_pushnumber(L, 30);
    return 1;
}

// UnitCanCooperate("unit", "otherUnit") (orig: 0x0060D530) and UnitIsGhost("unit") (orig: 0x0060F580): nil
// without the units.
int unitCanCooperate(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: UnitCanCooperate("unit", "otherUnit"))");
    }
    return returnNil(L);
}
int unitIsGhost(lua_State* L) {
    checkString(L, 1, "Usage: UnitIsGhost(\"unit\")");
    return returnNil(L);
}
// GetMapInfo() (orig: 0x00544CA0): the shown map's file name and its size in tiles; no map is shown until the
// player's zone is known (the map ids at 0x00ACCF04..0x00ACCF10 start at -1): nil, 0, 0.
int getMapInfo(lua_State* L) {
    lua_pushnil(L);
    pushZeros(L, 2);
    return 3;
}
// GetLootMethod() (orig: 0x0052CD90): the method's name (0x00ACC6C8 starts at 3, "group"), then the party
// and raid loot masters' indices, nil without a group.
int getLootMethod(lua_State* L) {
    lua_pushstring(L, "group");
    pushNils(L, 2);
    return 3;
}
// GetSkillLineInfo(index) (orig: 0x005CDE20): a line that does not exist: nil three times, 0 four times,
// nil three times, 0 twice, nil.
int getSkillLineInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetSkillLineInfo(index)");
    pushNils(L, 3);
    pushZeros(L, 4);
    pushNils(L, 3);
    pushZeros(L, 2);
    lua_pushnil(L);
    return 13;
}

// GetLootThreshold() (orig: 0x0052C2A0): the group's loot threshold, 0x00ACC6CC, which starts at 2 (uncommon).
int getLootThreshold(lua_State* L) {
    lua_pushnumber(L, 2);
    return 1;
}
// GetCurrentMapContinent() (orig: 0x00544D40): the shown continent plus one; none shown (-1): 0.
// UnitCanAttack, UnitIsVisible, UnitIsUnit (orig: 0x0060D730, 0x0060C350, 0x0060C3D0): nil without the units.
int unitIsUnit(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: UnitIsUnit("unit", "otherUnit"))");
    }
    return returnNil(L);
}
// CombatLogSetCurrentEntry(index[, ignoreFilter]) (orig: 0x0074FAE0): nil, there is no such entry.
int combatLogSetCurrentEntry(lua_State* L) {
    checkInt(L, 1, "Usage: CombatLogSetCurrentEntry(index [,ignoreFilter])");
    return returnNil(L);
}

// UnitDebuff (orig: 0x00614CF0): nothing without the unit, as UnitAura.
int unitDebuff(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: UnitDebuff("unit", [index] or ["name", "rank"][, "filter"]))");
    }
    return 0;
}
// GetComboPoints("unit"[, "target"]) (orig: 0x00611670): 0 without the units.
int getComboPoints(lua_State* L) {
    checkString(L, 1, R"(Usage: GetComboPoints("unit"[, "target"])");
    return returnZero(L);
}

// GetInstanceInfo() (orig: 0x0051A8C0): outside a known map nil, "none", 0, "", 0, 0, nil.
int getInstanceInfo(lua_State* L) {
    lua_pushnil(L);
    lua_pushstring(L, "none");
    lua_pushnumber(L, 0);
    lua_pushstring(L, "");
    pushZeros(L, 2);
    lua_pushnil(L);
    return 7;
}
// UnitIsPVPFreeForAll("unit") (orig: 0x0060CFB0): nil without the unit.
int unitIsPVPFreeForAll(lua_State* L) {
    checkString(L, 1, "Usage: UnitIsPVPFreeForAll(\"unit\")");
    return returnNil(L);
}
// UnitArmor("unit") (orig: 0x00610EC0): base, effective, armor, positive, negative; 0 without the unit.
int unitArmor(lua_State* L) {
    checkString(L, 1, "Usage: UnitArmor(\"unit\")");
    pushZeros(L, 5);
    return 5;
}

// GetDungeonDifficulty / GetRaidDifficulty (orig: 0x00515790, 0x00515810): outside a group the player's own
// setting (0x00BD0898, 0x00BD089C, from 0) plus one, twice; before the server sets it, 1 and 1.
int ones2(lua_State* L) {
    lua_pushnumber(L, 1);
    lua_pushnumber(L, 1);
    return 2;
}
// GetRaidRosterInfo(index) (orig: 0x00573690): a member that is not there: nil, 0, 1, 1, then nil ten times.
int getRaidRosterInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetRaidRosterInfo(index)");
    lua_pushnil(L);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 1);
    lua_pushnumber(L, 1);
    pushNils(L, 10);
    return 14;
}
// GetRaidTargetIndex(unit) (orig: 0x00572AB0): nil for a unit without a raid target (index 8 = none).
int getRaidTargetIndex(lua_State* L) {
    checkString(L, 1, "Usage: GetRaidTargetIndex(unit)");
    return returnNil(L);
}
// GetGuildInfo("unit") (orig: 0x005EAAF0): nothing without the unit's guild.
int getGuildInfo(lua_State* L) {
    checkString(L, 1, "Usage: GetGuildInfo(\"unit\")");
    return 0;
}
// GetSummonFriendCooldown() (orig: 0x00511D30): the spell's cooldown, start, duration and enable; 0, 0, 0
// before the spell book is known.
int zeros3(lua_State* L) {
    pushZeros(L, 3);
    return 3;
}
// UnitGroupRolesAssigned("unit") (orig: 0x0060C810): tank, healer, damage; false three times without the unit.
int falses3(lua_State* L) {
    for (int i = 0; i < 3; ++i) {
        lua_pushboolean(L, 0);
    }
    return 3;
}
// UnitIsSameServer("unit", "otherUnit") (orig: 0x00612670): 1 when the first unit does not resolve.
int unitIsSameServer(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: UnitIsSameServer("unit", "otherUnit"))");
    }
    lua_pushnumber(L, 1);
    return 1;
}
// UnitBuff (orig: 0x00614CA0): nothing without the unit, as UnitAura.
int unitBuff(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: UnitBuff("unit", [index] or ["name", "rank"][, "filter"]))");
    }
    return 0;
}
// CheckInteractDistance("unit", distIndex) (orig: 0x0051B240): nothing without the unit.
int checkInteractDistance(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, R"(Usage: CheckInteractDistance("unit", distIndex))");
    }
    return 0;
}

// GetNumTitles() (orig: 0x005165E0): CharTitles' highest id plus one (the table's max id, 0x00AD337C).
int getNumTitles(lua_State* L) {
    lua_pushnumber(L, owner(L).environment.maxTitleId + 1);
    return 1;
}
// GetCombatRating(index) (orig: 0x0060DDB0): ratings 1 to 25; 0 without the player.
int getCombatRating(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: GetCombatRating(ratingIndex)");
    if (index < 1 || index > 25) {
        return lua::raise(L, "ratingIndex is in the range 1 .. {}", 25);
    }
    return returnZero(L);
}
// UnitResistance("unit", index) (orig: 0x006101A0): base, total, bonus, malus; 0 four times without the unit.
int unitResistance(lua_State* L) {
    if (lua_isstring(L, 1) != 0 && lua_isnumber(L, 2) != 0 && lua_tonumber(L, 2) > 6) {
        return lua::raise(L, "Invalid resistance index in UnitResistance");
    }
    pushZeros(L, 4);
    return 4;
}
// UnitAttackSpeed("unit") (orig: 0x00610A00): 0 and nil without the unit.
int unitAttackSpeed(lua_State* L) {
    lua_pushnumber(L, 0);
    lua_pushnil(L);
    return 2;
}
// UnitClassification("unit") (orig: 0x0060D970): "normal" (the table at 0x00AD21BC) without the unit.
int unitClassification(lua_State* L) {
    lua_pushstring(L, "normal");
    return 1;
}
int zeros2(lua_State* L) {
    pushZeros(L, 2);
    return 2;
}
int zeros4(lua_State* L) {
    pushZeros(L, 4);
    return 4;
}
int zeros6(lua_State* L) {
    pushZeros(L, 6);
    return 6;
}
int zeros7(lua_State* L) {
    pushZeros(L, 7);
    return 7;
}
// GetBattlefieldPosition(index) / GetBattlefieldFlagPosition(index) (orig: 0x0054C2E0, 0x0054DCC0): 0, 0,
// nil for a position that is not there.
int zerosNil(lua_State* L) {
    pushZeros(L, 2);
    lua_pushnil(L);
    return 3;
}
// GetMapLandmarkInfo(index) (orig: 0x00545A30): nil, nil, 0, 0, 0, nil, nil without landmarks.
int getMapLandmarkInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetMapLandmarkInfo(index)");
    pushNils(L, 2);
    pushZeros(L, 3);
    pushNils(L, 2);
    return 7;
}
// GetMapOverlayInfo(index) (orig: 0x00545C80): nil and six zeros without overlays.
int getMapOverlayInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetMapOverlayInfo(index)");
    lua_pushnil(L);
    pushZeros(L, 6);
    return 7;
}
// UpdateMapHighlight(x, y) (orig: 0x00545110): nil, nil and six zeros over no map.
int updateMapHighlight(lua_State* L) {
    if (lua_isnumber(L, 1) == 0 || lua_isnumber(L, 2) == 0) {
        return lua::raise(L, "Usage: UpdateMapHighlight(x, y)");
    }
    pushNils(L, 2);
    pushZeros(L, 6);
    return 8;
}
// The quest log's objective and item lookups (orig: GetQuestLogLeaderBoard 0x005E5F60, GetQuestLogItemDrop
// 0x005E60D0, GetQuestPOILeaderBoard 0x005E6650): nil three times for an empty log.
int nils3Checked(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: GetQuestLogLeaderBoard(index)");
    }
    pushNils(L, 3);
    return 3;
}
// GetMacroIconInfo(index) (orig: 0x00564E90): "" past the icon list, which is not built yet.
int getMacroIconInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetMacroIconInfo(index)");
    return emptyString(L);
}

// The actions FrameXML calls only on a click (a menu entry, a button, function="VehicleExit" in its XML, so
// they must exist when it loads): they ask the server, the group or the vehicle for something openwow does
// not send yet. Each does nothing and logs once that it did. `orig` is the original's address.
struct NotWired {
    const char* name;
    std::uint32_t orig;
};
constexpr auto kNotWired = std::to_array<NotWired>({
    {.name = "AcceptTrade", .orig = 0x005866E0},
    {.name = "AddMute", .orig = 0x006B6C30},
    {.name = "AddOrDelIgnore", .orig = 0x006B6BA0},
    {.name = "AddQuestWatch", .orig = 0x005E67C0},
    {.name = "AutoEquipCursorItem", .orig = 0x0051A680},
    {.name = "BNSetToonBlocked", .orig = 0x00536B60},
    {.name = "CancelSkillUps", .orig = 0x005CD820},
    {.name = "ChannelBan", .orig = 0x004FEA10},
    {.name = "ChannelKick", .orig = 0x004FE9F0},
    {.name = "ChannelModerator", .orig = 0x004FE950},
    {.name = "ChannelSilenceVoice", .orig = 0x00501140},
    {.name = "ChannelUnSilenceVoice", .orig = 0x005012F0},
    {.name = "ChannelUnmoderator", .orig = 0x004FE970},
    {.name = "ClearFocus", .orig = 0x005225E0},
    {.name = "ClearPartyAssignment", .orig = 0x0052E400},
    {.name = "ClickLandmark", .orig = 0x00546EF0},
    {.name = "ConvertToRaid", .orig = 0x00574A00},
    {.name = "DelMute", .orig = 0x006B7DA0},
    {.name = "DemoteAssistant", .orig = 0x00573FD0},
    {.name = "EquipmentManagerClearIgnoredSlotsForSave", .orig = 0x005AD820},
    {.name = "EquipmentManagerIgnoreSlotForSave", .orig = 0x005AD770},
    {.name = "EquipmentManagerUnignoreSlotForSave", .orig = 0x005AD830},
    {.name = "ExpandQuestHeader", .orig = 0x005E5150},
    {.name = "FocusUnit", .orig = 0x00522480},
    {.name = "FollowUnit", .orig = 0x005224C0},
    {.name = "GrantLevel", .orig = 0x00523160},
    {.name = "GuildRoster", .orig = 0x005CB810},
    {.name = "InitiateTrade", .orig = 0x00522600},
    {.name = "InviteUnit", .orig = 0x0051A6E0},
    {.name = "LeaveBattlefield", .orig = 0x0054C250},
    {.name = "LeaveParty", .orig = 0x0052D990},
    {.name = "OfferPetition", .orig = 0x005CF220},
    {.name = "PetDismiss", .orig = 0x005D5660},
    {.name = "PickupInventoryItem", .orig = 0x005EA5F0},
    {.name = "PositionWorldMapArrowFrame", .orig = 0x005430A0},
    {.name = "ProcessMapClick", .orig = 0x00546E80},
    {.name = "PromoteToAssistant", .orig = 0x00573EF0},
    {.name = "PromoteToLeader", .orig = 0x00573E10},
    {.name = "QueryGuildEventLog", .orig = 0x005CC470},
    {.name = "QuestLogPushQuest", .orig = 0x005E4ED0},
    {.name = "QuestPOIUpdateIcons", .orig = 0x005E5740},
    {.name = "RefreshLFGList", .orig = 0x0055D280},
    {.name = "RemoveFriend", .orig = 0x006B7BD0},
    {.name = "RemoveQuestWatch", .orig = 0x005DF700},
    {.name = "RemoveTrackedAchievement", .orig = 0x005B48D0},
    {.name = "ReportPlayerIsPVPAFK", .orig = 0x00612D50},
    {.name = "RequestBattlefieldPositions", .orig = 0x0054DCB0},
    {.name = "RequestBattlefieldScoreData", .orig = 0x0054DCA0},
    {.name = "ResetCursor", .orig = 0x00510920},
    {.name = "RunBinding", .orig = 0x0055FAD0},
    {.name = "SaveEquipmentSet", .orig = 0x005AF9C0},
    {.name = "SetChannelOwner", .orig = 0x004FE810},
    {.name = "SetCurrentTitle", .orig = 0x00522E30},
    {.name = "SetDungeonDifficulty", .orig = 0x00526050},
    {.name = "SetDungeonMapLevel", .orig = 0x00547B80},
    {.name = "SetLootMethod", .orig = 0x0052DC20},
    {.name = "SetLootThreshold", .orig = 0x0052DE60},
    {.name = "SetMapZoom", .orig = 0x005469E0},
    {.name = "SetOptOutOfLoot", .orig = 0x0052CF00},
    {.name = "SetPVP", .orig = 0x005168B0},
    {.name = "SetPartyAssignment", .orig = 0x0052E1B0},
    {.name = "SetRaidDifficulty", .orig = 0x005261A0},
    {.name = "SetRaidTarget", .orig = 0x00574AB0},
    {.name = "SetupFullscreenScale", .orig = 0x0054ED80},
    {.name = "ShiftQuestWatches", .orig = 0x005DFBA0},
    {.name = "ShowWorldMapArrowFrame", .orig = 0x005434E0},
    {.name = "SignPetition", .orig = 0x005CF140},
    {.name = "SocketInventoryItem", .orig = 0x005EA6A0},
    {.name = "StartDuel", .orig = 0x005CF950},
    {.name = "SummonFriend", .orig = 0x00523260},
    {.name = "TargetUnit", .orig = 0x00525A30},
    {.name = "TurnInGuildCharter", .orig = 0x0059A1C0},
    {.name = "UninviteUnit", .orig = 0x0051A7A0},
    {.name = "UpdateWorldMapArrowFrames", .orig = 0x00545FE0},
    {.name = "UseInventoryItem", .orig = 0x005EA630},
    {.name = "UseQuestLogSpecialItem", .orig = 0x005E5640},
    {.name = "VehicleAimDownStart", .orig = 0x005FC920},
    {.name = "VehicleAimDownStop", .orig = 0x005FC5C0},
    {.name = "VehicleAimUpStart", .orig = 0x005FC8E0},
    {.name = "VehicleAimUpStop", .orig = 0x005FC570},
    {.name = "VehicleExit", .orig = 0x005FB660},
    {.name = "ZoomOut", .orig = 0x00546A90},
});
template <std::size_t I> int notWired(lua_State* /*L*/) {
    static bool logged = false;
    if (!logged) {
        logged = true;
        log::warn("ui: {} (orig 0x{:08X}) is not wired to the client yet", kNotWired[I].name, kNotWired[I].orig);
    }
    return 0;
}
template <std::size_t... I>
void registerNotWired(lua_State* L, FrameScript& script, std::index_sequence<I...> /*unused*/) {
    static const std::array<luaL_Reg, sizeof...(I)> functions{
        {{.name = kNotWired[I].name, .func = notWired<I>}...},
    };
    lua::setFunctions(L, LUA_GLOBALSINDEX, script, functions);
}

// --- the tables ----------------------------------------------------------------------------------

constexpr auto kGameGlobals = std::to_array<luaL_Reg>({
    // the client
    {.name = "GetCVar", .func = getCVar},
    {.name = "GetCVarBool", .func = getCVarBool},
    {.name = "GetCVarDefault", .func = getCVarDefault},
    {.name = "GetCVarMin", .func = getCVarMin},
    {.name = "GetCVarMax", .func = getCVarMax},
    {.name = "SetCVar", .func = setCVar},
    {.name = "RegisterForSave", .func = registerForSave},
    {.name = "GetTime", .func = getTime},
    {.name = "GetExistingLocales", .func = getExistingLocales},
    {.name = "GetExpansionLevel", .func = getExpansionLevel},
    {.name = "GetAccountExpansionLevel", .func = getExpansionLevel},
    {.name = "GetScreenWidth", .func = getScreenWidth},
    {.name = "GetScreenHeight", .func = getScreenHeight},
    {.name = "IsMacClient", .func = returnNil},   // orig: 0x00510B90, the Windows build's nil
    {.name = "IsLinuxClient", .func = returnNil}, // the same function
    {.name = "PlaySound", .func = playSound},
    {.name = "TriggerTutorial", .func = triggerTutorial},
    // No key is held: the keyboard state is not wired to the UI yet (orig: 0x00514580, 0x005146D0, 0x00514820).
    {.name = "IsShiftKeyDown", .func = returnNil},
    {.name = "IsControlKeyDown", .func = returnNil},
    {.name = "IsAltKeyDown", .func = returnNil},
    {.name = "GetModifiedClick", .func = getModifiedClick},
    {.name = "GetBindingKey", .func = getBindingKey},
    {.name = "LoadAddOn", .func = loadAddOn},
    {.name = "IsAddOnLoaded", .func = isAddOnLoaded},
    {.name = "FillLocalizedClassList", .func = fillLocalizedClassList},
    {.name = "RegisterStaticConstants", .func = registerStaticConstants},
    {.name = "GetItemQualityColor", .func = getItemQualityColor},
    {.name = "GetInventorySlotInfo", .func = getInventorySlotInfo},
    // units
    {.name = "UnitName", .func = unitName},
    {.name = "UnitClass", .func = unitClass},
    {.name = "UnitRace", .func = unitRace},
    {.name = "UnitFactionGroup", .func = unitFactionGroup},
    {.name = "UnitLevel", .func = unitLevel},
    {.name = "UnitXP", .func = unitXP},
    {.name = "UnitXPMax", .func = unitXPMax},
    {.name = "UnitHealthMax", .func = unitHealthMax},
    {.name = "UnitPowerMax", .func = unitPowerMax},
    {.name = "UnitPVPRank", .func = unitPVPRank},
    {.name = "UnitPowerType", .func = unitPowerType},
    {.name = "UnitAura", .func = unitAura},
    {.name = "UnitCastingInfo", .func = unitCastingInfo},
    {.name = "UnitChannelInfo", .func = unitChannelInfo},
    {.name = "UnitExists", .func = returnNil},            // orig: 0x0060C2A0
    {.name = "UnitIsPossessed", .func = returnNil},       // orig: 0x0060D860
    {.name = "UnitHasVehicleUI", .func = returnFalse},    // orig: 0x00613740
    {.name = "IsPossessBarVisible", .func = returnFalse}, // orig: 0x005A8820
    {.name = "SetPortraitTexture", .func = setPortraitTexture},
    {.name = "GetMoney", .func = returnZero},       // orig: 0x0060FBA0
    {.name = "GetCursorMoney", .func = returnZero}, // orig: 0x00515A50
    {.name = "DropCursorMoney", .func = accept},    // orig: 0x00522950, no coins on the cursor
    {.name = "GetXPExhaustion", .func = returnNil}, // orig: 0x0051B960
    {.name = "GetRestState", .func = nils3},
    {.name = "GetDefaultLanguage", .func = accept},  // orig: 0x00500910, nothing without the player
    {.name = "GetNumLanguages", .func = returnZero}, // orig: 0x00500760
    {.name = "IsInGuild", .func = returnNil},        // orig: 0x0060DB20
    {.name = "OffhandHasWeapon", .func = returnNil}, // orig: 0x005EAC10
    // action bars, pets, totems
    {.name = "GetActionBarPage", .func = getActionBarPage},
    {.name = "GetBonusBarOffset", .func = returnZero}, // orig: 0x005A7F20
    {.name = "GetActionBarToggles", .func = getActionBarToggles},
    {.name = "SetActionBarToggles", .func = accept}, // orig: 0x005A8290, sent with the account data
    {.name = "HasAction", .func = hasAction},
    {.name = "GetActionTexture", .func = getActionTexture},
    {.name = "GetActionText", .func = getActionText},
    {.name = "IsEquippedAction", .func = isEquippedAction},
    {.name = "IsConsumableAction", .func = isConsumableAction},
    {.name = "IsStackableAction", .func = isStackableAction},
    {.name = "GetPetActionInfo", .func = getPetActionInfo},
    {.name = "IsPetAttackAction", .func = isPetAttackAction},
    {.name = "GetPetActionCooldown", .func = getPetActionCooldown},
    {.name = "GetMultiCastBarOffset", .func = getMultiCastBarOffset},
    {.name = "GetNumShapeshiftForms", .func = returnZero}, // orig: 0x0053C0B0
    {.name = "GetTotemInfo", .func = getTotemInfo},
    {.name = "GetRuneType", .func = getRuneType},
    // spells, skills, inventory, quests
    {.name = "GetSpellTabInfo", .func = getSpellTabInfo},
    {.name = "HasPetSpells", .func = hasPetSpells},
    {.name = "GetCompanionInfo", .func = getCompanionInfo},
    {.name = "SetSelectedSkill", .func = setSelectedSkill},
    {.name = "GetNumSkillLines", .func = returnZero},       // orig: 0x005CD1B0
    {.name = "GetAdjustedSkillPoints", .func = returnZero}, // orig: 0x005CE540
    {.name = "SelectQuestLogEntry", .func = selectQuestLogEntry},
    {.name = "SetAbandonQuest", .func = accept},          // orig: 0x005DF0D0
    {.name = "GetQuestLogSelection", .func = returnZero}, // orig: 0x005DF0A0, none selected (-1) plus one
    {.name = "GetAbandonQuestName", .func = returnNil},   // orig: 0x005DF0E0
    {.name = "GetQuestLogPushable", .func = accept},      // orig: 0x005DF520, nothing without a selection
    {.name = "GetContainerNumFreeSlots", .func = getContainerNumFreeSlots},
    {.name = "GetInventoryAlertStatus", .func = getInventoryAlertStatus},
    {.name = "GetNumBankSlots", .func = getNumBankSlots},
    {.name = "GetTabardCreationCost", .func = returnZero}, // orig: 0x00598DD0, before the server says
    // money and honour
    {.name = "GetHonorCurrency", .func = getHonorCurrency},
    {.name = "GetArenaCurrency", .func = getArenaCurrency},
    {.name = "GetPVPSessionStats", .func = twoZeros},
    {.name = "GetPVPYesterdayStats", .func = twoZeros},
    {.name = "GetPVPLifetimeStats", .func = twoZeros},
    {.name = "GetPVPRankInfo", .func = getPVPRankInfo},
    {.name = "GetArenaTeam", .func = getArenaTeam},
    {.name = "GetCurrentArenaSeason", .func = returnZero}, // orig: 0x005A2A40
    // the world
    {.name = "GetZonePVPInfo", .func = accept},
    {.name = "GetSubZoneText", .func = emptyString},
    {.name = "GetMinimapZoneText", .func = emptyString},
    {.name = "GetGameTime", .func = twoZeros},
    {.name = "IsInInstance", .func = isInInstance},
    {.name = "SetMapToCurrentZone", .func = accept},              // orig: 0x00547C10
    {.name = "CanHearthAndResurrectFromArea", .func = returnNil}, // orig: 0x0054C810
    {.name = "GetNumTrackingTypes", .func = returnZero},          // orig: 0x0057F170
    {.name = "GetTrackingTexture", .func = getTrackingTexture},
    {.name = "GetNumWorldStateUI", .func = returnZero}, // orig: 0x00548720
    {.name = "GetMirrorTimerInfo", .func = getMirrorTimerInfo},
    {.name = "GetBattlefieldStatus", .func = getBattlefieldStatus},
    {.name = "GetWorldPVPQueueStatus", .func = getWorldPVPQueueStatus},
    {.name = "IsActiveBattlefieldArena", .func = nils2},
    {.name = "GetNumBattlegroundTypes", .func = returnZero}, // orig: 0x0054C870
    // groups, LFG, friends, chat
    {.name = "GetNumPartyMembers", .func = returnZero}, // orig: 0x0052C110
    {.name = "GetNumRaidMembers", .func = returnZero},  // orig: 0x00572B40
    {.name = "GetPartyMember", .func = getPartyMember},
    {.name = "IsPartyLeader", .func = returnNil}, // orig: 0x0052CCD0
    {.name = "IsPartyLFG", .func = returnNil},    // orig: 0x0052C310
    {.name = "RequestRaidInfo", .func = accept},  // orig: 0x00500BE0, asks the server
    {.name = "GetLFGInfoServer", .func = getLFGInfoServer},
    {.name = "IsListedInLFR", .func = returnFalse}, // orig: 0x005586D0
    {.name = "GetLFGProposal", .func = accept},     // orig: 0x00554170, nothing without a proposal
    {.name = "GetLFGRoleUpdate", .func = getLFGRoleUpdate},
    {.name = "GetLFGRoles", .func = nils4},
    {.name = "GetAvailableRoles", .func = getAvailableRoles},
    {.name = "GetLFGQueuedList", .func = getLFGQueuedList},
    {.name = "GetLFGDeserterExpiration", .func = accept},         // orig: 0x005580E0, nothing without the debuff
    {.name = "GetLFGRandomCooldownExpiration", .func = accept},   // orig: 0x00558060
    {.name = "CalendarGetNumPendingInvites", .func = returnZero}, // orig: 0x005BF830
    {.name = "GetNumFriends", .func = twoZeros},
    {.name = "BNGetNumFriends", .func = twoZeros},
    {.name = "BNFeaturesEnabled", .func = returnFalse},             // orig: 0x00537070
    {.name = "BNFeaturesEnabledAndConnected", .func = returnFalse}, // orig: 0x00537010
    {.name = "BNGetMaxPlayersInConversation", .func = accept},      // orig: 0x00537A00, nothing offline
    {.name = "SetWhoToUI", .func = accept},                         // orig: 0x006B3430
    {.name = "GetGuildRosterShowOffline", .func = returnNil},       // orig: 0x005CA1E0, its CVar starts 0
    {.name = "GetChatTypeIndex", .func = getChatTypeIndex},
    {.name = "GetChatWindowInfo", .func = getChatWindowInfo},
    {.name = "SetChatWindowName", .func = setChatWindowName},
    {.name = "GetChatWindowSavedDimensions", .func = getChatWindowSavedDimensions},
    {.name = "GetChatWindowSavedPosition", .func = getChatWindowSavedPosition},
    {.name = "GetSelectedDisplayChannel", .func = returnNil},  // orig: 0x004FFA10
    {.name = "GetNumDisplayChannels", .func = returnZero},     // orig: 0x00504E10
    {.name = "GetActiveVoiceChannel", .func = returnNil},      // orig: 0x004FBD40
    {.name = "GetNumVoiceSessions", .func = returnZero},       // orig: 0x007DB030
    {.name = "IsVoiceChatEnabled", .func = returnNil},         // orig: 0x004FCBF0, voice is off
    {.name = "IsVoiceChatAllowedByServer", .func = returnNil}, // orig: 0x004FCCB0
    // the second round
    {.name = "CalendarGetDate", .func = calendarGetDate},
    {.name = "CanPartyLFGBackfill", .func = returnFalse}, // orig: 0x00553170, not in an LFG party
    {.name = "CombatLog_Object_IsA", .func = combatLogObjectIsA},
    {.name = "CombatLogResetFilter", .func = accept},    // orig: 0x0074FA60, no combat log entries yet
    {.name = "CombatTextSetActiveUnit", .func = accept}, // orig: 0x0074D580
    {.name = "CreateWorldMapArrowFrame", .func = createWorldMapArrowFrame},
    {.name = "GetChannelDisplayInfo", .func = getChannelDisplayInfo},
    {.name = "GetGMTicket", .func = accept}, // orig: 0x005AD070, asks the server; the answer is an event
    {.name = "GetLanguageByIndex", .func = getLanguageByIndex},
    {.name = "GetMasterLootCandidate", .func = getMasterLootCandidate},
    {.name = "GetNumArenaOpponents", .func = returnZero}, // orig: 0x0054A2C0
    {.name = "GetNumSpellTabs", .func = returnZero},      // orig: 0x0053B5C0
    {.name = "GetPlayerTradeMoney", .func = returnZero},  // orig: 0x00586780, no trade open
    {.name = "GetPossessInfo", .func = getPossessInfo},
    {.name = "GetPreviousArenaSeason", .func = returnZero},  // orig: 0x005A2A70, before the server says
    {.name = "GetPVPRankProgress", .func = returnZero},      // orig: 0x00608560, a stub that answers 0
    {.name = "GetVoiceCurrentSessionID", .func = returnNil}, // orig: 0x007DB1F0, no session
    {.name = "GetVoiceSessionInfo", .func = returnNil},      // orig: 0x007DB0B0
    {.name = "IsRaidOfficer", .func = returnNil},            // orig: 0x00573B00
    {.name = "PetHasActionBar", .func = returnNil},          // orig: 0x005D3720
    {.name = "SetGuildRosterSelection", .func = setGuildRosterSelection},
    {.name = "UnitCharacterPoints", .func = unitCharacterPoints},
    {.name = "UnitIsConnected", .func = unitIsConnected},
    {.name = "UnitPower", .func = unitPower},
    {.name = "UnitStat", .func = unitStat},
    // the third round
    {.name = "CombatLogAddFilter", .func = accept}, // no combat log entries to filter yet
    {.name = "GetAttackPowerForStat", .func = getAttackPowerForStat},
    {.name = "GetGuildRosterMOTD", .func = emptyString}, // no guild
    {.name = "GetMouseFocus", .func = returnNil},        // the input router's hover is not handed to Lua yet
    {.name = "GetNumVoiceSessionMembersBySessionID", .func = accept}, // nothing for a session that is not there
    {.name = "GetSelectedSkill", .func = returnZero},                 // none selected (-1) plus one
    {.name = "GetSendMailPrice", .func = getSendMailPrice},
    {.name = "GetTargetTradeMoney", .func = returnZero},
    {.name = "InitWorldMapPing", .func = initWorldMapPing},
    {.name = "UnitInBattleground", .func = returnNil},
    {.name = "UnitIsDead", .func = unitIsDead},
    {.name = "UnitIsPlayer", .func = returnNil},
    {.name = "UnitThreatSituation", .func = unitThreatSituation},
    // the fourth round
    {.name = "IsThreatWarningEnabled", .func = returnNil}, // orig: 0x00517D30, its flag 0x00BD08C0 starts clear
    {.name = "UnitCanCooperate", .func = unitCanCooperate},
    {.name = "UnitIsGhost", .func = unitIsGhost},
    {.name = "GetMapInfo", .func = getMapInfo},
    {.name = "GetLootMethod", .func = getLootMethod},
    {.name = "GetSkillLineInfo", .func = getSkillLineInfo},
    {.name = "GetCritChanceFromAgility", .func = returnZero}, // orig: 0x0060E130, 0 without the player
    {.name = "CombatLogGetNumEntries", .func = returnZero},   // orig: 0x0074FA70, no entries yet
    {.name = "GetLootThreshold", .func = getLootThreshold},
    {.name = "GetCurrentMapContinent", .func = returnZero},
    {.name = "UnitCanAttack", .func = returnNil},
    {.name = "UnitIsVisible", .func = returnNil},
    {.name = "UnitIsUnit", .func = unitIsUnit},
    {.name = "GetUnitMaxHealthModifier", .func = returnZero}, // orig: 0x00612870, 0 without the unit
    {.name = "CombatLogSetCurrentEntry", .func = combatLogSetCurrentEntry},
    {.name = "GetOptOutOfLoot", .func = returnNil},      // orig: 0x0052C2D0, its flag starts clear
    {.name = "IsReferAFriendLinked", .func = returnNil}, // orig: 0x0051D1B0, nil without the unit
    {.name = "UnitDebuff", .func = unitDebuff},
    {.name = "GetCurrentMapDungeonLevel", .func = returnZero},        // orig: 0x00544FC0, no map shown
    {.name = "GetUnitHealthRegenRateFromSpirit", .func = returnZero}, // orig: 0x00612980, 0 without the unit
    {.name = "GetComboPoints", .func = getComboPoints},
    {.name = "CombatLogGetCurrentEntry", .func = accept}, // orig: 0x0074F2B0, nothing without entries
    {.name = "GetInstanceInfo", .func = getInstanceInfo},
    {.name = "UnitIsPVPFreeForAll", .func = unitIsPVPFreeForAll},
    {.name = "DungeonUsesTerrainMap", .func = returnNil}, // orig: 0x00544C40, no map shown
    {.name = "IsResting", .func = returnNil},             // orig: 0x0060DD40, nil without the player
    {.name = "UnitArmor", .func = unitArmor},
    // the eighth round: UnitPopup, PartyMemberFrame, PlayerFrame. nil without the unit, the group or the system:
    {.name = "CanComplainChat", .func = returnNil},           // orig: 0x00500C80
    {.name = "CanExitVehicle", .func = returnNil},            // orig: 0x005FB9C0
    {.name = "CanGrantLevel", .func = returnNil},             // orig: 0x0051D230
    {.name = "CanSummonFriend", .func = returnNil},           // orig: 0x0051D2B0
    {.name = "CursorHasItem", .func = returnNil},             // orig: 0x00515100, nothing on the cursor
    {.name = "GetMuteStatus", .func = returnNil},             // orig: 0x004FCDF0
    {.name = "GetVoiceStatus", .func = returnNil},            // orig: 0x007DB8D0
    {.name = "GetReadyCheckStatus", .func = returnNil},       // orig: 0x00574180, no ready check
    {.name = "HasFullControl", .func = returnNil},            // orig: 0x00611600
    {.name = "InCombatLockdown", .func = returnNil},          // orig: 0x00511CC0
    {.name = "IsArenaTeamCaptain", .func = returnNil},        // orig: 0x0060DC70
    {.name = "IsDisplayChannelModerator", .func = returnNil}, // orig: 0x004FFAE0
    {.name = "IsDisplayChannelOwner", .func = returnNil},     // orig: 0x004FFA70
    {.name = "IsGuildLeader", .func = returnNil},             // orig: 0x0060DB80
    {.name = "IsMuted", .func = returnNil},                   // orig: 0x006B6CF0
    {.name = "IsPVPTimerRunning", .func = returnNil},         // orig: 0x0051BD60
    {.name = "IsSilenced", .func = returnNil},                // orig: 0x004FFB50
    {.name = "NoPlayTime", .func = returnNil},                // orig: 0x0051CBA0
    {.name = "PartialPlayTime", .func = returnNil},           // orig: 0x0051CB30
    {.name = "PetCanBeAbandoned", .func = returnNil},         // orig: 0x005D3780
    {.name = "PetCanBeDismissed", .func = returnNil},         // orig: 0x005D3820
    {.name = "PetCanBeRenamed", .func = returnNil},           // orig: 0x005D38C0
    {.name = "UnitInRaid", .func = returnNil},                // orig: 0x0060CA20
    {.name = "UnitIsDeadOrGhost", .func = returnNil},         // orig: 0x0060F680
    {.name = "UnitIsInMyGuild", .func = returnNil},           // orig: 0x0060C550
    {.name = "UnitIsPartyLeader", .func = returnNil},         // orig: 0x0060C770
    {.name = "UnitIsPVP", .func = returnNil},                 // orig: 0x0060CE20
    {.name = "UnitIsRaidOfficer", .func = returnNil},         // orig: 0x0060C8A0
    {.name = "UnitIsSilenced", .func = returnNil},            // orig: 0x004FCCF0
    {.name = "UnitIsTalking", .func = returnNil},             // orig: 0x007DF0B0
    {.name = "UnitPlayerOrPetInParty", .func = returnNil},    // orig: 0x0060C9A0
    {.name = "UnitPlayerOrPetInRaid", .func = returnNil},     // orig: 0x0060CB20
    {.name = "HasLFGRestrictions", .func = returnFalse},      // orig: 0x0052C350, its flag starts clear
    {.name = "PlayerIsPVPInactive", .func = returnFalse},     // orig: 0x00612E20, false without the unit
    {.name = "GetBillingTimeRested", .func = returnZero},     // orig: 0x00511C40, before the login says
    {.name = "GetPVPDesired", .func = returnZero},            // orig: 0x0051BCA0, 0 without the player
    {.name = "GetPVPTimer", .func = returnZero},              // orig: 0x0051BD00
    {.name = "GetPartyLeaderIndex", .func = returnZero},      // orig: 0x0052C270, 0x00ACC6C4 (-1) plus one
    {.name = "UnitVehicleSkin", .func = emptyString},         // orig: 0x006137D0
    {.name = "GetDungeonDifficulty", .func = ones2},
    {.name = "GetRaidDifficulty", .func = ones2},
    {.name = "GetRaidRosterInfo", .func = getRaidRosterInfo},
    {.name = "GetRaidTargetIndex", .func = getRaidTargetIndex},
    {.name = "GetGuildInfo", .func = getGuildInfo},
    {.name = "GetSummonFriendCooldown", .func = zeros3},
    {.name = "UnitGroupRolesAssigned", .func = falses3},
    {.name = "UnitIsSameServer", .func = unitIsSameServer},
    {.name = "UnitBuff", .func = unitBuff},
    {.name = "CheckInteractDistance", .func = checkInteractDistance},
    {.name = "BNGetFriendInfoByID", .func = accept}, // orig: 0x00539CC0, nothing without Battle.net
    {.name = "GetPartyAssignment", .func = accept},  // orig: 0x0052CF60, nothing without a group
    // the ninth round: WorldMapFrame, PaperDollFrame, TargetFrame. nil, 0 or nothing without the unit, the map,
    // the quest log or the equipment sets (each original read: the no-object path). The world map's continent
    // and zone lists (GetMapContinents, GetMapZones) are built when the world loads; not here yet: nothing.
    {.name = "UnitIsEnemy", .func = returnNil},
    {.name = "UnitIsFriend", .func = returnNil},
    {.name = "UnitIsTapped", .func = returnNil},
    {.name = "UnitIsTappedByAllThreatList", .func = returnNil},
    {.name = "UnitIsTappedByPlayer", .func = returnNil},
    {.name = "UnitPlayerControlled", .func = returnNil},
    {.name = "UnitInParty", .func = returnNil},
    {.name = "UnitIsCorpse", .func = returnNil},
    {.name = "UnitAffectingCombat", .func = returnNil},
    {.name = "UnitHasRelicSlot", .func = returnNil},
    {.name = "HasWandEquipped", .func = returnNil},
    {.name = "InRepairMode", .func = returnNil},
    {.name = "IsInventoryItemLocked", .func = returnNil},
    {.name = "IsModifiedClick", .func = returnNil},
    {.name = "IsQuestWatched", .func = returnNil},
    {.name = "GetInventoryItemBroken", .func = returnNil},
    {.name = "GetInventoryItemTexture", .func = returnNil},
    {.name = "CursorCanGoInSlot", .func = returnNil},
    {.name = "GetArmorPenetration", .func = returnZero},
    {.name = "GetBlockChance", .func = returnZero},
    {.name = "GetCritChance", .func = returnZero},
    {.name = "GetDodgeChance", .func = returnZero},
    {.name = "GetParryChance", .func = returnZero},
    {.name = "GetRangedCritChance", .func = returnZero},
    {.name = "GetSpellBonusHealing", .func = returnZero},
    {.name = "GetShieldBlock", .func = returnZero},
    {.name = "GetSpellPenetration", .func = returnZero},
    {.name = "GetCurrentTitle", .func = returnZero},
    {.name = "GetSpellCritChanceFromIntellect", .func = returnZero},
    {.name = "GetUnitManaRegenRateFromSpirit", .func = returnZero},
    {.name = "UnitHealth", .func = returnZero},
    {.name = "GetQuestLogRequiredMoney", .func = returnZero},
    {.name = "QuestMapUpdateAllQuests", .func = returnZero},
    {.name = "GetCurrentMapAreaID", .func = returnZero},
    {.name = "GetCurrentMapZone", .func = returnZero},
    {.name = "GetNumBattlefieldFlagPositions", .func = returnZero},
    {.name = "GetNumBattlefieldPositions", .func = returnZero},
    {.name = "GetNumBattlefieldVehicles", .func = returnZero},
    {.name = "GetNumDungeonMapLevels", .func = returnZero},
    {.name = "GetNumEquipmentSets", .func = returnZero},
    {.name = "GetNumMapDebugObjects", .func = returnZero},
    {.name = "GetNumMapLandmarks", .func = returnZero},
    {.name = "GetNumMapOverlays", .func = returnZero},
    {.name = "GetNumQuestItemDrops", .func = returnZero},
    {.name = "GetNumQuestLeaderBoards", .func = returnZero},
    {.name = "GetNumQuestWatches", .func = returnZero},
    {.name = "GetCombatRatingBonus", .func = returnZero},
    {.name = "GetBattlefieldVehicleInfo", .func = accept},
    {.name = "GetCursorInfo", .func = accept},
    {.name = "GetEquipmentSetInfo", .func = accept},
    {.name = "GetEquipmentSetInfoByName", .func = accept},
    {.name = "GetEquipmentSetItemIDs", .func = accept},
    {.name = "GetInventoryItemsForSlot", .func = accept},
    {.name = "GetMaxCombatRatingBonus", .func = accept},
    {.name = "GetWintergraspWaitTime", .func = accept},
    {.name = "QuestPOIGetIconInfo", .func = accept},
    {.name = "QuestPOIGetQuestIDByVisibleIndex", .func = accept},
    {.name = "IsTitleKnown", .func = accept},
    {.name = "SetMapByID", .func = accept},
    {.name = "GetInventoryItemCooldown", .func = accept},
    {.name = "GetInventoryItemCount", .func = accept},
    {.name = "GetInventoryItemLink", .func = accept},
    {.name = "GetQuestLogCompletionText", .func = accept},
    {.name = "HasDebugZoneMap", .func = accept},
    {.name = "GetMapContinents", .func = accept},
    {.name = "GetMapZones", .func = accept},
    {.name = "GetNumTitles", .func = getNumTitles},
    {.name = "GetCombatRating", .func = getCombatRating},
    {.name = "UnitResistance", .func = unitResistance},
    {.name = "UnitAttackSpeed", .func = unitAttackSpeed},
    {.name = "UnitClassification", .func = unitClassification},
    {.name = "GetExpertise", .func = zeros2},
    {.name = "GetExpertisePercent", .func = zeros2},
    {.name = "GetManaRegen", .func = zeros2},
    {.name = "UnitDefense", .func = zeros2},
    {.name = "UnitRangedAttack", .func = zeros2},
    {.name = "GetCorpseMapPosition", .func = zeros2},
    {.name = "GetDeathReleasePosition", .func = zeros2},
    {.name = "GetCursorPosition", .func = zeros2}, // the mouse position is not handed to Lua yet
    {.name = "UnitAttackPower", .func = zeros3},
    {.name = "UnitRangedAttackPower", .func = zeros3},
    {.name = "UnitSelectionColor", .func = zeros4},
    {.name = "UnitRangedDamage", .func = zeros6},
    {.name = "UnitDamage", .func = zeros7},
    {.name = "GetBattlefieldPosition", .func = zerosNil},
    {.name = "GetBattlefieldFlagPosition", .func = zerosNil},
    {.name = "GetMapLandmarkInfo", .func = getMapLandmarkInfo},
    {.name = "GetMapOverlayInfo", .func = getMapOverlayInfo},
    {.name = "UpdateMapHighlight", .func = updateMapHighlight},
    {.name = "GetQuestLogLeaderBoard", .func = nils3Checked},
    {.name = "GetQuestLogItemDrop", .func = nils3Checked},
    {.name = "GetQuestPOILeaderBoard", .func = nils3Checked},
    {.name = "GetMacroIconInfo", .func = getMacroIconInfo},
    {.name = "IsZoomOutAvailable", .func = lua::returnTrue},     // orig: 0x00545050, true while 0x00ACCF04 is not -2
    {.name = "HasCompletedAnyAchievement", .func = returnFalse}, // orig: 0x005B1EC0, the list starts empty
    {.name = "GetQuestTimers", .func = accept}, // orig: 0x005E6240, one value per running quest timer: none
    // the tenth round: WatchFrame, with an empty quest log and no tracked achievements
    {.name = "GetNumQuestLogEntries", .func = zeros2},           // orig: 0x005DF010
    {.name = "GetQuestIndexForTimer", .func = returnNil},        // orig: 0x005E4FB0
    {.name = "GetQuestIndexForWatch", .func = returnNil},        // orig: 0x005DF780
    {.name = "GetQuestLink", .func = returnNil},                 // orig: 0x005E51D0
    {.name = "IsQuestLogSpecialItemInRange", .func = returnNil}, // orig: 0x005E54C0
    {.name = "GetQuestSortIndex", .func = returnZero},           // orig: 0x005DFA10, -1 plus one
    {.name = "SortQuestWatches", .func = returnFalse},           // orig: 0x005E64B0, nothing moved
    {.name = "GetTrackedAchievements", .func = accept},          // orig: 0x005B2040, one id per tracked one: none
    {.name = "GetQuestWatchIndex", .func = accept},              // orig: 0x005DFC40
    {.name = "GetQuestLogSpecialItemInfo", .func = accept},      // orig: 0x005E52D0
    {.name = "GetQuestLogSpecialItemCooldown", .func = accept},  // orig: 0x005E53D0
});

} // namespace

void FrameScript::registerGameApi() {
    registerOptionsApi();
    lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kGameGlobals);
    registerNotWired(state(), *this, std::make_index_sequence<kNotWired.size()>{});
}

} // namespace ow::ui
