/// @file action_api.cpp
/// The action bar, spellbook and casting functions (T-0328): what ActionButton.lua, SpellBookFrame.lua and
/// CastingBarFrame.lua ask, answered through ui::GameWorld's spells and action bars (game_world.hpp). The client's
/// tables: actions 0x00ACF9E0, spells 0x00ACCCE0. docs/re/action-bar.md "The Lua API".

#include "lua_helpers.hpp"

#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/inventory.hpp"
#include "ow/net/query.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/inventory.hpp"
#include "ow/ui/macro_resolve.hpp"
#include "ow/ui/xml.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ow::ui {

namespace {

namespace uf = net::uf;

using lua::owner;

constexpr std::size_t kSlots = 144;        // the action slots (0x90)
constexpr std::size_t kPossessFirst = 120; // slots 120..131, the possess bar, which PlaceAction leaves alone
constexpr std::size_t kPossessLast = 131;

/// The equipment set an action slot of type 0x20 names (orig: 0x005A7950 -> 0x005AE5C0); null for none or a set gone.
const net::EquipmentSetRecord* slotSet(const GameWorld* world, std::uint32_t action) {
    if (world == nullptr || action == 0 || !net::isEquipmentSetAction(action)) {
        return nullptr;
    }
    const auto sets = world->equipmentSets();
    const auto it = std::ranges::find(sets, net::equipmentSetIndex(action), &net::EquipmentSetRecord::index);
    return it != sets.end() ? &*it : nullptr;
}

/// The 0-based slot of an action function's first argument; nullopt outside 0..143 (every helper the client
/// calls returns its "nothing" there).
std::optional<std::size_t> slotArg(lua_State* L, const char* usage) {
    const int slot = lua::slotArg(L, 1, usage);
    if (slot < 0 || std::cmp_greater_equal(slot, kSlots)) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(slot);
}

/// What slot `slot` holds; 0 without a world.
std::uint32_t actionAt(lua_State* L, std::size_t slot) {
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr ? world->action(slot) : 0;
}

/// The spell a slot holds (its type byte 0), else 0. A macro's spell is not looked into yet.
std::uint32_t spellAt(std::uint32_t action) { return net::isSpellAction(action) ? action : 0; }

std::optional<SpellView> spellOf(lua_State* L, std::uint32_t id) {
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr && id != 0 ? world->spell(id) : std::nullopt;
}

ActionState stateAt(lua_State* L, std::size_t slot) {
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr && actionAt(L, slot) != 0 ? world->actionState(slot) : ActionState{};
}

// --- action slots -----------------------------------------------------------------------------------------

// HasAction(slot) (orig: 0x005A8220 -> 0x005A8160): 1 when the slot holds anything.
int hasAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: HasAction(slot)");
    lua::pushFlag(L, slot && actionAt(L, *slot) != 0);
    return 1;
}

