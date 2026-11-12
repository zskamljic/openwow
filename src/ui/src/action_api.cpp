/// @file action_api.cpp
/// The action bar, spellbook and casting functions (T-0328): what ActionButton.lua, SpellBookFrame.lua and
/// CastingBarFrame.lua ask, answered through ui::GameWorld's spells and action bars (game_world.hpp). The client's
/// tables: actions 0x00ACF9E0, spells 0x00ACCCE0. docs/re/action-bar.md "The Lua API".

#include "lua_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/xml.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ow::ui {

namespace {

using lua::owner;

constexpr std::size_t kSlots = 144;        // the action slots (0x90)
constexpr std::size_t kPossessFirst = 120; // slots 120..131, the possess bar, which PlaceAction leaves alone
constexpr std::size_t kPossessLast = 131;
constexpr std::uint32_t kTypeMask = 0xF0000000; // the client tests the top nibble (0x005A8160)
constexpr std::uint32_t kMacro = 0x40000000;

GameWorld* worldOf(lua_State* L) { return owner(L).environment.world; }

int intArg(lua_State* L, int index, const char* usage) {
    if (lua_isnumber(L, index) == 0) {
        lua::raise(L, "{}", usage);
    }
    return static_cast<int>(std::lround(lua_tonumber(L, index)));
}

/// The 0-based slot of an action function's first argument; nullopt outside 0..143 (every helper the client
/// calls returns its "nothing" there).
std::optional<std::size_t> slotArg(lua_State* L, const char* usage) {
    const int slot = intArg(L, 1, usage) - 1;
    if (slot < 0 || std::cmp_greater_equal(slot, kSlots)) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(slot);
}

/// What slot `slot` holds; 0 without a world.
std::uint32_t actionAt(lua_State* L, std::size_t slot) {
    const GameWorld* world = worldOf(L);
    return world != nullptr ? world->action(slot) : 0;
}

/// The spell a slot holds (its type byte 0), else 0. A macro's spell is not looked into yet.
std::uint32_t spellAt(std::uint32_t action) { return (action & 0xFF000000) == 0 ? action : 0; }

std::optional<SpellView> spellOf(lua_State* L, std::uint32_t id) {
    const GameWorld* world = worldOf(L);
    return world != nullptr && id != 0 ? world->spell(id) : std::nullopt;
}

ActionState stateAt(lua_State* L, std::size_t slot) {
    const GameWorld* world = worldOf(L);
    return world != nullptr && actionAt(L, slot) != 0 ? world->actionState(slot) : ActionState{};
}

void fire(lua_State* L, const char* event) { owner(L).fireEvent(event); }

// --- action slots -----------------------------------------------------------------------------------------

// HasAction(slot) (orig: 0x005A8220 -> 0x005A8160): 1 when the slot holds anything.
int hasAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: HasAction(slot)");
    lua::pushFlag(L, slot && actionAt(L, *slot) != 0);
    return 1;
}

// GetActionInfo(slot) (orig: 0x005A8F10): "spell", spellbook index, "spell", id; "item", id; "macro" and the macro's
// id (the client: its index + 1; the UI has no macro list yet).
// Nothing for an empty slot.
int getActionInfo(lua_State* L) {
    const auto slot = slotArg(L, "Usage: GetActionInfo(slot)");
    const std::uint32_t action = slot ? actionAt(L, *slot) : 0;
    if (action == 0) {
        return 0;
    }
    if ((action & kTypeMask) == kMacro) {
        lua_pushstring(L, "macro");
        lua_pushnumber(L, action & 0x0FFFFFFF);
        return 2;
    }
    if ((action >> 24) == 0x80) {
        lua_pushstring(L, "item");
        lua_pushnumber(L, action & 0x00FFFFFF);
        return 2;
    }
    lua_pushstring(L, "spell");
    std::size_t index = 0;
    if (const SpellBook* book = worldOf(L)->spellBook()) {
        for (std::size_t i = 0; i < book->spells.size(); ++i) {
            if (book->spells[i] == action) {
                index = i + 1;
                break;
            }
        }
    }
    lua_pushnumber(L, static_cast<double>(index));
    lua_pushstring(L, "spell");
    lua_pushnumber(L, action);
    return 4;
}

