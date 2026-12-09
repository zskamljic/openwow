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
#include "macro_facts.hpp"
#include "ow/ui/addons.hpp"
#include "ow/ui/bindings.hpp"
#include "sound_api.hpp"

#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/pet.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/combat_log.hpp"
#include "ow/ui/friends_api.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/pvp_api.hpp"
#include "ow/ui/unit_names.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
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
using lua::checkInt, lua::checkString, lua::pushFlag, lua::pushZeros;

bool isPlayer(std::string_view unit) { return core::iequals(unit, "player"); }

// --- the client and its CVars --------------------------------------------------------------------

// GetText("token" [,gender] [,ordinal]) (orig: Script_GetText 0x0081B720, lookup 0x00819D40): the
// GlobalStrings key with the locale's plural suffix and, for gender 3, "_FEMALE", then the same key
// without the female suffix, the bare key with it, and finally the bare key. Missing strings are "".
int getText(lua_State* L) {
    const char* token = checkString(L, 1, R"(Usage: GetText("token" [,gender] [,ordinal]))");
    const int gender = lua_isnumber(L, 2) != 0 ? static_cast<int>(lua_tonumber(L, 2)) : 0;
    const int ordinal = lua_isnumber(L, 3) != 0 ? static_cast<int>(lua_tonumber(L, 3)) : -1;
    // 0x00817D10: enUS picks the singular only for 1, its plural otherwise. The ordinal defaults to -1,
    // so ordinary calls ask for the plural key first; the bare key is the last fallback.
    const int form = ordinal == 1 ? 0 : 1;
    std::string pluralSuffix;
    if (form >= 1 && form <= 9) {
        pluralSuffix = std::format("_P{}", form);
    }
    const std::string femaleSuffix = gender == 3 ? "_FEMALE" : "";

    const auto find = [L](const std::string& key) -> std::optional<std::string> {
        lua_getfield(L, LUA_GLOBALSINDEX, key.c_str());
        const char* value = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
        std::optional<std::string> out = value != nullptr ? std::optional(std::string(value)) : std::nullopt;
        lua_pop(L, 1);
        return out;
    };
    const std::string base(token);
    const auto emit = [L, &find](const std::string& key) {
        if (const auto value = find(key)) {
            lua_pushstring(L, value->c_str());
            return true;
        }
        return false;
    };
    std::string key = base;
    key += pluralSuffix;
    key += femaleSuffix;
    if (emit(key)) {
        return 1;
    }
    key.resize(base.size() + pluralSuffix.size());
    if (emit(key)) {
        return 1;
    }
    key = base;
    key += femaleSuffix;
    if (emit(key)) {
        return 1;
    }
    if (emit(base)) {
        return 1;
    }
    lua_pushliteral(L, "");
    return 1;
}

// GetCVar("cvar") (orig: 0x00510040): the value, nil for an unknown one.
int getCVar(lua_State* L) { return lua::getCVarValue(L, true, false); }
// GetCVarBool("cvar") (orig: 0x005100C0): 1 when the value reads as true, else nil.
int getCVarBool(lua_State* L) { return lua::getCVarBool(L, true); }
// GetCVarDefault("cvar") (orig: 0x00510150): the registration's default; an unknown one is an error.
int getCVarDefault(lua_State* L) { return lua::getCVarDefault(L, true); }
// GetCVarMin/GetCVarMax (orig: 0x00514D40, 0x00514E30): share their limits with GlueXML but hide bit-0x40 CVars.
int getCVarMin(lua_State* L) { return lua::cvarBound(L, false, true); }
int getCVarMax(lua_State* L) { return lua::cvarBound(L, true, true); }
// SetCVar("cvar", value[, "scriptCvar"]) (orig: 0x00514C10): an unknown or hidden (0x40) CVar is an error, a
// 0x04 or 0x100 one read-only; a value that is not a string or number sets "" (0x009E14A0). A protected one (0x08)
// is refused in combat lockdown (CSimpleTop 0x00B499A8 +0x124C, what InCombatLockdown 0x00511CC0 reads) with the
// blocked-action events of 0x00513530(0, 2); openwow has no combat lockdown (InCombatLockdown is nil), so it is
// always set. A string argument 3 then fires CVAR_UPDATE (event 0x12A, "%s%s") with it and the value given.
int setCVar(lua_State* L) {
    const char* name = checkString(L, 1, R"(Usage: SetCVar("cvar", value [, "scriptCvar"))");
    const core::CVar* var = lua::findCVar(L, name, true, true);
    if ((var->flags() & (0x04U | 0x100U)) != 0) {
        return lua::raise(L, "\"{}\" is read-only", name);
    }
    const char* given = lua_tostring(L, 2);
    const std::string value = given != nullptr ? given : "";
    (void)owner(L).environment().cvars->set(name, value); // a callback may refuse it; the client says nothing then
    if (lua_isstring(L, 3) != 0) {
        const std::array<std::string, 2> args{lua_tostring(L, 3), value};
        owner(L).fireEvent("CVAR_UPDATE", args);
    }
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
    lua_pushstring(L, owner(L).environment().locale.c_str());
    return 1;
}
// GetExpansionLevel and GetAccountExpansionLevel are one function (orig: 0x004DDC20): the account's.
int getExpansionLevel(lua_State* L) {
    lua_pushnumber(L, owner(L).environment().expansion);
    return 1;
}
// GetScreenWidth/GetScreenHeight (orig: 0x0051AEF0, 0x0051AF50): the screen in UIParent's units.
int getScreenWidth(lua_State* L) { return lua::screenDimension(L, false, true); }
int getScreenHeight(lua_State* L) { return lua::screenDimension(L, true, true); }
// GetCursorPosition() (orig: 0x00510A10): CSimpleTop's mouse (+0x1224, +0x1228) in screen units, 768 high, from the
// bottom left, not scaled by UIParent (the original gives 614.4, 384 at the middle of 1920x1200); 0, 0 until the
// mouse has moved over the window. FrameXML divides by a frame's effective scale (LootFrame's lootUnderMouse).
int getCursorPosition(lua_State* L) {
    const auto& environment = owner(L).environment();
    lua_pushnumber(L, std::max(environment.mouseX, 0.0f));
    lua_pushnumber(L, std::max(environment.mouseY, 0.0f));
    return 2;
}
// TriggerTutorial("tutorial") (orig: 0x005308D0): tutorials are not shown.
int triggerTutorial(lua_State* L) {
    checkString(L, 1, "Usage: Trigger(\"tutorial\")");
    return 0;
}

// --- add-ons -------------------------------------------------------------------------------------