// GetActionInfo(slot) (orig: 0x005A8F10): "spell", spellbook index, "spell", id; a companion's spell "companion", its
// index in its list + 1 (0x0053D990; 0 for one not in it), "CRITTER"/"MOUNT"/"UNKNOWN" (0x0053B410), id; "item",
// id; "macro" and the macro's index in the client's list + 1 (0x00564AB0; 0 for one we don't have); "equipmentset"
// and the set's name (nothing for a set gone). Nothing for an empty slot.
int getActionInfo(lua_State* L) {
    const auto slot = slotArg(L, "Usage: GetActionInfo(slot)");
    const std::uint32_t action = slot ? actionAt(L, *slot) : 0;
    if (action == 0) {
        return 0;
    }
    if (net::isMacroAction(action)) {
        const auto macro = lua::worldOf(L)->macro(net::macroRecordId(action));
        lua_pushstring(L, "macro");
        lua_pushnumber(L, macro ? static_cast<double>(macro->index + 1) : 0.0);
        return 2;
    }
    if (net::isEquipmentSetAction(action)) {
        const auto* set = slotSet(lua::worldOf(L), action);
        if (set == nullptr) {
            return 0;
        }
        lua_pushstring(L, "equipmentset");
        lua::pushString(L, set->name);
        return 2;
    }
    if (net::isItemAction(action)) {
        lua_pushstring(L, "item");
        lua_pushnumber(L, net::actionId(action));
        return 2;
    }
    if (lua::pushCompanion(L, action)) {
        lua_pushnumber(L, action);
        return 4;
    }
    lua_pushstring(L, "spell");
    std::size_t index = 0;
    if (const SpellBook* book = lua::worldOf(L)->spellBook()) {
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

// The icons' directory and an icon in it (orig: FUN_00634910(3) and "%s%s%s" with a backslash between).
std::string iconPath(std::string_view name) { return "Interface\\Icons\\" + std::string(name); }

/// An item entry's icon (orig: 0x0070AA00 -> 0x0070A910): Item.dbc's DisplayInfoId's inventory icon, or
/// INV_Misc_QuestionMark without one. The client takes ItemDisplayInfo's second icon when the visual level is low and
/// it has one; ours always the first.
std::string itemEntryIcon(const GameWorld& world, std::uint32_t entry) {
    const std::uint32_t display = itemKind(world, entry).displayId;
    const std::string name = display != 0 ? world.itemIcon(display) : std::string();
    return iconPath(name.empty() ? std::string_view("INV_Misc_QuestionMark") : std::string_view(name));
}

/// The item entry in the player's inventory slot, 0 for none.
std::uint32_t wornEntry(const GameWorld& world, std::uint8_t slot) {
    const auto* item = itemAt(world, ItemPlace{.bag = net::kPlayerBag, .slot = slot});
    return item != nullptr ? item->u32(uf::OBJECT_FIELD_ENTRY) : 0;
}

/// A SpellIcon's texture, empty for none.
std::string spellIconPath(const GameWorld& world, std::uint32_t id) {
    const db::Database* db = world.database();
    const auto icons = db != nullptr && id != 0 ? db->table<db::schema::SpellIcon>() : std::unexpected(std::string());
    const auto row = icons ? icons->get().find(id) : std::nullopt;
    return row ? std::string(row->getString(db::schema::SpellIcon::kTextureFilename)) : std::string();
}

constexpr std::uint8_t kMainHand = 15;
constexpr std::uint8_t kRanged = 17;
constexpr std::uint32_t kWeaponClass = 2;
constexpr std::uint32_t kThrownSubClass = 16;

/// Auto Attack's icon (orig: 0x005A84D0): the form's attack icon (SpellShapeshiftForm, Cat and Bear), else the main
/// hand weapon's, else Spell-Reset (also while disarmed of a weapon: 0x00718FC0, UNIT_FLAG_DISARMED and a weapon in
/// the hand). Nothing without the player. The client skips the form while its player +0x9F4 is set (not known).
std::optional<std::string> attackIcon(const GameWorld& world) {
    const auto* player = world.objects().find(world.player());
    if (player == nullptr) {
        return std::nullopt;
    }
    if (const std::uint8_t form = player->byte(uf::UNIT_FIELD_BYTES_2, 3); form != 0) {
        const db::Database* db = world.database();
        const auto forms =
            db != nullptr ? db->table<db::schema::SpellShapeshiftForm>() : std::unexpected(std::string());
        const auto row = forms ? forms->get().find(form) : std::nullopt;
        if (row) {
            if (std::string icon = spellIconPath(world, row->getUInt32(db::schema::SpellShapeshiftForm::kAttackIcon));
                !icon.empty()) {
                return icon;
            }
        }
    }
    const std::uint32_t weapon = wornEntry(world, kMainHand);
    const bool disarmed = (player->u32(uf::UNIT_FIELD_FLAGS) & net::unit_flag::Disarmed) != 0 && weapon != 0 &&
                          itemKind(world, weapon).itemClass == kWeaponClass;
    if (!disarmed && weapon != 0) {
        return itemEntryIcon(world, weapon);
    }
    return std::string("Interface\\Buttons\\Spell-Reset");
}

/// Auto Shot's or Shoot's icon (orig: 0x005A85E0): the ranged slot's weapon's, unless it is thrown or the player is
/// disarmed of it (UNIT_FLAG2_DISARM_RANGED 0x400); nothing otherwise.
std::optional<std::string> rangedIcon(const GameWorld& world) {
    const auto* player = world.objects().find(world.player());
    if (player == nullptr || (player->u32(uf::UNIT_FIELD_FLAGS_2) & net::unit_flag2::DisarmRanged) != 0) {
        return std::nullopt;
    }
    const std::uint32_t weapon = wornEntry(world, kRanged);
    if (weapon == 0 || itemKind(world, weapon).subClass == kThrownSubClass) {
        return std::nullopt;
    }
    return itemEntryIcon(world, weapon);
}

/// A spell's icon as GetSpellTexture and GetActionTexture show it (orig: 0x0053DC20, 0x005A97F0): Auto Attack's from
/// the weapon or form, a ranged auto-repeat's from the ranged weapon when there is one, else its SpellIcon.
std::optional<std::string> shownIcon(const GameWorld* world, const SpellView& spell) {
    if (world != nullptr && spell.attack) {
        return attackIcon(*world);
    }
    if (world != nullptr && spell.autoShot) {
        if (auto icon = rangedIcon(*world)) {
            return icon;
        }
    }
    return spell.icon.empty() ? std::nullopt : std::optional<std::string>(spell.icon);
}

int pushIcon(lua_State* L, const std::optional<std::string>& icon) {
    if (!icon || icon->empty()) {
        return lua::returnNil(L);
    }
    lua_pushlstring(L, icon->data(), icon->size());
    return 1;
}

// --- macros (T-0433; docs/re/action-bar.md "A macro's spell and item") -------------------------------------------

/// A spell in the player's book by name (orig: 0x00540200): a leading '!' dropped, the text as a name (0x0053F5E0:
/// the last match, the highest rank), then the text before its first '(' with the rank up to the ')' after it.
/// 0 for none. The client also looks in the pet's book (the record's +0x56C): no pet spells are kept.
std::uint32_t bookSpellByName(const GameWorld& world, std::string_view text) {
    const SpellBook* book = world.spellBook();
    if (text.starts_with('!')) {
        text.remove_prefix(1);
    }
    if (book == nullptr || text.empty()) {
        return 0;
    }
    const auto find = [&](std::string_view name, std::string_view rank) {
        std::uint32_t found = 0;
        for (const std::uint32_t id : book->spells) {
            const auto spell = world.spell(id);
            if (spell && core::iequals(spell->name, name) && (rank.empty() || core::iequals(spell->rank, rank))) {
                found = id;
            }
        }
        return found;
    };
    if (const std::uint32_t id = find(text, {}); id != 0) {
        return id;
    }
    const auto open = text.find('(');
    if (open == std::string_view::npos) {
        return 0;
    }
    std::string_view rank = text.substr(open + 1);
    rank = rank.substr(0, rank.find(')'));
    return find(text.substr(0, open), rank);
}

/// The command a macro line's "/word" is (orig: the table 0x00ACE300): SLASH_<name>1..9 as the globals have them,
/// up to the first missing or empty one, compared without case.
std::optional<macro::Command> macroCommand(lua_State* L, std::string_view word) {
    struct Entry {
        const char* name;
        macro::Command command;
    };
    static constexpr std::array<Entry, 7> kTable{
        {
            {.name = "SLASH_CAST", .command = macro::Command::Cast},
            {.name = "SLASH_CASTRANDOM", .command = macro::Command::Random},
            {.name = "SLASH_CASTSEQUENCE", .command = macro::Command::Sequence},
            {.name = "SLASH_USE", .command = macro::Command::Cast},
            {.name = "SLASH_USERANDOM", .command = macro::Command::Random},
            {.name = "SLASH_EQUIP", .command = macro::Command::Equip},
            {.name = "SLASH_EQUIP_TO_SLOT", .command = macro::Command::EquipSlot},
        },
    };
    constexpr int kMaxIndex = 9;
    for (const Entry& entry : kTable) {
        for (int i = 1; i <= kMaxIndex; ++i) {
            const std::string global = std::format("{}{}", entry.name, i);
            lua_getfield(L, LUA_GLOBALSINDEX, global.c_str());
            std::size_t size = 0;
            const char* text = lua_tolstring(L, -1, &size);
            const std::string value = text != nullptr ? std::string(text, size) : std::string();
            lua_pop(L, 1);
            if (value.empty()) {
                break;
            }
            if (core::iequals(value, word)) {
                return entry.command;
            }
        }
    }
    return std::nullopt;
}

/// QueryCastSequence(sequence) as 0x00564900 calls it: three results, the second's text, else the third's;
/// nothing when it fails or gives neither.
std::optional<std::string> queryCastSequence(lua_State* L, std::string_view sequence) {
    constexpr int kResults = 3;
    lua_getfield(L, LUA_GLOBALSINDEX, "QueryCastSequence");
    lua_pushlstring(L, sequence.data(), sequence.size());
    if (lua_pcall(L, 1, kResults, 0) != 0) {
        lua_pop(L, 1);
        return std::nullopt;
    }
    std::optional<std::string> step;
    for (const int index : {-2, -1}) {
        std::size_t size = 0;
        if (const char* text = lua_tolstring(L, index, &size); text != nullptr) {
            step = std::string(text, size);
            break;
        }
    }
    lua_pop(L, kResults);
    return step;
}

/// The "combat" condition (0x005EF710): the player's or its pet's UNIT_FIELD_FLAGS 0x80000. The client asks
/// PetInfo_GetPetGuid; ours takes the player's charm else summon guid (as stat_api.cpp's petInfo does). An argument
/// after ':' is the numeric value the function's result is compared with (0x005EEB00).
std::optional<bool> combatFact(const GameWorld& world, std::span<const std::string_view> arguments) {
    constexpr std::uint32_t kInCombat = net::unit_flag::InCombat;
    const auto* self = world.objects().find(world.player());
    if (self == nullptr) {
        return false;
    }
    bool combat = (self->u32(uf::UNIT_FIELD_FLAGS) & kInCombat) != 0;
    if (!combat) {
        const std::uint64_t pet = self->u64(uf::UNIT_FIELD_CHARM);
        const auto* petObject = world.objects().find(pet != 0 ? pet : self->u64(uf::UNIT_FIELD_SUMMON));
        combat = petObject != nullptr && (petObject->u32(uf::UNIT_FIELD_FLAGS) & kInCombat) != 0;
    }
    if (arguments.empty()) {
        return combat;
    }
    return (combat ? 1 : 0) == macro::numericArgument(arguments);
}

/// What a macro names (orig: 0x005650C0 over the lines 0x00565C40 keeps), worked out each time it is asked for: the
/// client keeps the answer in the record and works it out again when the lines change, on its events (0x00566160,
/// 0x00566660, 0x005AA5C0, 0x005AAB90) and, for a dynamic macro, each time the icon is asked for.
macro::Target macroTarget(lua_State* L, const GameWorld& world, const MacroView& view) {
    const macro::Parsed parsed = macro::parse(view.body, [L](std::string_view word) { return macroCommand(L, word); });
    // 0x005F0040/0x005EF5C0's table: only the facts we can read from the world are answered; every other condition
    // stays Unknown until its source is implemented (T-0437).
    const macro::ConditionFacts facts = [&world](macro::Condition condition, std::string_view,
                                                 std::span<const std::string_view> arguments) -> std::optional<bool> {
        return condition == macro::Condition::Combat ? combatFact(world, arguments) : std::nullopt;
    };
    const macro::Lookups lookups{
        .test = macro::conditionTest(facts),
        .castSequence = [L](std::string_view sequence) { return queryCastSequence(L, sequence); },
        .itemByName = [&world](std::string_view name) { return itemByName(world, name); },
        .spellByName = [&world](std::string_view name) { return bookSpellByName(world, name); },
        .entryAt = [&world](int bag, int slot) -> std::optional<std::uint32_t> {
            std::optional<ItemPlace> place;
            if (bag == 0) {
                place = ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)};
            } else {
                place = containerPlace(world, bag, slot);
            }
            if (!place) {
                return std::nullopt;
            }
            const auto* item = itemAt(world, *place);
            return item != nullptr ? item->u32(uf::OBJECT_FIELD_ENTRY) : 0;
        },
    };
    return macro::resolve(parsed, lookups);
}