// GetActionTexture(slot) (orig: 0x005A9B30 -> 0x005A97F0): the spell's icon, the item's; nil for none.
int getActionTexture(lua_State* L) {
    const auto slot = slotArg(L, "Usage: GetActionTexture(slot)");
    const std::uint32_t action = slot ? actionAt(L, *slot) : 0;
    std::string icon;
    if (const auto spell = spellOf(L, spellAt(action))) {
        icon = spell->icon;
    } else if (const GameWorld* world = worldOf(L); world != nullptr && (action >> 24) == 0x80) {
        if (const auto* item = world->item(action & 0x00FFFFFF)) {
            const std::string name = world->itemIcon(item->displayId);
            icon = name.empty() ? std::string() : "Interface\\Icons\\" + name;
        }
    }
    if (icon.empty()) {
        return lua::returnNil(L);
    }
    lua_pushlstring(L, icon.data(), icon.size());
    return 1;
}

// GetActionCount(slot) (orig: 0x005A7D10): the per-slot count, 0 outside 0..143.
int getActionCount(lua_State* L) {
    const auto slot = slotArg(L, "Usage: GetActionCount(slot)");
    lua_pushnumber(L, slot ? stateAt(L, *slot).count : 0);
    return 1;
}

// GetActionCooldown(slot) (orig: 0x005A91C0 -> 0x005A8E40): start and duration in seconds, and enable.
int getActionCooldown(lua_State* L) {
    const auto slot = slotArg(L, "Usage: GetActionCooldown(slot)");
    const ActionState state = slot ? stateAt(L, *slot) : ActionState{};
    lua_pushnumber(L, state.cooldownStart);
    lua_pushnumber(L, state.cooldownDuration);
    lua_pushnumber(L, 1);
    return 3;
}

// IsUsableAction(slot) (orig: 0x005A7E60): 1, nil when usable; nil, 1 when only the power is short; nil, nil.
int isUsableAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsUsableAction(slot)");
    const ActionState state = slot ? stateAt(L, *slot) : ActionState{};
    lua::pushFlag(L, state.usable && !state.noMana);
    lua::pushFlag(L, state.usable && state.noMana);
    return 2;
}

// ActionHasRange(slot) (orig: 0x005A95E0): the spell has a range (Spell_C_GetRangeFor's either end non-zero).
int actionHasRange(lua_State* L) {
    const auto slot = slotArg(L, "Usage: ActionHasRange(slot)");
    const auto spell = slot ? spellOf(L, spellAt(actionAt(L, *slot))) : std::nullopt;
    lua::pushFlag(L, spell && (spell->minRange != 0.0f || spell->maxRange != 0.0f));
    return 1;
}

// IsActionInRange(slot[, unit]) (orig: 0x005A9D50 -> 0x005A94C0): nil when there is nothing to be in range of,
// else 1 or 0. The unit argument is resolved but only the target is checked yet.
int isActionInRange(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsActionInRange(slot)");
    const ActionState state = slot ? stateAt(L, *slot) : ActionState{};
    if (!state.inRange) {
        return lua::returnNil(L);
    }
    lua_pushnumber(L, *state.inRange ? 1 : 0);
    return 1;
}

// IsAttackAction (0x005A9BA0 -> 0x005A96D0), IsCurrentAction (0x005AAD40 -> 0x005AA240), IsAutoRepeatAction
// (0x005A9C10 -> 0x005A9470): 1 or nil.
int isAttackAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsAttackAction(slot)");
    lua::pushFlag(L, slot && stateAt(L, *slot).attack);
    return 1;
}
int isCurrentAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsCurrentAction(slot)");
    lua::pushFlag(L, slot && stateAt(L, *slot).current);
    return 1;
}
int isAutoRepeatAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsAutorepeatAction(slot)");
    lua::pushFlag(L, slot && stateAt(L, *slot).autoRepeat);
    return 1;
}

// UseAction(slot[, unit][, button]) (orig: 0x005AC000 -> ActionBar_UseAction 0x005ABBC0). The unit is resolved
// as the client does (a token that is no token does nothing); the cast goes at the world's target.
int useAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: UseAction(slot, [, target] [, button])");
    GameWorld* world = worldOf(L);
    if (!slot || world == nullptr) {
        return 0;
    }
    if (lua_isstring(L, 2) != 0 && !resolveUnit(*world, lua_tostring(L, 2)).valid) {
        return 0;
    }
    world->useAction(*slot);
    return 0;
}