// The add-on an add-on function names: its name (as given; an unknown one answers as the client does), or its
// 1-based index into GetNumAddOns' list, out of range an error (orig: the shared prologue of 0x00511240 & co.).
std::string addOnName(lua_State* L, const char* usage) {
    const AddOnCatalog* addOns = owner(L).addOns;
    if (lua_isnumber(L, 1) == 0) {
        return checkString(L, 1, usage);
    }
    const auto index = std::llround(lua_tonumber(L, 1)) - 1;
    const AddOn* addOn = addOns != nullptr && index >= 0 ? addOns->visible(static_cast<std::size_t>(index)) : nullptr;
    if (addOn == nullptr) {
        return lua::raise(L, "AddOn index must be in the range of 1 to {}",
                          addOns != nullptr ? addOns->visibleCount() : 0),
               std::string{};
    }
    return addOn->name;
}
bool checkAddOnVersion(lua_State* L) {
    const core::CVarRegistry* cvars = owner(L).environment().cvars;
    const core::CVar* check = cvars != nullptr ? cvars->find("checkAddonVersion") : nullptr;
    return check != nullptr && check->getInt() != 0;
}
// GetNumAddOns() (orig: 0x00511200): the add-ons the list shows.
int getNumAddOns(lua_State* L) {
    const AddOnCatalog* addOns = owner(L).addOns;
    lua_pushnumber(L, addOns != nullptr ? static_cast<double>(addOns->visibleCount()) : 0.0);
    return 1;
}
// GetAddOnInfo(index or "name") (orig: 0x00511240): name, title, notes, enabled, loadable, reason, security. A
// loaded add-on is loadable without a reason; otherwise 0x005F7E90 with LoadOnDemand allowed says. An unknown name
// gives its name, nils and "MISSING".
int getAddOnInfo(lua_State* L) {
    const std::string name = addOnName(L, R"(Usage: GetAddOnInfo(index or "name"))");
    AddOnCatalog* addOns = owner(L).addOns;
    const AddOn* addOn = addOns != nullptr ? addOns->find(name) : nullptr;
    lua_pushstring(L, name.c_str());
    const auto pushText = [L](const std::string* text) {
        if (text != nullptr) {
            lua_pushstring(L, text->c_str());
        } else {
            lua_pushnil(L);
        }
    };
    pushText(addOn != nullptr ? addOn->value("Title") : nullptr);
    pushText(addOn != nullptr ? addOn->value("Notes") : nullptr);
    pushFlag(L, addOns != nullptr && addOns->enabled(name));
    if (addOn != nullptr && addOn->loaded) {
        lua_pushnumber(L, 1);
        lua_pushnil(L);
    } else {
        const AddOnCheck check = addOns != nullptr ? addOns->canLoad(name, true, checkAddOnVersion(L))
                                                   : AddOnCheck{.reason = AddOnReason::Missing};
        pushFlag(L, check.ok);
        if (check.reason == AddOnReason::Loadable && check.dependency == AddOnReason::Loadable) {
            lua_pushnil(L);
        } else {
            lua_pushstring(L, addOnReasonText(check.reason, check.dependency).c_str());
        }
    }
    const std::string_view security = addOnSecurityText(addOn != nullptr ? addOn->security : AddOnSecurity::Secure);
    lua_pushlstring(L, security.data(), security.size());
    return 7;
}
// GetAddOnMetadata(index or "name", "variable") (orig: 0x00511430): a Title/Notes/Author/Version/X-* value, or nil.
int getAddOnMetadata(lua_State* L) {
    constexpr const char* kUsage = R"(Usage: GetAddOnMetadata(index or "name", "variable"))";
    const std::string name = addOnName(L, kUsage);
    if (lua_isstring(L, 2) == 0) {
        return lua::raise(L, "{}", kUsage);
    }
    const AddOnCatalog* addOns = owner(L).addOns;
    const AddOn* addOn = addOns != nullptr ? addOns->find(name) : nullptr;
    const std::string* value = addOn != nullptr ? addOn->value(lua_tostring(L, 2)) : nullptr;
    if (value != nullptr) {
        lua_pushstring(L, value->c_str());
    } else {
        lua_pushnil(L);
    }
    return 1;
}
// EnableAddOn/DisableAddOn(index or "name") (orig: 0x00511840, 0x00511940 -> 0x005F90B0): the character's state for
// the next UI load, any name taken.
int setAddOnEnabled(lua_State* L, bool enabled, const char* usage) {
    const std::string name = addOnName(L, usage);
    if (AddOnCatalog* addOns = owner(L).addOns) {
        addOns->setEnabled(name, enabled);
    }
    return 0;
}
int enableAddOn(lua_State* L) { return setAddOnEnabled(L, true, R"(Usage: EnableAddOn(index or "name"))"); }
int disableAddOn(lua_State* L) { return setAddOnEnabled(L, false, R"(Usage: DisableAddOn(index or "name"))"); }
// EnableAllAddOns/DisableAllAddOns() (orig: 0x00511900, 0x00511A00): each listed add-on.
int enableAllAddOns(lua_State* L) {
    if (AddOnCatalog* addOns = owner(L).addOns) {
        addOns->setAllEnabled(true);
    }
    return 0;
}
int disableAllAddOns(lua_State* L) {
    if (AddOnCatalog* addOns = owner(L).addOns) {
        addOns->setAllEnabled(false);
    }
    return 0;
}
// ResetDisabledAddOns() (orig: 0x00511A40 -> 0x005F91E0): the character's saved states again, this session's
// Enable/Disable calls dropped.
int resetDisabledAddOns(lua_State* L) {
    if (const auto& reset = owner(L).resetAddOnStates) {
        reset();
    }
    return 0;
}
// IsAddOnLoadOnDemand(index or "name") (orig: 0x00511A60).
int isAddOnLoadOnDemand(lua_State* L) {
    const std::string name = addOnName(L, R"(Usage: IsAddOnLoadOnDemand(index or "name"))");
    const AddOnCatalog* addOns = owner(L).addOns;
    const AddOn* addOn = addOns != nullptr ? addOns->find(name) : nullptr;
    pushFlag(L, addOn != nullptr && addOn->loadOnDemand);
    return 1;
}
// GetAddOnDependencies(index or "name") (orig: 0x005179B0): the required dependencies, nothing for an unknown name.
int getAddOnDependencies(lua_State* L) {
    const std::string name = addOnName(L, R"(Usage: GetAddOnDependencies(index or "name"))");
    const AddOnCatalog* addOns = owner(L).addOns;
    const AddOn* addOn = addOns != nullptr ? addOns->find(name) : nullptr;
    if (addOn == nullptr) {
        return 0;
    }
    const int count = static_cast<int>(addOn->requiredDeps.size());
    luaL_checkstack(L, count, nullptr);
    for (const auto& dependency : addOn->requiredDeps) {
        lua_pushstring(L, dependency.c_str());
    }
    return count;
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
// IsAddOnLoaded(index or "name") (orig: 0x00511B30): whether LoadAddOn took it, and whether it finished loading.
int isAddOnLoaded(lua_State* L) {
    const std::string name = addOnName(L, R"(Usage: IsAddOnLoaded(index or "name"))");
    const AddOnCatalog* addOns = owner(L).addOns;
    const AddOn* addOn = addOns != nullptr ? addOns->find(name) : nullptr;
    pushFlag(L, addOn != nullptr && addOn->loading);
    pushFlag(L, addOn != nullptr && addOn->loaded);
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
    for (const auto& c : owner(L).environment().classes) {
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
        for (const auto& slot : owner(L).environment().inventorySlots) {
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
// The ones answered from the objects are in unit_api.cpp. These read systems not wired yet (experience,
// PvP rank, the faction group of anyone but the selected character) and answer as without the unit.

// The selected character's race row, or null (none, or not "player").
const FrameScript::RaceInfo* playerRace(lua_State* L, const char* unit) {
    if (!isPlayer(unit)) {
        return nullptr;
    }
    for (const auto& r : owner(L).environment().races) {
        if (r.id == owner(L).environment().character.race) {
            return &r;
        }
    }
    return nullptr;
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
// The unit functions that answer one number, 0 without the unit's object: UnitXP (0x0060EA60), UnitXPMax
// (0x0060EAE0), UnitPVPRank (0x00611C40).
int unitZero(lua_State* L, const char* usage) {
    checkString(L, 1, usage);
    lua_pushnumber(L, 0);
    return 1;
}
int unitXP(lua_State* L) { return unitZero(L, "Usage: UnitXP(\"unit\")"); }
int unitXPMax(lua_State* L) { return unitZero(L, "Usage: UnitXPMax(\"unit\")"); }
int unitPVPRank(lua_State* L) { return unitZero(L, "Usage: UnitPVPRank(\"unit\")"); }
// UnitSelectionColor("unit") (orig: 0x0060DA00): 0x00521BF0's colour with its name flag 0. Each byte is scaled by the
// float 0x009EAD78 (0x3B80806E, a little under 1/255): red goes out straight from the FPU as a double, green, blue and
// alpha are stored as floats first (0x0060DA81..0x0060DACE), so a full red is 0.9999978030100465 and a full alpha
// 0.9999977946281433, as the original answers. A string that is no token resolves to guid 0: the blue too.
int unitSelectionColor(lua_State* L) {
    const char* unitToken = checkString(L, 1, R"(Usage: UnitSelectionColor("unit"))");
    const GameWorld* world = lua::worldOf(L);
    const UnitNameColor c = world != nullptr ? ow::ui::unitSelectionColor(*world, resolveUnit(*world, unitToken).guid)
                                             : UnitNameColor{.b = 0xFF};
    constexpr auto kByteScale = std::bit_cast<float>(0x3B80806EU);
    lua_pushnumber(L, static_cast<double>(kByteScale) * c.r);
    for (const std::uint8_t v : {c.g, c.b, c.a}) {
        lua_pushnumber(L, static_cast<double>(kByteScale * static_cast<float>(v)));
    }
    return 4;
}
// SetPortraitTexture(texture, "unit") (orig: 0x006113E0): the client clears the texture first (0x006115BA),
// then renders the unit's model head into a 64x64 texture (0x00619580) or picks a pre-rendered one:
// `Interface\CharacterFrame\TemporaryPortrait-<sex>-<race>` for a cached player (0x00618180),
// `...-Pet` / `...-Vehicle-Organic` / `...-Vehicle-Mechanical` for a group member (0x00618230).
// We have no render-to-texture, so the host draws the model in the Texture's own rectangle; the
// pre-rendered paths are used when the unit has no object in the world.
int setPortraitTexture(lua_State* L) {
    const char* unitToken = checkString(L, 2, R"(Usage: SetPortraitTexture(texture, "unit"))");
    auto* region = dynamic_cast<Region*>(FrameScript::toObject(L, 1));
    if (region != nullptr) {
        region->texture.clear();
        region->portrait.reset();
        region->layout.imageWidth = 0.0f;
        region->layout.imageHeight = 0.0f;
    }
    const GameWorld* world = lua::worldOf(L);
    const UnitToken token = world != nullptr ? resolveUnit(*world, unitToken) : UnitToken{};
    if (region != nullptr && token.valid && token.guid != 0 && token.guid != kNoUnit) {
        if (world->objects().find(token.guid) != nullptr) {
            static std::uint32_t serial = 0;
            region->portrait = PortraitScene{.unit = token.guid, .serial = ++serial};
            lua::pushBoolean(L, 1);
            return 1;
        }
        std::string path;
        if (token.guid == world->player()) {
            // The glue character's race/sex, as UnitRace and friends use before the object exists.
            const auto& env = owner(L).environment();
            const char* sex = env.character.sex == 1 ? "Female" : "Male"; // 0x00AD6628 strings
            std::string_view file;
            for (const FrameScript::RaceInfo& race : env.races) {
                if (race.id == env.character.race) {
                    file = race.file;
                    break;
                }
            }
            if (!file.empty()) {
                path = std::format("Interface\\CharacterFrame\\TemporaryPortrait-{}-{}", sex, file);
            }
        } else if (std::string_view(unitToken).contains("pet")) {
            path = "Interface\\CharacterFrame\\TemporaryPortrait-Pet";
        }
        if (!path.empty() && owner(L).imageSize && owner(L).imageSize(path)) {
            owner(L).setTexture(*region, path);
            lua::pushBoolean(L, 1);
            return 1;
        }
    }
    lua::pushBoolean(L, 0);
    return 1;
}
// GetMoney (orig: 0x0060FBA0): the player's coins; 0 without the player.
// GetCursorMoney (orig: 0x00515A50): the coins on the cursor; none.

// --- action bars, pets, totems -------------------------------------------------------------------

// GetActionText(slot) (orig: 0x005A7D90): a macro's name (record +0x20) or an equipment set's (+0x114), else nil.
// IsEquippedAction and the other item-slot queries are action_api.cpp's.
int getActionText(lua_State* L) {
    const int slot = checkInt(L, 1, "Usage: GetActionText(slot)");
    const GameWorld* world = lua::worldOf(L);
    const std::uint32_t action = world != nullptr && slot >= 1 && std::cmp_less_equal(slot, net::kActionButtons)
                                     ? world->action(static_cast<std::size_t>(slot - 1))
                                     : 0;
    if (net::isMacroAction(action)) {
        if (const auto macro = world->macro(net::macroRecordId(action))) {
            lua_pushlstring(L, macro->name.data(), macro->name.size());
            return 1;
        }
    }
    if (net::isEquipmentSetAction(action)) {
        const auto sets = world->equipmentSets();
        const auto it = std::ranges::find(sets, net::equipmentSetIndex(action), &net::EquipmentSetRecord::index);
        if (it != sets.end()) {
            lua_pushlstring(L, it->name.data(), it->name.size());
            return 1;
        }
    }
    return returnNil(L);
}
// GetActionBarToggles() (orig: 0x005A8790): the four extra bars, off.
int getActionBarToggles(lua_State* L) {
    pushNils(L, 4);
    return 4;
}
// GetPetActionInfo(index) (orig: 0x005D4EC0): name, subtext, texture, isToken, isActive, autoCastAllowed,
// autoCastEnabled. Seven nils without a pet, an empty slot or an index outside 1..10.
int getPetActionInfo(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: GetPetActionInfo(index)");
    const GameWorld* world = lua::worldOf(L);
    const auto info = world != nullptr && index >= 1 && std::cmp_less_equal(index, net::kPetActionSlots)
                          ? world->petAction(static_cast<std::size_t>(index - 1))
                          : std::nullopt;
    if (!info) {
        pushNils(L, 7);
        return 7;
    }
    const auto pushText = [&](const std::string& text) {
        if (text.empty()) {
            lua_pushnil(L);
        } else {
            lua_pushlstring(L, text.data(), text.size());
        }
    };
    pushText(info->name);
    pushText(info->subtext);
    pushText(info->texture);
    lua::pushFlag(L, info->token);
    lua::pushFlag(L, info->active);
    lua::pushFlag(L, info->autoCastAllowed);
    lua::pushFlag(L, info->autoCastEnabled);
    return 7;
}
// IsPetAttackAction(index) (orig: 0x005D5A10 -> 0x005D41B0): a Lua boolean (0x0084E4D0 = lua_pushboolean),
// true for the attack command, false otherwise. T-0512 live parity: the original pushes boolean true/false,
// not the client's usual 1/nil flag.
int isPetAttackAction(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: IsPetAttackAction(index)");
    const GameWorld* world = lua::worldOf(L);
    const auto info = world != nullptr && index >= 1 && std::cmp_less_equal(index, net::kPetActionSlots)
                          ? world->petAction(static_cast<std::size_t>(index - 1))
                          : std::nullopt;
    lua::pushBoolean(L, info.has_value() && info->attack);
    return 1;
}
// GetPetActionsUsable (orig: 0x005D53C0): 1 while we have a pet we control, nil otherwise.
int getPetActionsUsable(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    return lua::pushFlag(L, world != nullptr && world->petActionsUsable());
}
// GetPetActionSlotUsable(index) (orig: 0x005D5400): 1 for a controllable empty slot or castable spell, nil
// otherwise (the client checks a spell's power/targets through Spell_C_CanCast).
int getPetActionSlotUsable(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: GetPetActionSlotsUsable(index)");
    const GameWorld* world = lua::worldOf(L);
    const bool usable = world != nullptr && index >= 1 && std::cmp_less_equal(index, net::kPetActionSlots) &&
                        world->petActionSlotUsable(static_cast<std::size_t>(index - 1));
    return lua::pushFlag(L, usable);
}
// GetPetActionCooldown(index) (orig: 0x005D5280): start, duration and enable, all 0 without a pet. The original
// checks 1..9 (not the bar's tenth slot), then asks for the spell of that action on the pet's cooldown list.
int getPetActionCooldown(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: GetPetActionCooldown(index)");
    const GameWorld* world = lua::worldOf(L);
    // With no pet, or an index outside 1..9, the original pushes three zeroes (0x005D5280).
    const SpellCooldown cd = world != nullptr && index >= 1 && index <= 9
                                 ? world->petActionCooldown(static_cast<std::size_t>(index - 1))
                                 : SpellCooldown{.enabled = false};
    lua_pushnumber(L, cd.start);
    lua_pushnumber(L, cd.duration);
    lua_pushnumber(L, cd.enabled ? 1 : 0);
    return 3;
}
// PetHasActionBar() (orig: 0x005D3720): 1 when PetInfo holds a pet and the possession bit is clear.
int petHasActionBar(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    return lua::pushFlag(L, world != nullptr && world->petHasActionBar());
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
    lua::pushBoolean(L, 0);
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
// --- spells, skills, inventory, quests -----------------------------------------------------------

// HasPetSpells() (orig: 0x0053DD30): nil, nil without pet spells.
int hasPetSpells(lua_State* L) {
    pushNils(L, 2);
    return 2;
}
// SetSelectedSkill(index) (orig: 0x005CD860): selects nothing without skill lines.
int setSelectedSkill(lua_State* L) {
    checkInt(L, 1, "Usage: SetSelectedSkill(index)");
    return 0;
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
int emptyString(lua_State* L) {
    lua_pushstring(L, "");
    return 1;
}
// The four zone strings (orig: Script_GetZoneText 0x00515570, GetRealZoneText 0x005155A0,
// GetSubZoneText 0x005155D0, GetMinimapZoneText 0x00515600): the client's globals, "" without a zone.
int getZoneText(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushString(L, world != nullptr ? world->zoneTexts().zone : "");
    return 1;
}
int getRealZoneText(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushString(L, world != nullptr ? world->zoneTexts().real : "");
    return 1;
}
int getSubZoneText(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushString(L, world != nullptr ? world->zoneTexts().sub : "");
    return 1;
}
int getMinimapZoneText(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushString(L, world != nullptr ? world->zoneTexts().minimap : "");
    return 1;
}
// GetGameTime() (orig: 0x00608230): the server's hour and minute, 0 and 0 until the login sets them.
int getGameTime(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto time = world != nullptr ? world->gameTime() : std::nullopt;
    lua_pushnumber(L, time ? time->first : 0);
    lua_pushnumber(L, time ? time->second : 0);
    return 2;
}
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
// GetNumTrackingTypes() (orig: 0x0057F170): visible static tracking types plus known tracking spells.
int getNumTrackingTypes(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? world->numTrackingTypes() : 0);
    return 1;
}
// GetTrackingInfo(index) (orig: 0x0057F1B0): (name, texture, active, category) for the 1-based index.
int getTrackingInfo(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const int index = checkInt(L, 1, "Usage: GetTrackingInfo(index)");
    const auto info = world != nullptr ? world->trackingInfo(index) : std::nullopt;
    if (!info) {
        return 0;
    }
    lua_pushstring(L, info->name.c_str());
    lua_pushstring(L, info->texture.c_str());
    if (info->active) {
        lua_pushnumber(L, 1.0);
    } else {
        lua_pushnil(L);
    }
    lua_pushstring(L, info->category.c_str());
    return 4;
}
// SetTracking(index) (orig: 0x0057F380): 1-based; 0/nil clears the selected static/spell tracking.
int setTracking(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    const int index = (lua_gettop(L) < 1 || lua_isnil(L, 1)) ? 0 : checkInt(L, 1, "Usage: SetTracking(index)");
    if (world != nullptr) {
        world->setTracking(index);
    }
    return 0;
}
// GetTrackingTexture() (orig: 0x0057F4F0): the active spell/selected static tracking icon.
int getTrackingTexture(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua_pushstring(L, world != nullptr ? world->trackingTexture().c_str() : R"(Interface\Minimap\Tracking\None)");
    return 1;
}
// IsBattlefieldArena() (orig: 0x0054BAE0): 1 when the battlefield the battlemaster offers (0x00BEA53C, a
// BattlemasterList row) is of type 4, an arena; nil without one. No battlemaster list is kept yet: nil.
// GetBattlefieldInfo() (orig: 0x0054D770): that battlefield's name, description, ... (six values); nothing
// without one, as here.
int returnNothing(lua_State* /*L*/) { return 0; }
// SetLFGComment("comment") (orig: 0x00553F50 -> 0x005539A0): the comment is kept (0x00ACD89C) and, while in the LFG
// system, sent as CMSG_SET_LFG_COMMENT (0x366, at most three in a row within a time window); outside it only marked
// to send later. We are never in it yet, so nothing is sent; the comment is not kept, as nothing reads it back.
int setLFGComment(lua_State* /*L*/) { return 0; }
// IsActiveBattlefieldArena() (orig: 0x00549AD0): nil, nil outside an arena.
int nils2(lua_State* L) {
    pushNils(L, 2);
    return 2;
}
// IsXPUserDisabled() (orig: 0x00614140): PLAYER_FLAGS bit 25 of the active player; no player: nil.
int isXPUserDisabled(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const object::Object* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (self == nullptr) {
        return 0;
    }
    lua::pushBoolean(L, (self->u32(net::uf::PLAYER_FLAGS) & net::player_flag::NoXpGain) != 0);
    return 1;
}

int nils3(lua_State* L) {
    pushNils(L, 3);
    return 3;
}

// IsResting() (orig: 0x0060DD40): the active player's PLAYER_FLAGS bit 5 (0x20). The client pushes the
// number 1 when it is set and one nil otherwise, never a boolean (PlayerFrame.lua's UpdateStatus only
// tests truth); without the player it also pushes a single nil.
int isResting(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const object::Object* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (self == nullptr || (self->u32(net::uf::PLAYER_FLAGS) & net::player_flag::Resting) == 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushnumber(L, 1.0);
    return 1;
}

// GetNetStats() (orig: 0x00510AC0): bandwidth in, bandwidth out (the floats 0x006320d0 reads) and latency.
// openwow has no bandwidth counters yet; all three are numbers so FrameXML's per-frame latency check works.
int getNetStats(lua_State* L) {
    pushZeros(L, 3);
    return 3;
}

// GetRestState() (orig: 0x0051B8B0): the Exhaustion.dbc row (id, name, factor) for the byte at
// PLAYER_BYTES_2+3; nil three times without a player or a row (MainMenuBar.lua:317 compares the id with 3).
int getRestState(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const object::Object* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (self == nullptr) {
        return nils3(L);
    }
    const auto rowId = static_cast<std::uint32_t>(self->byte(net::uf::PLAYER_BYTES_2, 3));
    const db::Database* db = world->database();
    if (db == nullptr) {
        return nils3(L);
    }
    const auto table = db->table<db::schema::Exhaustion>();
    if (!table) {
        return nils3(L);
    }
    const auto row = table->get().find(rowId);
    if (!row) {
        return nils3(L);
    }
    lua_pushnumber(L, static_cast<double>(row->getUInt32(db::schema::Exhaustion::kId)));
    lua_pushstring(L, std::string(row->getLocString(db::schema::Exhaustion::kName)).c_str());
    lua_pushnumber(L, static_cast<double>(row->getFloat(db::schema::Exhaustion::kFactor)));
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

// The party slot at index 1..4, when it holds a member (0x00BD1948; Script_GetPartyMember 0x0052C1D0).
const net::PartyMember* partySlot(const GameWorld* world, int index, bool allowOffline = true) {
    if (world == nullptr || index < 1 || index > 4) {
        return nullptr;
    }
    const std::span<const net::PartyMember> party = world->partyMembers();
    if (static_cast<std::size_t>(index) > party.size()) {
        return nullptr;
    }
    const net::PartyMember& member = party[static_cast<std::size_t>(index) - 1];
    return !member.empty() && (allowOffline || member.online()) ? &member : nullptr;
}

const net::PartyMember* partyMemberOf(const GameWorld& world, std::uint64_t guid) {
    if (guid == 0) {
        return nullptr;
    }
    const auto it =
        std::ranges::find_if(world.partyMembers(), [guid](const net::PartyMember& m) { return m.guid == guid; });
    return it != world.partyMembers().end() ? &*it : nullptr;
}

// GetPartyMember(1-4) (orig: 0x0052C1D0): 1 when the slot has a guid, nil otherwise.
int getPartyMember(lua_State* L) {
    const int index = lua_isnumber(L, 1) != 0 ? static_cast<int>(lua_tonumber(L, 1)) : 0;
    if (index < 1 || index > 4) {
        return lua::raise(L, "Usage: GetPartyMember(1-4)");
    }
    return lua::pushFlag(L, partySlot(lua::worldOf(L), index) != nullptr);
}
// GetNumPartyMembers() (orig: 0x0052C110): the occupied slots, online or not.
int getNumPartyMembers(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    std::size_t count = 0;
    if (world != nullptr) {
        for (const net::PartyMember& member : world->partyMembers()) {
            if (!member.empty()) {
                ++count;
            }
        }
    }
    lua_pushnumber(L, static_cast<double>(count));
    return 1;
}
// IsPartyLeader() (orig: 0x0052CCD0): the leader guid is our own.
// IsRaidLeader() (orig: 0x00573A60): the same comparison (leader guid at the global is our own). No raid
// roster is kept yet; the answer is the party leader test, which is also right for a party.
int isPartyLeader(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    return lua::pushFlag(L, world != nullptr && world->partyLeader() != 0 && world->partyLeader() == world->player());
}
// GetPartyLeaderIndex() (orig: 0x0052C270): the slot plus one, or 0 without a leader.
int getPartyLeaderIndex(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    double index = 0;
    if (world != nullptr && world->partyLeader() != 0) {
        const std::span<const net::PartyMember> party = world->partyMembers();
        for (std::size_t i = 0; i < party.size(); ++i) {
            if (party[i].guid == world->partyLeader()) {
                index = static_cast<double>(i + 1);
                break;
            }
        }
    }
    lua_pushnumber(L, index);
    return 1;
}
// UnitInParty("unit") (orig: 0x0060C920, 0x0052C680): us or one of the four slots, pets excluded.
int unitInParty(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const UnitToken token =
        world != nullptr ? resolveUnit(*world, lua::checkString(L, 1, R"(Usage: UnitInParty("unit"))")) : UnitToken{};
    if (!token.valid || token.guid == 0 || world == nullptr) {
        return returnNil(L);
    }
    if (token.guid == world->player()) {
        return lua::pushFlag(L, true);
    }
    return lua::pushFlag(L, partyMemberOf(*world, token.guid) != nullptr);
}
// UnitIsPartyLeader("unit") (orig: 0x0060C770): the resolved unit's guid is the leader's.
int unitIsPartyLeader(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const UnitToken token = world != nullptr
                                ? resolveUnit(*world, lua::checkString(L, 1, R"(Usage: UnitIsPartyLeader("unit"))"))
                                : UnitToken{};
    return lua::pushFlag(L, token.valid && world != nullptr && token.guid != 0 && token.guid == world->partyLeader());
}
// UnitHasLFGDeserter("unit") / UnitHasLFGRandomCooldown("unit") (orig: 0x00555840, 0x00555760): whether the unit has
// Dungeon Deserter (spell 71041) / Dungeon Cooldown (71328) among its auras (0x007282A0); a party member we do not
// see answers from the party's aura list (0x00513C30), which is not kept yet: false. A token that names nobody
// answers nothing.
int unitHasLFGAura(lua_State* L, std::uint32_t spellId, const char* usage) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "{}", usage);
    }
    const GameWorld* world = lua::worldOf(L);
    const std::uint64_t guid = world != nullptr ? resolveUnit(*world, lua_tostring(L, 1)).guid : 0;
    if (guid == 0) {
        return 0;
    }
    if (world->objects().find(guid) != nullptr) {
        lua::pushBoolean(L, world->hasAuraSpell(guid, spellId));
        return 1;
    }
    if (partyMemberOf(*world, guid) != nullptr) {
        lua::pushBoolean(L, false);
        return 1;
    }
    return 0;
}
int unitHasLFGDeserter(lua_State* L) {
    constexpr std::uint32_t kDungeonDeserter = 71041;
    return unitHasLFGAura(L, kDungeonDeserter, R"(Usage: UnitHasLFGDeserter("unit"))");
}
int unitHasLFGRandomCooldown(lua_State* L) {
    constexpr std::uint32_t kDungeonCooldown = 71328;
    return unitHasLFGAura(L, kDungeonCooldown, R"(Usage: UnitHasLFGRandomCooldown("unit"))");
}
// UnitGroupRolesAssigned("unit") (orig: 0x0060C810, 0x0052C860): tank, healer, damage from the role mask.
int unitGroupRolesAssigned(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const UnitToken token =
        world != nullptr ? resolveUnit(*world, lua::checkString(L, 1, R"(Usage: UnitGroupRolesAssigned("unit"))"))
                         : UnitToken{};
    std::uint8_t role = 0;
    if (token.valid && world != nullptr) {
        if (token.guid == world->player()) {
            role = 0; // our own role is kept apart, in 0x00BD198A
        } else if (const net::PartyMember* member = partyMemberOf(*world, token.guid); member != nullptr) {
            role = member->role;
        }
    }
    for (const int bit : {1, 2, 3}) {
        lua::pushBoolean(L, ((role >> bit) & 1U) != 0);
    }
    return 3;
}
// GetLFGInfoServer() (orig: 0x00552F30): not in a group, then the default LFG state at 0x00ACD9A0
// (all clear): false five times, "", 0, 0, 0, 0.
int getLFGInfoServer(lua_State* L) {
    for (int i = 0; i < 5; ++i) {
        lua::pushBoolean(L, 0);
    }
    lua_pushstring(L, "");
    pushZeros(L, 4);
    return 10;
}
// GetLFGRoleUpdate() (orig: 0x00554610): whether a role check is in progress (state 2), and two counts.
int getLFGRoleUpdate(lua_State* L) {
    lua::pushBoolean(L, 0);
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
        lua::pushBoolean(L, 0);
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
// GetModifiedClick("action") (orig: 0x0055FC20): the modifier bound to the action (Bindings.xml's
// <ModifiedClick>); none are loaded yet: nil.
int getModifiedClick(lua_State* L) {
    checkString(L, 1, "Usage: GetModifiedClick(\"action\")");
    return returnNil(L);
}
int getLocale(lua_State* L) {
    lua_pushstring(L, owner(L).environment().locale.c_str());
    return 1;
}
// GetBindingKey("COMMAND"[, mode]) (orig: 0x0055E9B0): every key bound to the command, one result each, in the
// order the binding list holds them (0x0055E750 walks it for the n-th match). `mode` 1-4 picks a binding set
// (default 4, the current one); we keep the current set only, so every mode answers from it.
int getFramerate(lua_State* L) {
    lua_pushnumber(L, 60.0);
    return 1;
}
int getBindingAction(lua_State* L) {
    checkString(L, 1, R"(Usage: GetBindingAction("KEY"[, checkOverride][, mode]))");
    const Bindings* bindings = owner(L).environment().bindings;
    if (bindings == nullptr) {
        return 0;
    }
    const auto* cmd = bindings->commandFor(lua_tostring(L, 1));
    if (cmd != nullptr) {
        lua::pushString(L, cmd->name);
        return 1;
    }
    return 0;
}
int getAddOnMemoryUsage(lua_State* L) {
    lua_pushnumber(L, 0.0);
    return 1;
}
int updateAddOnMemoryUsage(lua_State* /*L*/) { return 0; }
int getBindingKey(lua_State* L) {
    checkString(L, 1, R"(Usage: GetBindingKey("COMMAND"[, mode]))");
    const Bindings* bindings = owner(L).environment().bindings;
    if (bindings == nullptr) {
        return 0;
    }
    const auto keys = bindings->keysFor(lua_tostring(L, 1));
    for (const auto& key : keys) {
        lua::pushString(L, key);
    }
    return static_cast<int>(keys.size());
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
        if (script.registry().findFrame(name) != nullptr || script.frameFactory() == nullptr) {
            continue;
        }
        if (Frame* arrow = script.frameFactory()->createFrameFromLua("Model", name, parent, "")) {
            arrow->model.file = "Interface\\Minimap\\MinimapArrow.mdx";
        }
    }
    return 0;
}
// GetChannelDisplayInfo(index) (orig: 0x004FF580): nothing past the channel list, which is empty.
int getChannelDisplayInfo(lua_State* L) {
    checkInt(L, 1, "Usage: GetChannelDisplayInfo(index)");
    return 0;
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
// UnitThreatSituation("unit"[, "mob"]) (orig: UnitThreatSituation): nothing without the unit.
int unitThreatSituation(lua_State* L) {
    checkString(L, 1, R"(Usage: UnitThreatSituation("unit" [, "mob"]))");
    return 0;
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
// GetMapInfo() (orig: 0x00544CA0): the shown map's file name and its size in tiles; no map is shown until the
// player's zone is known (the map ids at 0x00ACCF04..0x00ACCF10 start at -1): nil, 0, 0.
int getMapInfo(lua_State* L) {
    lua_pushnil(L);
    pushZeros(L, 2);
    return 3;
}
// GetLootMethod() (orig: 0x0052CD90): the method's name (0x00ACC6C8 starts at 3, "group"), then the party
// and raid loot masters' indices, nil without one.
int getLootMethod(lua_State* L) {
    constexpr std::array<const char*, 5> kMethods{"freeforall", "roundrobin", "master", "group", "needbeforegreed"};
    const GameWorld* world = lua::worldOf(L);
    const std::uint8_t method = world != nullptr ? world->partyLootMethod() : 3;
    lua_pushstring(L, method < kMethods.size() ? kMethods[method] : "group");
    const std::uint64_t master = world != nullptr ? world->partyLootMaster() : 0;
    if (master != 0 && world != nullptr && master == world->player()) {
        lua_pushnumber(L, 0); // the loot master is us
    } else if (master == 0 || world == nullptr) {
        lua_pushnil(L);
    } else {
        const std::span<const net::PartyMember> party = world->partyMembers();
        const auto it = std::ranges::find_if(party, [master](const net::PartyMember& m) { return m.guid == master; });
        if (it == party.end()) {
            lua_pushnil(L);
        } else {
            lua_pushnumber(L, static_cast<double>(it - party.begin() + 1));
        }
    }
    lua_pushnil(L); // the raid loot master; no raid table yet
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
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? world->partyLootThreshold() : 2);
    return 1;
}
// The combat log's stored entries (orig: 0x0074FA70, 0x0074F2B0, 0x0074FAE0, 0x0074FC20, 0x00751120,
// 0x0074FF70 and 0x0074FA60). The store is filled by the app when a combat log packet arrives.
int combatLogGetNumEntries(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(lua::owner(L).environment().combatLog.numEntries()));
    return 1;
}
int combatLogGetCurrentEntry(lua_State* L) {
    const auto* entry = lua::owner(L).environment().combatLog.currentEntry();
    if (entry == nullptr) {
        return 0; // the client returns no values without a current entry
    }
    for (const auto& arg : entry->args) {
        lua::pushArg(L, arg);
    }
    return static_cast<int>(entry->args.size());
}
int combatLogSetCurrentEntry(lua_State* L) {
    const int index = checkInt(L, 1, "Usage: CombatLogSetCurrentEntry(index [,ignoreFilter])");
    const bool ignoreFilter = lua_toboolean(L, 2) != 0;
    return lua::owner(L).environment().combatLog.setCurrentEntry(index, ignoreFilter) ? lua::returnOne(L)
                                                                                      : lua::returnNil(L);
}
int combatLogAdvanceEntry(lua_State* L) {
    const int count = checkInt(L, 1, "Usage: CombatLogAdvanceEntry(count [,ignoreFilter])");
    const bool ignoreFilter = lua_toboolean(L, 2) != 0;
    return lua::owner(L).environment().combatLog.advanceEntry(count, ignoreFilter) ? lua::returnOne(L)
                                                                                   : lua::returnNil(L);
}
int combatLogClearEntries(lua_State* L) {
    lua::owner(L).environment().combatLog.clear();
    return 0;
}
int combatLogResetFilter(lua_State* L) {
    lua::owner(L).environment().combatLog.resetFilter();
    return 0;
}

// CombatLogAddFilter(events, srcFlags|srcGUID, dstFlags|dstGUID [,zone, zoneName]) (orig: 0x0074FF70). The
// client's first argument is a ", "-separated string; accept a table of names too, as FrameXML builds lists.
void combatLogFilterEvents(lua_State* L, CombatLogFilter& filter) {
    if (lua_isnoneornil(L, 1)) {
        filter.allEvents = true;
        return;
    }
    const auto addName = [&filter](std::string_view name) {
        name = core::trim(name);
        if (!name.empty()) {
            filter.events.emplace_back(name);
        }
    };
    if (lua_istable(L, 1)) {
        lua_pushnil(L);
        while (lua_next(L, 1) != 0) {
            if (lua_isstring(L, -1) != 0) {
                addName(lua_tostring(L, -1));
            }
            lua_pop(L, 1);
        }
        return;
    }
    if (lua_isstring(L, 1) == 0) {
        return;
    }
    const std::string_view list = lua_tostring(L, 1);
    std::size_t first = 0;
    while (first <= list.size()) {
        const std::size_t comma = list.find(',', first);
        addName(list.substr(first, comma == std::string_view::npos ? comma : comma - first));
        if (comma == std::string_view::npos) {
            break;
        }
        first = comma + 1;
    }
}
void combatLogFilterTarget(lua_State* L, int arg, std::uint64_t& guid, std::uint32_t& flags) {
    if (lua_isnumber(L, arg) != 0) {
        flags = static_cast<std::uint32_t>(std::llround(lua_tonumber(L, arg)));
    } else if (lua_isstring(L, arg) != 0) {
        guid = parseCombatLogGuid(lua_tostring(L, arg)).value_or(0);
    }
}
int combatLogAddFilter(lua_State* L) {
    CombatLogFilter filter;
    combatLogFilterEvents(L, filter);
    combatLogFilterTarget(L, 2, filter.sourceGuid, filter.sourceFlags);
    combatLogFilterTarget(L, 3, filter.destGuid, filter.destFlags);
    if (lua_isnumber(L, 4) != 0) {
        filter.zone = static_cast<std::uint32_t>(std::llround(lua_tonumber(L, 4)));
    }
    if (lua_isstring(L, 5) != 0) {
        filter.zoneName = lua_tostring(L, 5);
    }
    lua::owner(L).environment().combatLog.addFilter(std::move(filter));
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
// UnitIsSameServer("unit", "otherUnit") (orig: 0x00612670): 1 when the first unit does not resolve.
int unitIsSameServer(lua_State* L) {
    if (lua_isstring(L, 1) == 0 || lua_isstring(L, 2) == 0) {
        return lua::raise(L, R"(Usage: UnitIsSameServer("unit", "otherUnit"))");
    }
    lua_pushnumber(L, 1);
    return 1;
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
    lua_pushnumber(L, owner(L).environment().maxTitleId + 1);
    return 1;
}
int zeros2(lua_State* L) {
    pushZeros(L, 2);
    return 2;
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

// The group flags InviteUnit and AcceptGroup send (orig: 0x0051A6E0, 0x0051AB20): arguments `first`..`first + 2`
// that are true set bits 2, 4 and 8.
std::uint32_t groupFlags(lua_State* L, int first) {
    std::uint32_t flags = 0;
    for (int i = 0; i < 3; ++i) {
        if (lua_toboolean(L, first + i) != 0) {
            flags |= 2U << i;
        }
    }
    return flags;
}
// InviteUnit("name"[, ...]) (orig: 0x0051A6E0 -> 0x006D4300): with our player in the world, a name of at most 48
// bytes ("Name too long" past it) is sent as CMSG_GROUP_INVITE. Our own name sends nothing (the client's game error
// 0x40 is not shown here).
int inviteUnit(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr || world->objects().find(world->player()) == nullptr || lua_isstring(L, 1) == 0) {
        return 0;
    }
    std::size_t length = 0;
    const char* name = lua_tolstring(L, 1, &length);
    if (length > 48) {
        return lua::raise(L, "Name too long");
    }
    world->inviteToGroup(std::string_view(name, length), groupFlags(L, 2));
    return 0;
}
// AcceptGroup([...]) (orig: 0x0051AB20 -> 0x006D4450): CMSG_GROUP_ACCEPT with our player in the world.
int acceptGroup(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world != nullptr && world->objects().find(world->player()) != nullptr) {
        world->acceptGroup(groupFlags(L, 1));
    }
    return 0;
}

// Logout() and Quit() (orig: 0x00510430 and 0x00510450 -> ClientServices::Logout(quit, 0) 0x006B1930).
int logout(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->requestLogout(false);
    }
    return 0;
}
int quit(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->requestLogout(true);
    }
    return 0;
}
// CancelLogout() (orig: 0x0051AC90 -> 0x006B18C0; from tainted code it is a blocked action instead, not modelled).
int cancelLogout(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->cancelLogout();
    }
    return 0;
}
// ForceLogout() (orig: 0x005109F0 -> ClientServices::Logout(0, 1): CMSG_PLAYER_LOGOUT).
int forceLogout(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->forceLogout();
    }
    return 0;
}
// ForceQuit() (orig: 0x00510A00 -> 0x004033C0(0)): the client closes, nothing sent.
int forceQuit(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->forceQuit();
    }
    return 0;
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
    {.name = "FocusUnit", .orig = 0x00522480},
    {.name = "GrantLevel", .orig = 0x00523160},
    {.name = "GuildRoster", .orig = 0x005CB810},
    {.name = "InitiateTrade", .orig = 0x00522600},
    {.name = "LeaveBattlefield", .orig = 0x0054C250},
    {.name = "LeaveParty", .orig = 0x0052D990},
    {.name = "OfferPetition", .orig = 0x005CF220},
    {.name = "PetDismiss", .orig = 0x005D5660},
    {.name = "PositionWorldMapArrowFrame", .orig = 0x005430A0},
    {.name = "ProcessMapClick", .orig = 0x00546E80},
    {.name = "PromoteToAssistant", .orig = 0x00573EF0},
    {.name = "PromoteToLeader", .orig = 0x00573E10},
    {.name = "QueryGuildEventLog", .orig = 0x005CC470},
    {.name = "QuestLogPushQuest", .orig = 0x005E4ED0},
    {.name = "QuestPOIUpdateIcons", .orig = 0x005E5740},
    {.name = "RefreshLFGList", .orig = 0x0055D280},
    {.name = "RemoveFriend", .orig = 0x006B7BD0},
    {.name = "RemoveTrackedAchievement", .orig = 0x005B48D0},
    {.name = "ReportPlayerIsPVPAFK", .orig = 0x00612D50},
    {.name = "RequestBattlefieldPositions", .orig = 0x0054DCB0},
    {.name = "RequestBattlefieldScoreData", .orig = 0x0054DCA0},
    {.name = "ResetCursor", .orig = 0x00510920},
    {.name = "RunBinding", .orig = 0x0055FAD0},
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
    {.name = "ShowWorldMapArrowFrame", .orig = 0x005434E0},
    {.name = "SignPetition", .orig = 0x005CF140},
    {.name = "SocketInventoryItem", .orig = 0x005EA6A0},
    {.name = "StartDuel", .orig = 0x005CF950},
    {.name = "SummonFriend", .orig = 0x00523260},
    {.name = "TurnInGuildCharter", .orig = 0x0059A1C0},
    {.name = "UninviteUnit", .orig = 0x0051A7A0},
    {.name = "UpdateWorldMapArrowFrames", .orig = 0x00545FE0},
    {.name = "UseQuestLogSpecialItem", .orig = 0x005E5640},
    {.name = "VehicleAimDownStart", .orig = 0x005FC920},
    {.name = "VehicleAimDownStop", .orig = 0x005FC5C0},
    {.name = "VehicleAimUpStart", .orig = 0x005FC8E0},
    {.name = "VehicleAimUpStop", .orig = 0x005FC570},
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

// --- reputation -----------------------------------------------------------------------------------

// GetFactionInfo returns thirteen values; the client pushes the number 1 for its true flags and nil for
// false (0x005D0DA0). A faction we do not know returns thirteen nils.
int pushFactionInfo(lua_State* L, const std::optional<FactionInfo>& info) {
    if (!info) {
        pushNils(L, 13);
        return 13;
    }
    lua_pushstring(L, info->name.c_str());
    lua_pushstring(L, info->description.c_str());
    lua_pushnumber(L, info->standingID);
    lua_pushnumber(L, info->barMin);
    lua_pushnumber(L, info->barMax);
    lua_pushnumber(L, info->barValue);
    pushFlag(L, info->atWarWith);
    pushFlag(L, info->canToggleAtWar);
    pushFlag(L, info->isHeader);
    pushFlag(L, info->isCollapsed);
    pushFlag(L, info->hasRep);
    pushFlag(L, info->isWatched);
    pushFlag(L, info->isChild);
    return 13;
}

// GetNumFactions() (orig: 0x005CFF20) and GetFactionInfo(index) (0x005D1150).
int getNumFactions(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? world->numFactions() : 0);
    return 1;
}
int getFactionInfo(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    return pushFactionInfo(L, world != nullptr ? world->factionInfo(checkInt(L, 1, "Usage: GetFactionInfo(index)"))
                                               : std::nullopt);
}
// GetFactionInfoByID(id) (orig: 0x005D11E0).
int getFactionInfoById(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto id = static_cast<std::uint32_t>(checkInt(L, 1, "Usage: GetFactionInfoByID(id)"));
    return pushFactionInfo(L, world != nullptr ? world->factionInfoById(id) : std::nullopt);
}
// GetWatchedFactionInfo() (orig: 0x005D1240): name, standingID, bounds and value, or nil and four zeros.
int getWatchedFactionInfo(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const auto info = world != nullptr ? world->watchedFactionInfo() : std::nullopt;
    if (!info) {
        lua_pushnil(L);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
        return 5;
    }
    lua_pushstring(L, info->name.c_str());
    lua_pushnumber(L, info->standingID);
    lua_pushnumber(L, info->barMin);
    lua_pushnumber(L, info->barMax);
    lua_pushnumber(L, info->barValue);
    return 5;
}
// IsFactionInactive(index) (orig: 0x005D0740) and GetSelectedFaction (0x005D0820).
int isFactionInactive(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const int index = checkInt(L, 1, "Usage: IsFactionInactive(index)");
    return pushFlag(L, world != nullptr && world->factionInactive(index));
}
int getSelectedFaction(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? world->selectedFaction() : 0);
    return 1;
}
// The actions (orig: 0x005D07B0, 0x005D1420, 0x005D1390, 0x005D1EE0/0x005D1E50, 0x005D1F70/0x005D2000).
int setSelectedFaction(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->selectFaction(checkInt(L, 1, "Usage: SetSelectedFaction(index)"));
    }
    return 0;
}
int setWatchedFactionIndex(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->setWatchedFactionIndex(checkInt(L, 1, "Usage: SetWatchedFactionIndex(index)"));
    }
    return 0;
}
int factionToggleAtWar(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->toggleFactionAtWar(checkInt(L, 1, "Usage: FactionToggleAtWar(index)"));
    }
    return 0;
}
int setFactionInactive(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->setFactionInactive(checkInt(L, 1, "Usage: SetFactionInactive(index)"), true);
    }
    return 0;
}
int setFactionActive(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->setFactionInactive(checkInt(L, 1, "Usage: SetFactionActive(index)"), false);
    }
    return 0;
}
int collapseFactionHeader(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->collapseFactionHeader(checkInt(L, 1, "Usage: CollapseFactionHeader(index)"));
    }
    return 0;
}
int expandFactionHeader(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->expandFactionHeader(checkInt(L, 1, "Usage: ExpandFactionHeader(index)"));
    }
    return 0;
}
int collapseAllFactionHeaders(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->collapseAllFactionHeaders();
    }
    return 0;
}
int expandAllFactionHeaders(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->expandAllFactionHeaders();
    }
    return 0;
}