/// The macro a slot holds, nullopt for another action or a macro that is gone (orig: 0x005A7A40, Macro_IndexOfId).
std::optional<MacroView> slotMacro(lua_State* L, std::uint32_t action) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr || action == 0 || !net::isMacroAction(action)) {
        return std::nullopt;
    }
    return world->macro(net::macroRecordId(action));
}

/// A macro's icon (orig: Macro_GetIcon 0x00566AC0): its own, unless that is INV_Misc_QuestionMark (compared with the
/// case); then its item's (the cached record's display, ItemDisplay_InventoryIcon's question mark without one), or
/// its spell's SpellIcon - the ActiveIconID's while the player has a cancelable aura of the spell - and the question
/// mark when it names neither (or a spell without an icon).
std::string macroIcon(lua_State* L, const GameWorld& world, const MacroView& view) {
    constexpr std::string_view kQuestionMark = "INV_Misc_QuestionMark";
    if (view.icon != kQuestionMark) {
        return iconPath(view.icon);
    }
    const macro::Target target = macroTarget(L, world, view);
    if (target.item != 0) {
        const net::ItemStats* stats = world.cachedItem(target.item);
        const std::string name = stats != nullptr ? world.itemIcon(stats->displayId) : std::string();
        return iconPath(name.empty() ? kQuestionMark : std::string_view(name));
    }
    if (const auto spell = target.spell != 0 ? world.spell(target.spell) : std::nullopt) {
        const bool active = !spell->activeIcon.empty() && world.hasCancelableAura(world.player(), spell->id);
        const std::string& icon = active ? spell->activeIcon : spell->icon;
        if (!icon.empty()) {
            return icon;
        }
    }
    return iconPath(kQuestionMark);
}

// GetActionTexture(slot) (orig: 0x005A9B30 -> 0x005A97F0): the spell's icon (shownIcon), the item's (Item.dbc's
// display, INV_Misc_QuestionMark without one), the macro's; an equipment set's "Interface\Icons\" + its icon, ""
// for a set gone or without an icon (0x005AE6B0); nil for none. The possess bar's pet actions are not kept.
int getActionTexture(lua_State* L) {
    const auto slot = slotArg(L, "Usage: GetActionTexture(slot)");
    const std::uint32_t action = slot ? actionAt(L, *slot) : 0;
    const GameWorld* world = lua::worldOf(L);
    if (const auto spell = spellOf(L, spellAt(action))) {
        return pushIcon(L, shownIcon(world, *spell));
    }
    if (world != nullptr && net::isItemAction(action)) {
        return pushIcon(L, itemEntryIcon(*world, net::actionId(action)));
    }
    if (const auto macro = slotMacro(L, action)) {
        return pushIcon(L, macroIcon(L, *world, *macro));
    }
    if (action != 0 && net::isEquipmentSetAction(action)) {
        const auto* set = slotSet(world, action);
        lua::pushString(L, set != nullptr && !set->icon.empty() ? iconPath(set->icon) : std::string());
        return 1;
    }
    return lua::returnNil(L);
}