/// Puts `action` in slot `slot` and whatever was there on the cursor (orig: 0x005AAE80 sets it and tells the server;
/// 0x00520960/0x00520BE0 put a spell or macro on the cursor).
void swapIntoSlot(lua_State* L, std::size_t slot, std::uint32_t action) {
    GameWorld* world = worldOf(L);
    auto& cursor = owner(L).environment.cursor;
    const std::uint32_t old = world->action(slot);
    world->setAction(slot, action);
    cursor.action = old;
    fire(L, "CURSOR_UPDATE"); // ACTIONBAR_SLOT_CHANGED comes from ActionWatch, which sees the slot change
}

// PickupAction(slot) (orig: 0x005AC090 -> 0x005ABE70): an empty cursor takes the slot's action (the slot empties);
// with an action on the cursor it is PlaceAction. The possess bar's slots are left alone.
int pickupAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: PickupAction(slot)");
    if (!slot || worldOf(L) == nullptr || (*slot >= kPossessFirst && *slot <= kPossessLast)) {
        return 0;
    }
    const auto& cursor = owner(L).environment.cursor;
    if (cursor.action != 0 || cursor.item) {
        if (cursor.action != 0) {
            swapIntoSlot(L, *slot, cursor.action);
        }
        return 0;
    }
    if (actionAt(L, *slot) != 0) {
        swapIntoSlot(L, *slot, 0);
    }
    return 0;
}

// PlaceAction(slot) (orig: 0x005AB840 -> 0x005AB120): the cursor's action goes into the slot and the slot's old one
// onto the cursor. A passive spell is refused (GameError 0xAC). Slots 120..131 are ignored. An item from a bag on
// the cursor is not placed yet (it needs the item's use spell, 0x005AB120's item branch).
int placeAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: PlaceAction(slot)");
    const auto& cursor = owner(L).environment.cursor;
    if (!slot || worldOf(L) == nullptr || (*slot >= kPossessFirst && *slot <= kPossessLast) || cursor.action == 0) {
        return 0;
    }
    if (const auto spell = spellOf(L, spellAt(cursor.action)); spell && spell->passive) {
        return 0; // orig: GameError_Show(0xAC), ERR_PASSIVE_ABILITY - the error line is not wired to the UI yet
    }
    swapIntoSlot(L, *slot, cursor.action);
    return 0;
}

// GetActionBarPage() (orig: 0x005A7FD0) and ChangeActionBarPage(page) (orig: 0x005A7F60: 1..6, else an error;
// ACTIONBAR_PAGE_CHANGED when the page changes). GetBonusBarOffset() (orig: 0x005A7F20).
int getActionBarPage(lua_State* L) {
    const GameWorld* world = worldOf(L);
    lua_pushnumber(L, world != nullptr ? world->actionPage() : 1);
    return 1;
}
int changeActionBarPage(lua_State* L) {
    const int page = static_cast<int>(lua_tonumber(L, 1));
    if (page < 1 || page > 6) {
        return lua::raise(L, "ChangeActionBarPage() needs a page in the range 1 to {}", 6);
    }
    GameWorld* world = worldOf(L);
    if (world != nullptr) {
        world->setActionPage(page); // ACTIONBAR_PAGE_CHANGED: ActionWatch, when it sees the page change
    }
    return 0;
}
int getBonusBarOffset(lua_State* L) {
    const GameWorld* world = worldOf(L);
    lua_pushnumber(L, world != nullptr ? world->bonusBarOffset() : 0);
    return 1;
}

// --- the spellbook ------------------------------------------------------------------------------------------