// orig: 0x00564AE0. The value and the group's unit (0x005F0DF0's two ranges), or no results when no option picks.
int secureCmdOptionParse(lua_State* L) {
    const char* options = lua::checkString(L, 1, R"(Usage: SecureCmdOptionParse("options"))");
    const auto facts = macroFacts(owner(L), lua::worldOf(L));
    const macro::Pick pick = macro::selectOptionWithUnit(options, macro::conditionTestWithUnit(facts));
    if (pick.unknown || !pick.value) {
        return 0;
    }
    lua::pushString(L, *pick.value);
    if (pick.unit.empty()) {
        lua_pushnil(L);
    } else {
        lua::pushString(L, pick.unit);
    }
    return 2;
}

constexpr auto kGameGlobals = std::to_array<luaL_Reg>({
    {.name = "InviteUnit", .func = inviteUnit},
    {.name = "AcceptGroup", .func = acceptGroup},
    {.name = "Logout", .func = logout},
    {.name = "Quit", .func = quit},
    {.name = "CancelLogout", .func = cancelLogout},
    {.name = "ForceLogout", .func = forceLogout},
    {.name = "ForceQuit", .func = forceQuit},
    // the client
    {.name = "GetText", .func = getText},                           // orig: 0x0081B720
    {.name = "SecureCmdOptionParse", .func = secureCmdOptionParse}, // orig: 0x00564AE0
    {.name = "GetCVar", .func = getCVar},
    {.name = "GetCVarBool", .func = getCVarBool},
    {.name = "GetCVarDefault", .func = getCVarDefault},
    {.name = "GetCVarMin", .func = getCVarMin},
    {.name = "GetCVarMax", .func = getCVarMax},
    {.name = "SetCVar", .func = setCVar},
    {.name = "RegisterForSave", .func = registerForSave},
    {.name = "GetTime", .func = getTime},
    {.name = "GetNetStats", .func = getNetStats},           // orig: 0x00510AC0
    {.name = "IsXPUserDisabled", .func = isXPUserDisabled}, // orig: 0x00614140
    {.name = "GetExistingLocales", .func = getExistingLocales},
    {.name = "GetExpansionLevel", .func = getExpansionLevel},
    {.name = "GetAccountExpansionLevel", .func = getExpansionLevel},
    {.name = "GetScreenWidth", .func = getScreenWidth},
    {.name = "GetScreenHeight", .func = getScreenHeight},
    {.name = "IsMacClient", .func = returnNil}, // orig: 0x00510B90, the Windows build's nil
    // orig: 0x004DBFD0, the glue's function, in the game table too (0x00AC8680); GetBindingText calls it.
    {.name = "GetLocale", .func = getLocale},
    // orig: 0x00516760: 1 while a cinematic plays (0x00BD07FC), else nil. No in-game cinematics here: nil.
    {.name = "InCinematic", .func = returnNil},
    {.name = "IsLinuxClient", .func = returnNil}, // the same function
    {.name = "PlaySound", .func = soundlua::playSound},
    {.name = "PlaySoundFile", .func = soundlua::playSoundFile},
    {.name = "PlayMusic", .func = soundlua::playMusic},
    {.name = "StopMusic", .func = soundlua::stopMusic},
    {.name = "TriggerTutorial", .func = triggerTutorial},
    // No key is held: the keyboard state is not wired to the UI yet (orig: 0x00514580, 0x005146D0, 0x00514820).
    {.name = "IsShiftKeyDown", .func = returnNil},
    {.name = "IsControlKeyDown", .func = returnNil},
    {.name = "IsAltKeyDown", .func = returnNil},
    {.name = "GetModifiedClick", .func = getModifiedClick},
    {.name = "GetFramerate", .func = getFramerate},
    {.name = "GetBindingAction", .func = getBindingAction},
    {.name = "GetAddOnMemoryUsage", .func = getAddOnMemoryUsage},
    {.name = "UpdateAddOnMemoryUsage", .func = updateAddOnMemoryUsage},
    {.name = "GetBindingKey", .func = getBindingKey},
    {.name = "LoadAddOn", .func = loadAddOn},
    {.name = "IsAddOnLoaded", .func = isAddOnLoaded},
    {.name = "GetNumAddOns", .func = getNumAddOns},
    {.name = "GetAddOnInfo", .func = getAddOnInfo},
    {.name = "GetAddOnMetadata", .func = getAddOnMetadata},
    {.name = "EnableAddOn", .func = enableAddOn},
    {.name = "DisableAddOn", .func = disableAddOn},
    {.name = "EnableAllAddOns", .func = enableAllAddOns},
    {.name = "DisableAllAddOns", .func = disableAllAddOns},
    {.name = "ResetDisabledAddOns", .func = resetDisabledAddOns},
    {.name = "IsAddOnLoadOnDemand", .func = isAddOnLoadOnDemand},
    {.name = "GetAddOnDependencies", .func = getAddOnDependencies},
    {.name = "FillLocalizedClassList", .func = fillLocalizedClassList},
    {.name = "RegisterStaticConstants", .func = registerStaticConstants},
    {.name = "GetItemQualityColor", .func = getItemQualityColor},
    {.name = "GetInventorySlotInfo", .func = getInventorySlotInfo},
    // units
    {.name = "UnitFactionGroup", .func = unitFactionGroup},
    {.name = "UnitXP", .func = unitXP},
    {.name = "UnitXPMax", .func = unitXPMax},
    {.name = "UnitPVPRank", .func = unitPVPRank},
    {.name = "UnitIsPossessed", .func = returnNil}, // orig: 0x0060D860
    {.name = "SetPortraitTexture", .func = setPortraitTexture},
    {.name = "GetCursorMoney", .func = returnZero}, // orig: 0x00515A50
    {.name = "DropCursorMoney", .func = accept},    // orig: 0x00522950, no coins on the cursor
    {.name = "GetXPExhaustion", .func = returnNil}, // orig: 0x0051B960
    {.name = "GetRestState", .func = getRestState},
    {.name = "IsInGuild", .func = returnNil},        // orig: 0x0060DB20
    {.name = "OffhandHasWeapon", .func = returnNil}, // orig: 0x005EAC10
    // action bars, pets, totems
    {.name = "GetActionBarToggles", .func = getActionBarToggles},
    {.name = "SetActionBarToggles", .func = accept}, // orig: 0x005A8290, sent with the account data
    {.name = "GetActionText", .func = getActionText},
    {.name = "GetPetActionInfo", .func = getPetActionInfo},
    {.name = "IsPetAttackAction", .func = isPetAttackAction},
    {.name = "GetPetActionsUsable", .func = getPetActionsUsable},
    {.name = "GetPetActionSlotUsable", .func = getPetActionSlotUsable},
    {.name = "GetPetActionCooldown", .func = getPetActionCooldown},
    {.name = "GetMultiCastBarOffset", .func = getMultiCastBarOffset},
    {.name = "GetTotemInfo", .func = getTotemInfo},
    {.name = "GetRuneType", .func = getRuneType},
    // spells, skills, inventory, quests
    {.name = "HasPetSpells", .func = hasPetSpells},
    {.name = "SetSelectedSkill", .func = setSelectedSkill},
    {.name = "GetNumSkillLines", .func = returnZero},       // orig: 0x005CD1B0
    {.name = "GetAdjustedSkillPoints", .func = returnZero}, // orig: 0x005CE540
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
    {.name = "GetZoneText", .func = getZoneText},
    {.name = "GetRealZoneText", .func = getRealZoneText},
    {.name = "GetSubZoneText", .func = getSubZoneText},
    {.name = "GetMinimapZoneText", .func = getMinimapZoneText},
    {.name = "GetGameTime", .func = getGameTime},
    {.name = "IsInInstance", .func = isInInstance},
    {.name = "SetMapToCurrentZone", .func = accept},              // orig: 0x00547C10
    {.name = "CanHearthAndResurrectFromArea", .func = returnNil}, // orig: 0x0054C810
    {.name = "GetNumTrackingTypes", .func = getNumTrackingTypes}, // orig: 0x0057F170
    {.name = "GetTrackingInfo", .func = getTrackingInfo},         // orig: 0x0057F1B0
    {.name = "SetTracking", .func = setTracking},                 // orig: 0x0057F380
    {.name = "GetTrackingTexture", .func = getTrackingTexture},   // orig: 0x0057F4F0
    {.name = "GetNumWorldStateUI", .func = returnZero},           // orig: 0x00548720
    {.name = "GetMirrorTimerInfo", .func = getMirrorTimerInfo},
    {.name = "GetBattlefieldStatus", .func = getBattlefieldStatus},
    {.name = "GetWorldPVPQueueStatus", .func = getWorldPVPQueueStatus},
    {.name = "IsActiveBattlefieldArena", .func = nils2},
    {.name = "IsBattlefieldArena", .func = returnNil},
    {.name = "GetBattlefieldInfo", .func = returnNothing},
    {.name = "UnitHasLFGDeserter", .func = unitHasLFGDeserter},
    {.name = "UnitHasLFGRandomCooldown", .func = unitHasLFGRandomCooldown},
    {.name = "SetLFGComment", .func = setLFGComment},
    {.name = "GetNumBattlegroundTypes", .func = returnZero}, // orig: 0x0054C870
    // reputation (T-0466)
    {.name = "GetNumFactions", .func = getNumFactions},
    {.name = "GetFactionInfo", .func = getFactionInfo},
    {.name = "GetFactionInfoByID", .func = getFactionInfoById},
    {.name = "GetWatchedFactionInfo", .func = getWatchedFactionInfo},
    {.name = "IsFactionInactive", .func = isFactionInactive},
    {.name = "GetSelectedFaction", .func = getSelectedFaction},
    {.name = "SetSelectedFaction", .func = setSelectedFaction},
    {.name = "SetWatchedFactionIndex", .func = setWatchedFactionIndex},
    {.name = "FactionToggleAtWar", .func = factionToggleAtWar},
    {.name = "SetFactionInactive", .func = setFactionInactive},
    {.name = "SetFactionActive", .func = setFactionActive},
    {.name = "CollapseFactionHeader", .func = collapseFactionHeader},
    {.name = "ExpandFactionHeader", .func = expandFactionHeader},
    {.name = "CollapseAllFactionHeaders", .func = collapseAllFactionHeaders},
    {.name = "ExpandAllFactionHeaders", .func = expandAllFactionHeaders},
    // groups, LFG, friends, chat
    {.name = "GetNumPartyMembers", .func = getNumPartyMembers}, // orig: 0x0052C110
    {.name = "GetNumRaidMembers", .func = returnZero},          // orig: 0x00572B40
    {.name = "GetPartyMember", .func = getPartyMember},
    {.name = "IsPartyLeader", .func = isPartyLeader}, // orig: 0x0052CCD0
    {.name = "IsRaidLeader", .func = isPartyLeader},  // orig: 0x00573A60
    {.name = "IsPartyLFG", .func = returnNil},        // orig: 0x0052C310
    {.name = "RequestRaidInfo", .func = accept},      // orig: 0x00500BE0, asks the server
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
    {.name = "GetSelectedDisplayChannel", .func = returnNil},       // orig: 0x004FFA10
    {.name = "GetNumDisplayChannels", .func = returnZero},          // orig: 0x00504E10
    {.name = "GetActiveVoiceChannel", .func = returnNil},           // orig: 0x004FBD40
    {.name = "GetNumVoiceSessions", .func = returnZero},            // orig: 0x007DB030
    {.name = "IsVoiceChatEnabled", .func = returnNil},              // orig: 0x004FCBF0, voice is off
    {.name = "IsVoiceChatAllowedByServer", .func = returnNil},      // orig: 0x004FCCB0
    // the second round
    {.name = "CalendarGetDate", .func = calendarGetDate},
    {.name = "CanPartyLFGBackfill", .func = returnFalse}, // orig: 0x00553170, not in an LFG party
    {.name = "CombatLog_Object_IsA", .func = combatLogObjectIsA},
    {.name = "CombatLogResetFilter", .func = combatLogResetFilter},   // orig: 0x0074FA60
    {.name = "CombatLogClearEntries", .func = combatLogClearEntries}, // orig: 0x00751120
    {.name = "CombatLogAdvanceEntry", .func = combatLogAdvanceEntry}, // orig: 0x0074FC20
    {.name = "CombatTextSetActiveUnit", .func = accept},              // orig: 0x0074D580
    {.name = "CreateWorldMapArrowFrame", .func = createWorldMapArrowFrame},
    {.name = "GetChannelDisplayInfo", .func = getChannelDisplayInfo},
    {.name = "GetGMTicket", .func = accept},              // orig: 0x005AD070, asks the server; the answer is an event
    {.name = "GetNumArenaOpponents", .func = returnZero}, // orig: 0x0054A2C0
    {.name = "GetPlayerTradeMoney", .func = returnZero},  // orig: 0x00586780, no trade open
    {.name = "GetPossessInfo", .func = getPossessInfo},
    {.name = "GetPreviousArenaSeason", .func = returnZero},  // orig: 0x005A2A70, before the server says
    {.name = "GetPVPRankProgress", .func = returnZero},      // orig: 0x00608560, a stub that answers 0
    {.name = "GetVoiceCurrentSessionID", .func = returnNil}, // orig: 0x007DB1F0, no session
    {.name = "GetVoiceSessionInfo", .func = returnNil},      // orig: 0x007DB0B0
    {.name = "IsRaidOfficer", .func = returnNil},            // orig: 0x00573B00
    {.name = "PetHasActionBar", .func = petHasActionBar},    // orig: 0x005D3720
    {.name = "SetGuildRosterSelection", .func = setGuildRosterSelection},
    // the third round
    {.name = "CombatLogAddFilter", .func = combatLogAddFilter}, // orig: 0x0074FF70
    {.name = "GetGuildRosterMOTD", .func = emptyString},        // no guild
    {.name = "GetMouseFocus", .func = returnNil},               // the input router's hover is not handed to Lua yet
    {.name = "GetNumVoiceSessionMembersBySessionID", .func = accept}, // nothing for a session that is not there
    {.name = "GetSelectedSkill", .func = returnZero},                 // none selected (-1) plus one
    {.name = "GetSendMailPrice", .func = getSendMailPrice},
    {.name = "GetTargetTradeMoney", .func = returnZero},
    {.name = "InitWorldMapPing", .func = initWorldMapPing},
    {.name = "UnitInBattleground", .func = returnNil},
    {.name = "UnitThreatSituation", .func = unitThreatSituation},
    // the fourth round
    {.name = "IsThreatWarningEnabled", .func = returnNil}, // orig: 0x00517D30, its flag 0x00BD08C0 starts clear
    {.name = "UnitCanCooperate", .func = unitCanCooperate},
    {.name = "GetMapInfo", .func = getMapInfo},
    {.name = "GetLootMethod", .func = getLootMethod},
    {.name = "GetSkillLineInfo", .func = getSkillLineInfo},
    {.name = "CombatLogGetNumEntries", .func = combatLogGetNumEntries}, // orig: 0x0074FA70
    {.name = "GetLootThreshold", .func = getLootThreshold},
    {.name = "GetCurrentMapContinent", .func = returnZero},
    {.name = "CombatLogSetCurrentEntry", .func = combatLogSetCurrentEntry},
    {.name = "GetOptOutOfLoot", .func = returnNil},            // orig: 0x0052C2D0, its flag starts clear
    {.name = "IsReferAFriendLinked", .func = returnNil},       // orig: 0x0051D1B0, nil without the unit
    {.name = "GetCurrentMapDungeonLevel", .func = returnZero}, // orig: 0x00544FC0, no map shown
    {.name = "GetComboPoints", .func = getComboPoints},
    {.name = "CombatLogGetCurrentEntry", .func = combatLogGetCurrentEntry}, // orig: 0x0074F2B0
    {.name = "GetInstanceInfo", .func = getInstanceInfo},
    {.name = "UnitIsPVPFreeForAll", .func = unitIsPVPFreeForAll},
    {.name = "DungeonUsesTerrainMap", .func = returnNil}, // orig: 0x00544C40, no map shown
    {.name = "IsResting", .func = isResting},
    // the eighth round: UnitPopup, PartyMemberFrame, PlayerFrame. nil without the unit, the group or the system:
    {.name = "CanComplainChat", .func = returnNil},               // orig: 0x00500C80
    {.name = "CanGrantLevel", .func = returnNil},                 // orig: 0x0051D230
    {.name = "CanSummonFriend", .func = returnNil},               // orig: 0x0051D2B0
    {.name = "GetMuteStatus", .func = returnNil},                 // orig: 0x004FCDF0
    {.name = "GetVoiceStatus", .func = returnNil},                // orig: 0x007DB8D0
    {.name = "GetReadyCheckStatus", .func = returnNil},           // orig: 0x00574180, no ready check
    {.name = "HasFullControl", .func = returnNil},                // orig: 0x00611600
    {.name = "InCombatLockdown", .func = returnNil},              // orig: 0x00511CC0
    {.name = "IsArenaTeamCaptain", .func = returnNil},            // orig: 0x0060DC70
    {.name = "IsDisplayChannelModerator", .func = returnNil},     // orig: 0x004FFAE0
    {.name = "IsDisplayChannelOwner", .func = returnNil},         // orig: 0x004FFA70
    {.name = "IsGuildLeader", .func = returnNil},                 // orig: 0x0060DB80
    {.name = "IsMuted", .func = returnNil},                       // orig: 0x006B6CF0
    {.name = "IsPVPTimerRunning", .func = returnNil},             // orig: 0x0051BD60
    {.name = "IsSilenced", .func = returnNil},                    // orig: 0x004FFB50
    {.name = "NoPlayTime", .func = returnNil},                    // orig: 0x0051CBA0
    {.name = "PartialPlayTime", .func = returnNil},               // orig: 0x0051CB30
    {.name = "PetCanBeAbandoned", .func = returnNil},             // orig: 0x005D3780
    {.name = "PetCanBeDismissed", .func = returnNil},             // orig: 0x005D3820
    {.name = "PetCanBeRenamed", .func = returnNil},               // orig: 0x005D38C0
    {.name = "UnitInRaid", .func = returnNil},                    // orig: 0x0060CA20
    {.name = "UnitIsInMyGuild", .func = returnNil},               // orig: 0x0060C550
    {.name = "UnitIsPartyLeader", .func = unitIsPartyLeader},     // orig: 0x0060C770
    {.name = "UnitIsPVP", .func = returnNil},                     // orig: 0x0060CE20
    {.name = "UnitIsRaidOfficer", .func = returnNil},             // orig: 0x0060C8A0
    {.name = "UnitIsSilenced", .func = returnNil},                // orig: 0x004FCCF0
    {.name = "UnitIsTalking", .func = returnNil},                 // orig: 0x007DF0B0
    {.name = "UnitPlayerOrPetInParty", .func = returnNil},        // orig: 0x0060C9A0
    {.name = "UnitPlayerOrPetInRaid", .func = returnNil},         // orig: 0x0060CB20
    {.name = "HasLFGRestrictions", .func = returnFalse},          // orig: 0x0052C350, its flag starts clear
    {.name = "PlayerIsPVPInactive", .func = returnFalse},         // orig: 0x00612E20, false without the unit
    {.name = "GetBillingTimeRested", .func = returnZero},         // orig: 0x00511C40, before the login says
    {.name = "GetPVPDesired", .func = returnZero},                // orig: 0x0051BCA0, 0 without the player
    {.name = "GetPVPTimer", .func = returnZero},                  // orig: 0x0051BD00
    {.name = "GetPartyLeaderIndex", .func = getPartyLeaderIndex}, // orig: 0x0052C270
    {.name = "GetDungeonDifficulty", .func = ones2},
    {.name = "GetRaidDifficulty", .func = ones2},
    {.name = "GetRaidRosterInfo", .func = getRaidRosterInfo},
    {.name = "GetRaidTargetIndex", .func = getRaidTargetIndex},
    {.name = "GetGuildInfo", .func = getGuildInfo},
    {.name = "GetSummonFriendCooldown", .func = zeros3},
    {.name = "UnitGroupRolesAssigned", .func = unitGroupRolesAssigned}, // orig: 0x0060C810
    {.name = "UnitIsSameServer", .func = unitIsSameServer},
    {.name = "CheckInteractDistance", .func = checkInteractDistance},
    {.name = "BNGetFriendInfoByID", .func = accept}, // orig: 0x00539CC0, nothing without Battle.net
    {.name = "GetPartyAssignment", .func = accept},  // orig: 0x0052CF60, nothing without a group
    // the ninth round: WorldMapFrame, PaperDollFrame, TargetFrame. nil, 0 or nothing without the unit, the map,
    // the quest log or the equipment sets (each original read: the no-object path). The world map's continent
    // and zone lists (GetMapContinents, GetMapZones) are built when the world loads; not here yet: nothing.
    {.name = "UnitInParty", .func = unitInParty}, // orig: 0x0060C920
    {.name = "IsModifiedClick", .func = returnNil},
    {.name = "CursorCanGoInSlot", .func = returnNil},
    {.name = "QuestMapUpdateAllQuests", .func = returnZero},
    {.name = "GetCurrentMapAreaID", .func = returnZero},
    {.name = "GetCurrentMapZone", .func = returnZero},
    {.name = "GetNumBattlefieldFlagPositions", .func = returnZero},
    {.name = "GetNumBattlefieldPositions", .func = returnZero},
    {.name = "GetNumBattlefieldVehicles", .func = returnZero},
    {.name = "GetNumDungeonMapLevels", .func = returnZero},
    {.name = "GetNumMapDebugObjects", .func = returnZero},
    {.name = "GetNumMapLandmarks", .func = returnZero},
    {.name = "GetNumMapOverlays", .func = returnZero},
    {.name = "GetNumQuestItemDrops", .func = returnZero},
    {.name = "GetBattlefieldVehicleInfo", .func = accept},
    {.name = "GetInventoryItemsForSlot", .func = accept},
    {.name = "GetWintergraspWaitTime", .func = accept},
    {.name = "QuestPOIGetIconInfo", .func = accept},
    {.name = "QuestPOIGetQuestIDByVisibleIndex", .func = accept},
    {.name = "SetMapByID", .func = accept},
    {.name = "HasDebugZoneMap", .func = accept},
    {.name = "GetMapContinents", .func = accept},
    {.name = "GetMapZones", .func = accept},
    {.name = "GetNumTitles", .func = getNumTitles},
    {.name = "GetCorpseMapPosition", .func = zeros2},
    {.name = "GetDeathReleasePosition", .func = zeros2},
    {.name = "GetCursorPosition", .func = getCursorPosition},
    {.name = "UnitSelectionColor", .func = unitSelectionColor},
    {.name = "GetBattlefieldPosition", .func = zerosNil},
    {.name = "GetBattlefieldFlagPosition", .func = zerosNil},
    {.name = "GetMapLandmarkInfo", .func = getMapLandmarkInfo},
    {.name = "GetMapOverlayInfo", .func = getMapOverlayInfo},
    {.name = "UpdateMapHighlight", .func = updateMapHighlight},
    {.name = "GetQuestLogItemDrop", .func = nils3Checked},
    {.name = "GetQuestPOILeaderBoard", .func = nils3Checked},
    {.name = "GetMacroIconInfo", .func = getMacroIconInfo},
    {.name = "IsZoomOutAvailable", .func = lua::returnTrue},     // orig: 0x00545050, true while 0x00ACCF04 is not -2
    {.name = "HasCompletedAnyAchievement", .func = returnFalse}, // orig: 0x005B1EC0, the list starts empty
    // the tenth round: WatchFrame, with an empty quest log and no tracked achievements
    {.name = "IsQuestLogSpecialItemInRange", .func = returnNil}, // orig: 0x005E54C0
    {.name = "GetQuestSortIndex", .func = returnZero},           // orig: 0x005DFA10, -1 plus one
    {.name = "GetTrackedAchievements", .func = accept},          // orig: 0x005B2040, one id per tracked one: none
    {.name = "GetQuestLogSpecialItemInfo", .func = accept},      // orig: 0x005E52D0
    {.name = "GetQuestLogSpecialItemCooldown", .func = accept},  // orig: 0x005E53D0
});

} // namespace

void FrameScript::registerGameApi() {
    registerOptionsApi();
    lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kGameGlobals);
    registerUnitApi();
    registerLootApi();
    registerGossipApi();
    registerQuestApi();
    registerQuestLogApi();
    registerMerchantApi();
    registerTrainerApi();
    registerInventoryApi();
    registerActionApi();
    registerEquipmentSetApi();
    registerCompanionApi();
    registerTalentApi();
    registerVehicleApi();
    registerStatApi();
    registerFriendsApi();
    registerChatApi();
    registerMovementApi();
    registerPvpApi();
    registerNotWired(state(), *this, std::make_index_sequence<kNotWired.size()>{});
}

void FrameScript::registerFriendsApi() { ::ow::ui::registerFriendsApi(state(), environment().friends); }

} // namespace ow::ui