// --- the item slots (0x005A88B0, 0x005A9360, 0x005A8470) --------------------------------------------------------

/// The item a slot holds (orig: 0x005A8070): an item action's entry, the item a macro names (0x005A7A40,
/// 0x005A7A90: the record's +0x568); 0 for the rest.
std::uint32_t slotItem(lua_State* L, std::size_t slot) {
    const std::uint32_t action = actionAt(L, slot);
    if (const auto macro = slotMacro(L, action)) {
        return macroTarget(L, *lua::worldOf(L), *macro).item;
    }
    return net::itemActionEntry(action);
}

/// An item's use-spell charges as the record has them (orig: 0x00706BF0, the first spell with an id and trigger 0;
/// Item_GetUseSpellRecordCharges 0x00706F40 for a worn copy, whose use-spell enchantment is not read here). Also the
/// index of that spell, for the copy's ITEM_FIELD_SPELL_CHARGES.
struct RecordCharges {
    std::int32_t charges = 0;
    std::optional<std::size_t> index;
};
RecordCharges recordCharges(const net::ItemStats* stats) {
    if (stats != nullptr) {
        for (std::size_t i = 0; i < stats->spells.size(); ++i) {
            if (stats->spells[i].id != 0 && stats->spells[i].trigger == 0) {
                return {.charges = stats->spells[i].charges, .index = i};
            }
        }
    }
    return {};
}

/// Whether `item` has use-spell charges left (orig: Item_GetUseSpellCharges, 0x007546F0's 0x20 filter).
bool hasChargesLeft(const object::Object& item, const RecordCharges& record) {
    return record.index && item.u32(static_cast<std::uint16_t>(net::uf::ITEM_FIELD_SPELL_CHARGES + *record.index)) != 0;
}

/// The first copy of `entry` in the worn slots (0..18) that `accept` takes; null for none (orig: 0x00754A20 with
/// flags 0x81, or 0xA1 for one with charges left).
template <typename Accept> const object::Object* wornCopy(const GameWorld& world, std::uint32_t entry, Accept accept) {
    for (int slot = 0; slot < invslot::kEquipEnd; ++slot) {
        const auto* item = itemAt(world, {.bag = 255, .slot = static_cast<std::uint8_t>(slot)});
        if (item != nullptr && item->u32(net::uf::OBJECT_FIELD_ENTRY) == entry && accept(*item)) {
            return item;
        }
    }
    return nullptr;
}

/// Whether the player carries a copy of `entry` with charges left: worn, in the backpack or the bags (orig:
/// 0x00754A20 with flags 0x20, every slot group; the bank and the keyring are not kept, so not walked).
// orig: Inventory_FindByEntry with flags 0x20 and no group bits walks the groups 0x247 (0x00753A50): worn 0..18, the
// bag slots 19..22 and what they hold, the backpack 23..38, the keyring 86..117 and the currency tokens 118..149 -
// not the bank (group 8).
bool carriesCharged(const GameWorld& world, std::uint32_t entry, const RecordCharges& record) {
    const auto charged = [&](const object::Object& item) { return hasChargesLeft(item, record); };
    if (wornCopy(world, entry, charged) != nullptr) {
        return true;
    }
    for (int slot = invslot::kKeyring; slot < invslot::kCount; ++slot) {
        const auto* item = itemAt(world, ItemPlace{.bag = net::kPlayerBag, .slot = static_cast<std::uint8_t>(slot)});
        if (item != nullptr && item->u32(net::uf::OBJECT_FIELD_ENTRY) == entry && charged(*item)) {
            return true;
        }
    }
    for (int bag = 0; bag <= 4; ++bag) {
        for (int slot = 0, size = containerSize(world, bag); slot < size; ++slot) {
            const auto place = containerPlace(world, bag, slot);
            const auto* item = place ? itemAt(world, *place) : nullptr;
            if (item != nullptr && item->u32(net::uf::OBJECT_FIELD_ENTRY) == entry && charged(*item)) {
                return true;
            }
        }
    }
    return false;
}

/// Item.dbc's InventoryType of `entry`, 0 without the row (orig: the table 0x00AD3D6C, record +0x18).
std::uint32_t dbcInventoryType(const GameWorld& world, std::uint32_t entry) {
    const db::Database* db = world.database();
    if (db == nullptr) {
        return 0;
    }
    const auto table = db->table<db::schema::Item>();
    const auto row = table ? table->get().find(entry) : std::nullopt;
    return row ? row->getUInt32(db::schema::Item::kInventoryType) : 0;
}

// IsEquippedAction(slot) (orig: 0x005A8BC0 -> 0x005A88B0): 1 when the slot's item is one to wear (Item.dbc
// InventoryType) and the player wears it. An item with charges (neither 0 nor -1) counts only as the copy with charges
// left, or, when no copy anywhere has any, the worn one.
int isEquippedAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsEquippedAction(slot)");
    const GameWorld* world = lua::worldOf(L);
    const std::uint32_t entry = slot && world != nullptr ? slotItem(L, *slot) : 0;
    if (entry == 0 || world->objects().find(world->player()) == nullptr || dbcInventoryType(*world, entry) == 0) {
        return lua::returnNil(L);
    }
    const RecordCharges record = recordCharges(world->cachedItem(entry));
    const auto any = [](const object::Object&) { return true; };
    bool equipped = false;
    if (record.charges == 0 || record.charges == -1) {
        equipped = wornCopy(*world, entry, any) != nullptr;
    } else {
        const auto charged = [&](const object::Object& item) { return hasChargesLeft(item, record); };
        equipped = wornCopy(*world, entry, charged) != nullptr ||
                   (!carriesCharged(*world, entry, record) && wornCopy(*world, entry, any) != nullptr);
    }
    lua::pushFlag(L, equipped);
    return 1;
}