/// A spellbook function's (index or name, "bookType") (orig: 0x00540670): index is 1-based into the player's book,
/// or "pet"'s (no pet spells yet); a name ("Fireball", "Fireball(Rank 2)") is looked up in the book. The spell's
/// id, 0 for none. A number outside 1..1024 is an error, as is a missing argument when `nameAllowed` is false.
std::uint32_t spellArg(lua_State* L, const char* usage, bool nameAllowed = true) {
    const GameWorld* world = worldOf(L);
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    if (lua_isnumber(L, 1) != 0) {
        const int index = static_cast<int>(lua_tonumber(L, 1) - 1.0);
        if (index < 0 || index >= 0x400) {
            return static_cast<std::uint32_t>(lua::raise(L, "{}", usage));
        }
        const bool pet = lua_isstring(L, 2) != 0 && core::iequals(lua_tostring(L, 2), "pet");
        if (pet || book == nullptr || static_cast<std::size_t>(index) >= book->spells.size()) {
            return 0;
        }
        return book->spells[static_cast<std::size_t>(index)];
    }
    if (!nameAllowed || lua_isstring(L, 1) == 0) {
        return static_cast<std::uint32_t>(lua::raise(L, "{}", usage));
    }
    if (book == nullptr) {
        return 0;
    }
    // orig: 0x00540200 splits "Name(Rank N)", 0x0053B4E0 finds the last match (the highest rank without one).
    std::string_view text = lua_tostring(L, 1);
    std::string_view rank;
    if (const auto open = text.find('('); open != std::string_view::npos && text.ends_with(')')) {
        rank = text.substr(open + 1, text.size() - open - 2);
        text = text.substr(0, open);
    }
    std::uint32_t found = 0;
    for (const std::uint32_t id : book->spells) {
        const auto spell = world->spell(id);
        if (spell && core::iequals(spell->name, text) && (rank.empty() || core::iequals(spell->rank, rank))) {
            found = id;
        }
    }
    return found;
}

// GetNumSpellTabs() (orig: 0x0053B5C0) and GetSpellTabInfo(tab) (orig: 0x0053BE70): name, icon, offset, count,
// highest-rank offset and count; nil, nil, 0, 0, 0, 0 for a tab that does not exist.
int getNumSpellTabs(lua_State* L) {
    const GameWorld* world = worldOf(L);
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    lua_pushnumber(L, book != nullptr ? static_cast<double>(book->tabs.size()) : 0.0);
    return 1;
}
int getSpellTabInfo(lua_State* L) {
    const int index = intArg(L, 1, "Usage: GetSpellTabInfo(index)") - 1;
    const GameWorld* world = worldOf(L);
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    if (book == nullptr || index < 0 || static_cast<std::size_t>(index) >= book->tabs.size()) {
        lua_pushnil(L);
        lua_pushnil(L);
        for (int i = 0; i < 4; ++i) {
            lua_pushnumber(L, 0);
        }
        return 6;
    }
    std::size_t offset = 0;
    std::size_t highestOffset = 0;
    for (std::size_t i = 0; std::cmp_less(i, index); ++i) {
        offset += book->tabs[i].count;
        highestOffset += book->tabs[i].highestCount;
    }
    const auto& tab = book->tabs[static_cast<std::size_t>(index)];
    lua_pushlstring(L, tab.name.data(), tab.name.size());
    if (tab.icon.empty()) {
        lua_pushnil(L);
    } else {
        lua_pushlstring(L, tab.icon.data(), tab.icon.size());
    }
    lua_pushnumber(L, static_cast<double>(offset));
    lua_pushnumber(L, static_cast<double>(tab.count));
    lua_pushnumber(L, static_cast<double>(highestOffset));
    lua_pushnumber(L, static_cast<double>(tab.highestCount));
    return 6;
}

// GetKnownSlotFromHighestRankSlot(slot) (orig: 0x0053B650): the book index of the highest-rank list's spell, 0
// for none.
int getKnownSlotFromHighestRankSlot(lua_State* L) {
    const int slot = static_cast<int>(lua_tonumber(L, 1)) - 1;
    const GameWorld* world = worldOf(L);
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    std::size_t known = 0;
    if (book != nullptr && slot >= 0 && static_cast<std::size_t>(slot) < book->highest.size()) {
        const std::uint32_t id = book->highest[static_cast<std::size_t>(slot)];
        for (std::size_t i = 0; i < book->spells.size(); ++i) {
            if (book->spells[i] == id) {
                known = i + 1;
                break;
            }
        }
    }
    lua_pushnumber(L, static_cast<double>(known));
    return 1;
}

// GetSpellName(index, "bookType") (orig: 0x005407F0): name and rank, nil, nil for no spell.
int getSpellName(lua_State* L) {
    const auto spell = spellOf(L, spellArg(L, R"(Usage: GetSpellName(index, "bookType"))"));
    if (!spell) {
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }
    lua_pushlstring(L, spell->name.data(), spell->name.size());
    lua_pushlstring(L, spell->rank.data(), spell->rank.size());
    return 2;
}

// GetSpellTexture(index, "bookType") (orig: 0x00540D70 -> 0x0053DC20): the icon, nil for none.
int getSpellTexture(lua_State* L) {
    const auto spell = spellOf(L, spellArg(L, R"(Usage: GetSpellTexture(index, "bookType"))"));
    if (!spell || spell->icon.empty()) {
        return lua::returnNil(L);
    }
    lua_pushlstring(L, spell->icon.data(), spell->icon.size());
    return 1;
}

// GetSpellInfo(index, "bookType" | "name" | id) (orig: 0x00540A30): name, rank, icon, cost, isFunnel, powerType,
// castTime, minRange, maxRange. A bare number is a spell id here, as the client takes it when there is no book type.
int getSpellInfo(lua_State* L) {
    std::uint32_t id = 0;
    if (lua_isnumber(L, 1) != 0 && lua_gettop(L) == 1) {
        id = static_cast<std::uint32_t>(lua_tonumber(L, 1));
    } else {
        id = spellArg(L, R"(Usage: GetSpellInfo(index, "bookType") or GetSpellInfo("name") or GetSpellInfo(spellID))");
    }
    const auto spell = spellOf(L, id);
    if (!spell) {
        return 0;
    }
    lua_pushlstring(L, spell->name.data(), spell->name.size());
    lua_pushlstring(L, spell->rank.data(), spell->rank.size());
    if (spell->icon.empty()) {
        lua_pushnil(L);
    } else {
        lua_pushlstring(L, spell->icon.data(), spell->icon.size());
    }
    lua_pushnumber(L, spell->cost);
    lua::pushFlag(L, spell->funnel);
    lua_pushnumber(L, spell->powerType);
    lua_pushnumber(L, spell->castTime);
    lua_pushnumber(L, spell->minRange);
    lua_pushnumber(L, spell->maxRange);
    return 9;
}

// GetSpellCooldown(index, "bookType" | "name" | id) (orig: 0x00540E80 -> 0x00809000): start, duration, enable.
int getSpellCooldown(lua_State* L) {
    std::uint32_t id = 0;
    if (lua_isnumber(L, 1) != 0 && lua_gettop(L) == 1) {
        id = static_cast<std::uint32_t>(lua_tonumber(L, 1));
    } else {
        id = spellArg(L, R"(Usage: GetSpellCooldown(index, "bookType") or GetSpellCooldown("name"))");
    }
    const GameWorld* world = worldOf(L);
    const SpellCooldown cd = world != nullptr && id != 0 ? world->spellCooldown(id) : SpellCooldown{};
    lua_pushnumber(L, cd.start);
    lua_pushnumber(L, cd.duration);
    lua_pushnumber(L, cd.enabled ? 1 : 0);
    return 3;
}

// IsPassiveSpell (orig: 0x00541340, Attributes 0x40) and IsAttackSpell (orig: 0x00541420, Effect[0] 78): 1 or nil.
int isPassiveSpell(lua_State* L) {
    const auto spell = spellOf(L, spellArg(L, R"(Usage: IsPassiveSpell(index, "bookType"))"));
    lua::pushFlag(L, spell && spell->passive);
    return 1;
}
int isAttackSpell(lua_State* L) {
    const auto spell = spellOf(L, spellArg(L, R"(Usage: IsAttackSpell(index, "bookType"))"));
    lua::pushFlag(L, spell && spell->attack);
    return 1;
}

// PickupSpell(index, "bookType") (orig: 0x00541200 -> 0x0053BAF0): the spell goes on the cursor (the cursor is
// cleared first; picking up the spell already there just drops it).
int pickupSpell(lua_State* L) {
    const std::uint32_t id = spellArg(L, R"(Usage: PickupSpell(index, "bookType"))");
    auto& cursor = owner(L).environment.cursor;
    const bool same = id != 0 && cursor.action == id;
    cursor.item.reset();
    cursor.action = same ? 0 : id;
    if (id != 0) {
        fire(L, "CURSOR_UPDATE");
    }
    return 0;
}

// CastSpell(index, "bookType") (orig: 0x00541250 -> 0x0053BC40): with a spell on the cursor it is PickupSpell; else
// the cursor is cleared and the spell cast (Spell_C_CastSpellById). The pet's book sends a pet action (no pet yet).
int castSpell(lua_State* L) {
    const std::uint32_t id = spellArg(L, R"(Usage: CastSpell(index, "bookType"))");
    auto& cursor = owner(L).environment.cursor;
    if (cursor.action != 0 && (cursor.action & 0xFF000000) == 0) {
        return pickupSpell(L);
    }
    cursor.item.reset();
    cursor.action = 0;
    if (GameWorld* world = worldOf(L); world != nullptr && id != 0) {
        world->castSpell(id);
    }
    return 0;
}