// IsConsumableAction(slot) (orig: 0x005A9C80 -> 0x005A9360): 1 for an item the cache has that is ammunition or
// thrown (InventoryType 24, 25: record +0x28) or whose charges are negative (used up with the item), and for a slot
// whose spell (a spell action's; an item's use spell, 0x005A89B0) uses reagents.
int isConsumableAction(lua_State* L) {
    constexpr std::uint32_t kAmmo = 24;
    constexpr std::uint32_t kThrown = 25;
    const auto slot = slotArg(L, "Usage: IsConsumableAction(slot)");
    const GameWorld* world = lua::worldOf(L);
    if (!slot || world == nullptr) {
        return lua::returnNil(L);
    }
    const std::uint32_t entry = slotItem(L, *slot);
    const net::ItemStats* stats = entry != 0 ? world->cachedItem(entry) : nullptr;
    if (stats != nullptr &&
        (stats->inventoryType == kAmmo || stats->inventoryType == kThrown || recordCharges(stats).charges < 0)) {
        lua::pushFlag(L, true);
        return 1;
    }
    std::uint32_t spell = spellAt(actionAt(L, *slot));
    if (entry != 0 && stats != nullptr) {
        const auto index = recordCharges(stats).index;
        spell = index ? stats->spells.at(*index).id : 0;
    }
    const auto view = spellOf(L, spell);
    lua::pushFlag(L, view && view->reagents);
    return 1;
}

// IsStackableAction(slot) (orig: 0x005A8720 -> 0x005A8470): 1 for an item the cache has that stacks past one
// (record +0x5C).
int isStackableAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsStackableAction(slot)");
    const GameWorld* world = lua::worldOf(L);
    const std::uint32_t entry = slot && world != nullptr ? slotItem(L, *slot) : 0;
    const net::ItemStats* stats = entry != 0 ? world->cachedItem(entry) : nullptr;
    lua::pushFlag(L, stats != nullptr && stats->stackable > 1);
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

// The spell an action casts (orig: Action_GetSpell 0x005A8C30): a spell action's own; an item's use spell (the record's
// first with charges, 0x005A89B0); a macro's (0x005A89F0): the spell it names (0xFFFFFFFF when its line names nothing
// there is, as the record keeps it), or its item's use spell.
std::uint32_t actionSpell(lua_State* L, std::size_t slot) {
    const std::uint32_t action = actionAt(L, slot);
    const GameWorld* world = lua::worldOf(L);
    std::uint32_t entry = 0;
    if (const auto macro = slotMacro(L, action)) {
        const macro::Target target = macroTarget(L, *world, *macro);
        if (target.item == 0) {
            return target.spell;
        }
        entry = target.item;
    } else if (const std::uint32_t spell = spellAt(action); spell != 0) {
        return spell;
    } else {
        entry = slotItem(L, slot);
    }
    const net::ItemStats* stats = world != nullptr && entry != 0 ? world->cachedItem(entry) : nullptr;
    const auto index = stats != nullptr ? recordCharges(stats).index : std::nullopt;
    return index ? stats->spells.at(*index).id : 0;
}

// IsActionInRange(slot[, unit]) (orig: 0x005A9D50 -> 0x005A94C0): nil when there is nothing to be in range of,
// else 1 or 0. Without a unit (or with a token that is no unit) it asks about the target, as the slot's state has it;
// with one, Spell_C_CheckTargetAndRange about that unit for the action's spell (an item's use spell too).
int isActionInRange(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsActionInRange(slot)");
    const GameWorld* world = lua::worldOf(L);
    if (!slot) {
        return lua::returnNil(L);
    }
    const std::uint64_t unit =
        world != nullptr && lua_isstring(L, 2) != 0 ? resolveUnit(*world, lua_tostring(L, 2)).guid : 0;
    const std::optional<bool> inRange =
        unit != 0 ? world->spellInRange(actionSpell(L, *slot), unit) : stateAt(L, *slot).inRange;
    if (!inRange) {
        return lua::returnNil(L);
    }
    lua_pushnumber(L, *inRange ? 1 : 0);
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
// IsAutoRepeatAction: the slot's spell (Action_GetSpell, not a pet's) is the one we are shooting or the one the
// auto-ranged-combat switch waits to shoot (0x005A9470).
int isAutoRepeatAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: IsAutorepeatAction(slot)");
    const GameWorld* world = lua::worldOf(L);
    const std::uint32_t spell = slot && world != nullptr ? actionSpell(L, *slot) : 0;
    lua::pushFlag(L, spell != 0 && (spell == world->autoRepeatSpell() || spell == world->autoRangedPending()));
    return 1;
}

// UseAction(slot[, unit][, button]) (orig: 0x005AC000 -> ActionBar_UseAction 0x005ABBC0). The unit is resolved
// as the client does (a token that is no token does nothing); the cast goes at the world's target.
int useAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: UseAction(slot, [, target] [, button])");
    GameWorld* world = lua::worldOf(L);
    if (!slot || world == nullptr) {
        return 0;
    }
    if (lua_isstring(L, 2) != 0 && !resolveUnit(*world, lua_tostring(L, 2)).valid) {
        return 0;
    }
    // orig: an equipment set's slot fires WEAR_EQUIPMENT_SET with its name (0x005AE660); EquipmentManager.lua uses it.
    if (const std::uint32_t action = world->action(*slot); action != 0 && net::isEquipmentSetAction(action)) {
        if (const auto* set = slotSet(world, action)) {
            owner(L).fireEvent("WEAR_EQUIPMENT_SET", std::array{EventArg(set->name)});
        }
        return 0;
    }
    world->useAction(*slot);
    return 0;
}

/// Puts `action` in slot `slot` and whatever was there on the cursor (orig: 0x005AAE80 sets it and tells the server;
/// 0x00520960/0x00520BE0 put a spell or macro on the cursor, 0x00520DC0 an equipment set: only one still kept).
void swapIntoSlot(lua_State* L, std::size_t slot, std::uint32_t action) {
    GameWorld* world = lua::worldOf(L);
    auto& cursor = owner(L).environment().cursor;
    const std::uint32_t old = world->action(slot);
    world->setAction(slot, action);
    cursor.action = old != 0 && net::isEquipmentSetAction(old) && slotSet(world, old) == nullptr ? 0 : old;
    lua::fireEvent(L, "CURSOR_UPDATE"); // ACTIONBAR_SLOT_CHANGED comes from ActionWatch, which sees the slot change
}

// PlaceAction with an item on the cursor (orig: 0x005AB120's item branch): the slot gets the item's action (0x80000000
// | entry), its old action goes onto the cursor and the item back where it was. Nothing for an item without an Item.dbc
// row, or that has no use spell (the cache's first ON_USE one, 0x00706B90) and is not worn (InventoryType 0 or 18, a
// bag); nothing either when the slot holds that item already (the cursor clears). The client also takes an
// enchantment's use spell (0x00707C60): not done.
void placeItem(lua_State* L, std::size_t slot) {
    constexpr std::uint32_t kBag = 18;
    const GameWorld* world = lua::worldOf(L);
    auto& cursor = owner(L).environment().cursor;
    if (!cursor.item) {
        return;
    }
    const auto* item = itemAt(*world, *cursor.item);
    const std::uint32_t entry = item != nullptr ? item->u32(uf::OBJECT_FIELD_ENTRY) : 0;
    if (entry == 0 || world->objects().find(world->player()) == nullptr) {
        return;
    }
    const db::Database* db = world->database();
    const auto items = db != nullptr ? db->table<db::schema::Item>() : std::unexpected(std::string());
    const bool row = items ? items->get().find(entry).has_value() : world->cachedItem(entry) != nullptr;
    const net::ItemStats* stats = world->cachedItem(entry);
    const bool used = stats != nullptr && std::ranges::any_of(stats->spells, [](const net::ItemStats::Spell& s) {
                          return s.id != 0 && s.trigger == 0;
                      });
    const std::uint32_t type = itemKind(*world, entry).inventoryType;
    if (!row || (!used && (type == 0 || type == kBag))) {
        return;
    }
    const std::uint32_t action = net::itemAction(entry);
    if (world->action(slot) == action) {
        cursor.item.reset();
        lua::fireEvent(L, "CURSOR_UPDATE");
        return;
    }
    cursor.item.reset();
    swapIntoSlot(L, slot, action);
}

// PickupAction(slot) (orig: 0x005AC090 -> 0x005ABE70): an empty cursor takes the slot's action (the slot empties);
// with an action or an item on the cursor it is PlaceAction. The possess bar's slots are left alone.
int pickupAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: PickupAction(slot)");
    if (!slot || lua::worldOf(L) == nullptr || (*slot >= kPossessFirst && *slot <= kPossessLast)) {
        return 0;
    }
    const auto& cursor = owner(L).environment().cursor;
    if (cursor.action != 0 || cursor.item) {
        if (cursor.action != 0) {
            swapIntoSlot(L, *slot, cursor.action);
        } else {
            placeItem(L, *slot); // orig: 0x005ABE70 hands anything on the cursor to 0x005AB120
        }
        return 0;
    }
    if (actionAt(L, *slot) != 0) {
        swapIntoSlot(L, *slot, 0);
    }
    return 0;
}

// PlaceAction(slot) (orig: 0x005AB840 -> 0x005AB120): the cursor's action goes into the slot and the slot's old one
// onto the cursor. A passive spell is refused (GameError 0xAC, UI_ERROR_MESSAGE). Slots 120..131 are ignored. An item
// on the cursor goes in as its item action (placeItem).
int placeAction(lua_State* L) {
    const auto slot = slotArg(L, "Usage: PlaceAction(slot)");
    const auto& cursor = owner(L).environment().cursor;
    if (!slot || lua::worldOf(L) == nullptr || (*slot >= kPossessFirst && *slot <= kPossessLast)) {
        return 0;
    }
    if (cursor.action == 0 && cursor.item) {
        placeItem(L, *slot);
        return 0;
    }
    if (cursor.action == 0) {
        return 0;
    }
    if (const auto spell = spellOf(L, spellAt(cursor.action)); spell && spell->passive) {
        lua::worldOf(L)->postChatLine(uiErrorLine("ERR_PASSIVE_ABILITY")); // orig: GameError_Show(0xAC)
        return 0;
    }
    if (net::isEquipmentSetAction(cursor.action) && actionAt(L, *slot) == cursor.action) {
        owner(L).environment().cursor.action = 0; // orig: the set the slot holds already: the cursor just clears
        lua::fireEvent(L, "CURSOR_UPDATE");
        return 0;
    }
    swapIntoSlot(L, *slot, cursor.action);
    return 0;
}

// GetActionBarPage() (orig: 0x005A7FD0) and ChangeActionBarPage(page) (orig: 0x005A7F60: 1..6, else an error;
// ACTIONBAR_PAGE_CHANGED when the page changes). GetBonusBarOffset() (orig: 0x005A7F20).
int getActionBarPage(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? world->actionPage() : 1);
    return 1;
}
int changeActionBarPage(lua_State* L) {
    const int page = static_cast<int>(lua_tonumber(L, 1));
    if (page < 1 || page > 6) {
        return lua::raise(L, "ChangeActionBarPage() needs a page in the range 1 to {}", 6);
    }
    GameWorld* world = lua::worldOf(L);
    if (world != nullptr) {
        world->setActionPage(page); // ACTIONBAR_PAGE_CHANGED: ActionWatch, when it sees the page change
    }
    return 0;
}
int getBonusBarOffset(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua_pushnumber(L, world != nullptr ? world->bonusBarOffset() : 0);
    return 1;
}

// --- the spellbook ------------------------------------------------------------------------------------------

/// A spellbook function's (index or name, "bookType") (orig: 0x00540670): index is 1-based into the player's book,
/// or "pet"'s (no pet spells yet); a name ("Fireball", "Fireball(Rank 2)") is looked up in the book. The spell's
/// id, 0 for none. A number outside 1..1024 is an error, as is a missing argument when `nameAllowed` is false:
/// "<function>(): Invalid spell slot" (0x00A0B138), the function named as 0x00817EE0 names it.
std::uint32_t spellArg(lua_State* L, bool nameAllowed = true) {
    const auto invalid = [L] {
        return static_cast<std::uint32_t>(lua::raise(L, "{}(): Invalid spell slot", lua::functionName(L)));
    };
    const GameWorld* world = lua::worldOf(L);
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    if (lua_isnumber(L, 1) != 0) {
        const int index = static_cast<int>(lua_tonumber(L, 1) - 1.0);
        if (index < 0 || index >= 0x400) {
            return invalid();
        }
        const bool pet = lua_isstring(L, 2) != 0 && core::iequals(lua_tostring(L, 2), "pet");
        if (pet || book == nullptr || static_cast<std::size_t>(index) >= book->spells.size()) {
            return 0;
        }
        return book->spells[static_cast<std::size_t>(index)];
    }
    if (!nameAllowed || lua_isstring(L, 1) == 0) {
        return invalid();
    }
    if (book == nullptr) {
        return 0;
    }
    return bookSpellByName(*world, lua_tostring(L, 1));
}