// CastSpellByName("name"[, target]) (orig: 0x00540310) and CastSpellByID(id) (orig: 0x0053E060).
int castSpellByName(lua_State* L) {
    const std::uint32_t id = spellArg(L, R"(Usage: CastSpellByName("name"[, "target"]))");
    if (GameWorld* world = worldOf(L); world != nullptr && id != 0) {
        world->castSpell(id);
    }
    return 0;
}
int castSpellById(lua_State* L) {
    const int id = intArg(L, 1, R"(Usage: CastSpellByID(spellID[, "target"]))");
    if (GameWorld* world = worldOf(L); world != nullptr && id > 0) {
        world->castSpell(static_cast<std::uint32_t>(id));
    }
    return 0;
}

// SpellStopCasting() (orig: 0x00809EA0): true when a cast was stopped.
int spellStopCasting(lua_State* L) {
    GameWorld* world = worldOf(L);
    lua::pushFlag(L, world != nullptr && world->stopCasting());
    return 1;
}

// GetSpellAutocast(index, "bookType") (orig: 0x00541010): the player's spells have none: nil, nil.
int getSpellAutocast(lua_State* L) {
    spellArg(L, R"(Usage: GetSpellAutocast(index, "bookType"))");
    lua_pushnil(L);
    lua_pushnil(L);
    return 2;
}

// IsSelectedSpell(index, "bookType") (orig: 0x005412C0): the spell waiting for a target; never, until targeting
// spells come to the UI.
int isSelectedSpell(lua_State* L) {
    spellArg(L, R"(Usage: IsSelectedSpell(index, "bookType"))");
    return lua::returnNil(L);
}

// --- casting -------------------------------------------------------------------------------------------------

/// The cast or channel of the unit a casting function asks about; nullopt for none.
std::optional<UnitCastView> castArg(lua_State* L, const char* usage, bool channel) {
    if (lua_isstring(L, 1) == 0) {
        lua::raise(L, "{}", usage);
    }
    const GameWorld* world = worldOf(L);
    if (world == nullptr) {
        return std::nullopt;
    }
    const UnitToken unit = resolveUnit(*world, lua_tostring(L, 1));
    if (!unit.valid || unit.guid == kNoUnit) {
        return std::nullopt;
    }
    return channel ? world->channel(unit.guid) : world->cast(unit.guid);
}

// UnitCastingInfo("unit") (orig: 0x00611DF0): name, rank, text, icon, start ms, end ms, isTradeSkill, castID,
// notInterruptible; nothing without a cast. The text is the name (the client's OPEN_LOCK verbs are not done).
// UnitChannelInfo("unit") (orig: 0x00612090): the same without castID, for a channel that has not reached its end.
// Its text is the global CHANNELING when the argument is "player" (in any case; the token itself, not the unit
// behind it) and the spell lacks AttributesEx 0x20000000, else the name.
int pushCast(lua_State* L, const UnitCastView& cast, bool channel) {
    const auto spell = spellOf(L, cast.spellId);
    if (!spell) {
        return 0;
    }
    lua_pushlstring(L, spell->name.data(), spell->name.size());
    lua_pushlstring(L, spell->rank.data(), spell->rank.size());
    if (channel && !spell->channelNamed && core::iequals(lua_tostring(L, 1), "player")) {
        lua_getglobal(L, "CHANNELING"); // the client's localised global string (0x00819D40)
    } else {
        lua_pushlstring(L, spell->name.data(), spell->name.size());
    }
    if (spell->icon.empty()) {
        lua_pushnil(L);
    } else {
        lua_pushlstring(L, spell->icon.data(), spell->icon.size());
    }
    lua_pushnumber(L, std::floor(cast.start * 1000.0));
    lua_pushnumber(L, std::floor(cast.end * 1000.0));
    // Both flags are booleans (0x0084E4D0 is lua_pushboolean; the original answered false, false for our Evocation).
    lua_pushboolean(L, spell->tradeSkill ? 1 : 0);
    if (!channel) {
        lua_pushnumber(L, cast.castId);
    }
    lua_pushboolean(L, 0); // notInterruptible (0x0071AB20): not modelled, so never
    return channel ? 8 : 9;
}
int unitCastingInfo(lua_State* L) {
    const auto cast = castArg(L, R"(Usage: UnitCastingInfo("unit"))", false);
    return cast ? pushCast(L, *cast, false) : 0;
}
int unitChannelInfo(lua_State* L) {
    const auto cast = castArg(L, R"(Usage: UnitChannelInfo("unit"))", true);
    return cast ? pushCast(L, *cast, true) : 0;
}

// --- the cursor's action -------------------------------------------------------------------------------------

// CursorHasSpell() (orig: 0x00515140) and CursorHasMacro() (orig: 0x00515180).
int cursorHasSpell(lua_State* L) {
    const std::uint32_t action = owner(L).environment.cursor.action;
    lua::pushFlag(L, action != 0 && (action & 0xFF000000) == 0);
    return 1;
}
int cursorHasMacro(lua_State* L) {
    lua::pushFlag(L, (owner(L).environment.cursor.action & kTypeMask) == kMacro);
    return 1;
}

// --- the forms bar (docs/re/action-bar.md "The forms bar") ----------------------------------------------------

std::span<const std::uint32_t> formsOf(const GameWorld* world) {
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    return book != nullptr ? std::span(book->forms) : std::span<const std::uint32_t>{};
}

/// The 0-based form of a forms function's first argument, nullopt past the list; a non-number raises `usage`.
std::optional<std::size_t> formArg(lua_State* L, const char* usage) {
    const int index = intArg(L, 1, usage) - 1;
    if (index < 0 || std::cmp_greater_equal(index, formsOf(worldOf(L)).size())) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(index);
}

/// A flag argument as the client reads one (orig: 0x00815500): nil false, a boolean itself, a number truncated
/// non-zero, a string by its first letter (StringToBOOL, xmlTrue), anything else false.
bool flagArg(lua_State* L, int index) {
    switch (lua_type(L, index)) {
    case LUA_TBOOLEAN: return lua_toboolean(L, index) != 0;
    case LUA_TNUMBER: return std::trunc(lua_tonumber(L, index)) != 0.0;
    case LUA_TSTRING: {
        const std::string text = lua_tostring(L, index);
        return xmlTrue(&text);
    }
    default: return false;
    }
}

// GetNumShapeshiftForms() (orig: 0x0053C0B0): the list's count.
int getNumShapeshiftForms(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(formsOf(worldOf(L)).size()));
    return 1;
}

// GetShapeshiftFormInfo(index) (orig: 0x0053DE90): icon, name, isActive, isCastable; nothing past the list or
// without the player. The icon is the active one while the form is on and has one; castable is on, or usable with
// the power for it.
int getShapeshiftFormInfo(lua_State* L) {
    const auto index = formArg(L, "Usage: GetShapeshiftFormInfo(index)");
    const GameWorld* world = worldOf(L);
    if (!index || world->objects().find(world->player()) == nullptr) {
        return 0;
    }
    const auto spell = world->spell(formsOf(world)[*index]);
    if (!spell) {
        return 0;
    }
    const ShapeshiftFormState state = world->shapeshiftFormState(*index);
    const std::string& icon = state.active && !spell->activeIcon.empty() ? spell->activeIcon : spell->icon;
    if (icon.empty()) {
        lua_pushnil(L);
    } else {
        lua_pushlstring(L, icon.data(), icon.size());
    }
    lua_pushlstring(L, spell->name.data(), spell->name.size());
    lua::pushFlag(L, state.active);
    lua::pushFlag(L, state.active || (state.usable && !state.noPower));
    return 4;
}

// GetShapeshiftForm([flag]) (orig: 0x0053DE10 -> 0x0053D4B0): the last form that is on (1-based); else the count + 1
// while the player's form byte is set (a form the bar does not have); else 0. With a true argument, 0 unless the form
// byte is set.
int getShapeshiftForm(lua_State* L) {
    const GameWorld* world = worldOf(L);
    const auto* me = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (me == nullptr) {
        lua_pushnumber(L, 0);
        return 1;
    }
    const bool inForm = me->byte(net::uf::UNIT_FIELD_BYTES_2, 3) != 0;
    std::size_t form = 0;
    if (!flagArg(L, 1) || inForm) {
        const auto forms = formsOf(world);
        form = forms.size();
        while (form != 0 && !world->shapeshiftFormState(form - 1).active) {
            --form;
        }
        if (form == 0 && inForm) {
            form = forms.size() + 1;
        }
    }
    lua_pushnumber(L, static_cast<double>(form));
    return 1;
}