// GetNumSpellTabs() (orig: 0x0053B5C0) and GetSpellTabInfo(tab) (orig: 0x0053BE70): name, icon, offset, count,
// highest-rank offset and count; nil, nil, 0, 0, 0, 0 for a tab that does not exist.
int getNumSpellTabs(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    lua_pushnumber(L, book != nullptr ? static_cast<double>(book->tabs.size()) : 0.0);
    return 1;
}
int getSpellTabInfo(lua_State* L) {
    const int index = lua::slotArg(L, 1, "Usage: GetSpellTabInfo(index)");
    const GameWorld* world = lua::worldOf(L);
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
    const GameWorld* world = lua::worldOf(L);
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
    const auto spell = spellOf(L, spellArg(L));
    if (!spell) {
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }
    lua_pushlstring(L, spell->name.data(), spell->name.size());
    lua_pushlstring(L, spell->rank.data(), spell->rank.size());
    return 2;
}

// GetSpellTexture(index, "bookType") (orig: 0x00540D70 -> 0x0053DC20): the icon as shownIcon picks it, nil for none.
int getSpellTexture(lua_State* L) {
    const auto spell = spellOf(L, spellArg(L));
    return spell ? pushIcon(L, shownIcon(lua::worldOf(L), *spell)) : lua::returnNil(L);
}

// GetSpellInfo(index, "bookType" | "name" | id) (orig: 0x00540A30): name, rank, icon, cost, isFunnel, powerType,
// castTime, minRange, maxRange. A bare number is a spell id here, as the client takes it when there is no book type.
// The icon: Auto Attack's from the weapon or form, a ranged auto-repeat's from the ranged weapon (nil when it has
// none: unlike GetSpellTexture this does not fall back on the SpellIcon). The cost: the cost per second when it is at
// least 1 (a channel: isFunnel true), else the cost, both shown divided (0x007FDE00). The cast time: 0 for a passive,
// else Spell_C_GetCastTime with allowNegative. Without the player only the first seven.
int getSpellInfo(lua_State* L) {
    std::uint32_t id = 0;
    if (lua_isnumber(L, 1) != 0 && lua_gettop(L) == 1) {
        id = static_cast<std::uint32_t>(lua_tonumber(L, 1));
    } else {
        id = spellArg(L);
    }
    const auto spell = spellOf(L, id);
    if (!spell) {
        return 0;
    }
    const GameWorld* world = lua::worldOf(L);
    lua_pushlstring(L, spell->name.data(), spell->name.size());
    lua_pushlstring(L, spell->rank.data(), spell->rank.size());
    std::optional<std::string> icon;
    if (world != nullptr && spell->attack) {
        icon = attackIcon(*world);
    } else if (world != nullptr && spell->autoShot) {
        icon = rangedIcon(*world);
    } else if (!spell->icon.empty()) {
        icon = spell->icon;
    }
    (void)pushIcon(L, icon);
    const auto numbers = world != nullptr ? world->spellNumbers(id) : std::nullopt;
    const SpellNumbers n = numbers.value_or(SpellNumbers{});
    const bool funnel = n.costPerSecond >= 1;
    lua_pushnumber(L, funnel ? n.costPerSecond : n.cost);
    lua::pushBoolean(L, funnel);
    lua_pushnumber(L, spell->powerType);
    lua_pushnumber(L, n.infoCastMs);
    if (world == nullptr || world->objects().find(world->player()) == nullptr) {
        return 7;
    }
    lua_pushnumber(L, n.infoMinRange);
    lua_pushnumber(L, n.infoMaxRange);
    return 9;
}

// GetSpellLink(index, "bookType" | "name" | id) (orig: 0x005408E0): the spell's link (0x0061E4B0) and a
// profession's trade link (0x005DB060; nil for any other spell). nil, nil for no spell, and for one with Attributes
// 0x80 and 0x100 both (shown neither on the client nor in the combat log). A name the book does not have returns
// nothing (0x00540670 fails). A bare number is a spell id, as in GetSpellInfo.
int getSpellLink(lua_State* L) {
    std::uint32_t id = 0;
    if (lua_isnumber(L, 1) != 0 && lua_gettop(L) == 1) {
        id = static_cast<std::uint32_t>(lua::truncatedArg(L, 1, "")); // a number: no usage to raise
    } else {
        id = spellArg(L);
        if (id == 0 && lua_isnumber(L, 1) == 0) {
            return 0;
        }
    }
    const auto spell = spellOf(L, id);
    constexpr std::uint32_t kHidden = 0x80u | 0x100u;
    if (!spell || (spell->attributes & kHidden) == kHidden) {
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }
    lua::pushString(L, spellLink(id, spell->name));
    const GameWorld* world = lua::worldOf(L);
    const std::string trade = world != nullptr ? world->tradeLink(id) : std::string();
    if (trade.empty()) {
        lua_pushnil(L);
    } else {
        lua::pushString(L, trade);
    }
    return 2;
}

// GetSpellCooldown(index, "bookType" | "name" | id) (orig: 0x00540E80 -> 0x00809000): start, duration, enable.
int getSpellCooldown(lua_State* L) {
    std::uint32_t id = 0;
    if (lua_isnumber(L, 1) != 0 && lua_gettop(L) == 1) {
        id = static_cast<std::uint32_t>(lua_tonumber(L, 1));
    } else {
        id = spellArg(L);
    }
    const GameWorld* world = lua::worldOf(L);
    const SpellCooldown cd = world != nullptr && id != 0 ? world->spellCooldown(id) : SpellCooldown{};
    lua_pushnumber(L, cd.start);
    lua_pushnumber(L, cd.duration);
    lua_pushnumber(L, cd.enabled ? 1 : 0);
    return 3;
}

// IsPassiveSpell (orig: 0x00541340, Attributes 0x40) and IsAttackSpell (orig: 0x00541420, Effect[0] 78): 1 or nil.
int isPassiveSpell(lua_State* L) {
    const auto spell = spellOf(L, spellArg(L));
    lua::pushFlag(L, spell && spell->passive);
    return 1;
}
int isAttackSpell(lua_State* L) {
    const auto spell = spellOf(L, spellArg(L));
    lua::pushFlag(L, spell && spell->attack);
    return 1;
}

// PickupSpell(index, "bookType") (orig: 0x00541200 -> 0x0053BAF0): the spell goes on the cursor (the cursor is
// cleared first; picking up the spell already there just drops it).
int pickupSpell(lua_State* L) {
    const std::uint32_t id = spellArg(L);
    auto& cursor = owner(L).environment().cursor;
    const bool same = id != 0 && cursor.action == id;
    cursor.item.reset();
    cursor.action = same ? 0 : id;
    if (id != 0) {
        lua::fireEvent(L, "CURSOR_UPDATE");
    }
    return 0;
}