// CastShapeshiftForm(index) (orig: 0x0053C0F0): casts the form's spell (Spell_C_CastSpellById) when it is in the list.
int castShapeshiftForm(lua_State* L) {
    const auto index = formArg(L, "Usage: CastShapeshiftForm(index)");
    if (GameWorld* world = worldOf(L); index && world != nullptr) {
        world->castSpell(formsOf(world)[*index]);
    }
    return 0;
}

// GetShapeshiftFormCooldown(index) (orig: 0x0053C180): start, duration, enable as GetSpellCooldown's; 0, 0, 1 past
// the list.
int getShapeshiftFormCooldown(lua_State* L) {
    const auto index = formArg(L, "Usage: GetShapeshiftFormCooldown(index)");
    SpellCooldown cd;
    if (const GameWorld* world = worldOf(L); index && world != nullptr) {
        cd = world->spellCooldown(formsOf(world)[*index]);
    }
    lua_pushnumber(L, cd.start);
    lua_pushnumber(L, cd.duration);
    lua_pushnumber(L, cd.enabled ? 1 : 0);
    return 3;
}

constexpr auto kActionGlobals = std::to_array<luaL_Reg>({
    {.name = "HasAction", .func = hasAction},
    {.name = "GetActionInfo", .func = getActionInfo},
    {.name = "GetActionTexture", .func = getActionTexture},
    {.name = "GetActionCount", .func = getActionCount},
    {.name = "GetActionCooldown", .func = getActionCooldown},
    {.name = "IsUsableAction", .func = isUsableAction},
    {.name = "ActionHasRange", .func = actionHasRange},
    {.name = "IsActionInRange", .func = isActionInRange},
    {.name = "IsAttackAction", .func = isAttackAction},
    {.name = "IsCurrentAction", .func = isCurrentAction},
    {.name = "IsAutoRepeatAction", .func = isAutoRepeatAction},
    {.name = "UseAction", .func = useAction},
    {.name = "PickupAction", .func = pickupAction},
    {.name = "PlaceAction", .func = placeAction},
    {.name = "GetActionBarPage", .func = getActionBarPage},
    {.name = "ChangeActionBarPage", .func = changeActionBarPage},
    {.name = "GetBonusBarOffset", .func = getBonusBarOffset},
    {.name = "GetNumShapeshiftForms", .func = getNumShapeshiftForms},
    {.name = "GetShapeshiftFormInfo", .func = getShapeshiftFormInfo},
    {.name = "GetShapeshiftForm", .func = getShapeshiftForm},
    {.name = "CastShapeshiftForm", .func = castShapeshiftForm},
    {.name = "GetShapeshiftFormCooldown", .func = getShapeshiftFormCooldown},
    {.name = "GetNumSpellTabs", .func = getNumSpellTabs},
    {.name = "GetSpellTabInfo", .func = getSpellTabInfo},
    {.name = "GetKnownSlotFromHighestRankSlot", .func = getKnownSlotFromHighestRankSlot},
    {.name = "GetSpellName", .func = getSpellName},
    {.name = "GetSpellTexture", .func = getSpellTexture},
    {.name = "GetSpellInfo", .func = getSpellInfo},
    {.name = "GetSpellCooldown", .func = getSpellCooldown},
    {.name = "IsPassiveSpell", .func = isPassiveSpell},
    {.name = "IsAttackSpell", .func = isAttackSpell},
    {.name = "PickupSpell", .func = pickupSpell},
    {.name = "CastSpell", .func = castSpell},
    {.name = "CastSpellByName", .func = castSpellByName},
    {.name = "CastSpellByID", .func = castSpellById},
    {.name = "SpellStopCasting", .func = spellStopCasting},
    {.name = "GetSpellAutocast", .func = getSpellAutocast},
    {.name = "IsSelectedSpell", .func = isSelectedSpell},
    {.name = "UpdateSpells", .func = lua::accept}, // orig: 0x0053DD10, asks for nothing we keep
    {.name = "UnitCastingInfo", .func = unitCastingInfo},
    {.name = "UnitChannelInfo", .func = unitChannelInfo},
    {.name = "CursorHasSpell", .func = cursorHasSpell},
    {.name = "CursorHasMacro", .func = cursorHasMacro},
});

} // namespace

void FrameScript::registerActionApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kActionGlobals); }

} // namespace ow::ui