// CastSpell(index, "bookType") (orig: 0x00541250 -> 0x0053BC40): with a spell on the cursor it is PickupSpell; else
// the cursor is cleared and the spell cast (Spell_C_CastSpellById). The pet's book sends a pet action (no pet yet).
int castSpell(lua_State* L) {
    const std::uint32_t id = spellArg(L);
    auto& cursor = owner(L).environment().cursor;
    if (cursor.action != 0 && net::isSpellAction(cursor.action)) {
        return pickupSpell(L);
    }
    cursor.item.reset();
    cursor.action = 0;
    if (GameWorld* world = lua::worldOf(L); world != nullptr && id != 0) {
        world->castSpell(id);
    }
    return 0;
}

// CastSpellByName("name"[, target]) (orig: 0x00540310) and CastSpellByID(id) (orig: 0x0053E060).
int castSpellByName(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: CastSpellByName(name[, target])");
    }
    const std::uint32_t id = spellArg(L); // the client looks the name up itself (0x00540310, not 0x00540670)
    if (GameWorld* world = lua::worldOf(L); world != nullptr && id != 0) {
        world->castSpell(id);
    }
    return 0;
}
int castSpellById(lua_State* L) {
    const int id = lua::roundedArg(L, 1, R"(Usage: CastSpellByID(spellID[, "target"]))");
    if (GameWorld* world = lua::worldOf(L); world != nullptr && id > 0) {
        world->castSpell(static_cast<std::uint32_t>(id));
    }
    return 0;
}

// SpellStopCasting() (orig: 0x00809EA0): true when a cast was stopped.
int spellStopCasting(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    lua::pushFlag(L, world != nullptr && world->stopCasting());
    return 1;
}

// GetSpellAutocast(index, "bookType") (orig: 0x00541010): the player's spells have none: nil, nil.
int getSpellAutocast(lua_State* L) {
    spellArg(L);
    lua_pushnil(L);
    lua_pushnil(L);
    return 2;
}

// IsSelectedSpell(index, "bookType") (orig: 0x005412C0): the spell waiting for a target; never, until targeting
// spells come to the UI.
int isSelectedSpell(lua_State* L) {
    spellArg(L);
    return lua::returnNil(L);
}

// --- casting -------------------------------------------------------------------------------------------------

/// The cast or channel of the unit a casting function asks about; nullopt for none.
std::optional<UnitCastView> castArg(lua_State* L, const char* usage, bool channel) {
    if (lua_isstring(L, 1) == 0) {
        lua::raise(L, "{}", usage);
    }
    const GameWorld* world = lua::worldOf(L);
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
    lua::pushBoolean(L, spell->tradeSkill ? 1 : 0);
    if (!channel) {
        lua_pushnumber(L, cast.castId);
    }
    lua::pushBoolean(L, 0); // notInterruptible (0x0071AB20): not modelled, so never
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
    const std::uint32_t action = owner(L).environment().cursor.action;
    lua::pushFlag(L, action != 0 && net::isSpellAction(action));
    return 1;
}
int cursorHasMacro(lua_State* L) {
    lua::pushFlag(L, net::isMacroAction(owner(L).environment().cursor.action));
    return 1;
}

// --- the forms bar (docs/re/action-bar.md "The forms bar") ----------------------------------------------------

std::span<const std::uint32_t> formsOf(const GameWorld* world) {
    const SpellBook* book = world != nullptr ? world->spellBook() : nullptr;
    return book != nullptr ? std::span(book->forms) : std::span<const std::uint32_t>{};
}

/// The 0-based form of a forms function's first argument, nullopt past the list; a non-number raises `usage`.
std::optional<std::size_t> formArg(lua_State* L, const char* usage) {
    const int index = lua::slotArg(L, 1, usage);
    if (index < 0 || std::cmp_greater_equal(index, formsOf(lua::worldOf(L)).size())) {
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
    lua_pushnumber(L, static_cast<double>(formsOf(lua::worldOf(L)).size()));
    return 1;
}

// GetShapeshiftFormInfo(index) (orig: 0x0053DE90): icon, name, isActive, isCastable; nothing past the list or
// without the player. The icon is the active one while the form is on and has one; castable is on, or usable with
// the power for it.
int getShapeshiftFormInfo(lua_State* L) {
    const auto index = formArg(L, "Usage: GetShapeshiftFormInfo(index)");
    const GameWorld* world = lua::worldOf(L);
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
    const GameWorld* world = lua::worldOf(L);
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
    if (GameWorld* world = lua::worldOf(L); index && world != nullptr) {
        world->castSpell(formsOf(world)[*index]);
    }
    return 0;
}

// CancelShapeshiftForm() (orig: 0x0053DE60 -> 0x00726CE0): turn off the player's active form aura, if one is on.
// Tainted code cannot turn off a form on the forms bar (0x00802F80's Script_taintCurrent branch).
int cancelShapeshiftForm(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L); world != nullptr) {
        world->cancelShapeshiftForm(ow_taint_get(L) != OW_TAINT_SECURE);
    }
    return 0;
}

// GetShapeshiftFormCooldown(index) (orig: 0x0053C180): start, duration, enable as GetSpellCooldown's; 0, 0, 1 past
// the list.
int getShapeshiftFormCooldown(lua_State* L) {
    const auto index = formArg(L, "Usage: GetShapeshiftFormCooldown(index)");
    SpellCooldown cd;
    if (const GameWorld* world = lua::worldOf(L); index && world != nullptr) {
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
    {.name = "IsEquippedAction", .func = isEquippedAction},
    {.name = "IsConsumableAction", .func = isConsumableAction},
    {.name = "IsStackableAction", .func = isStackableAction},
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
    {.name = "CancelShapeshiftForm", .func = cancelShapeshiftForm},
    {.name = "GetShapeshiftFormCooldown", .func = getShapeshiftFormCooldown},
    {.name = "GetNumSpellTabs", .func = getNumSpellTabs},
    {.name = "GetSpellTabInfo", .func = getSpellTabInfo},
    {.name = "GetKnownSlotFromHighestRankSlot", .func = getKnownSlotFromHighestRankSlot},
    {.name = "GetSpellName", .func = getSpellName},
    {.name = "GetSpellTexture", .func = getSpellTexture},
    {.name = "GetSpellInfo", .func = getSpellInfo},
    {.name = "GetSpellLink", .func = getSpellLink},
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
