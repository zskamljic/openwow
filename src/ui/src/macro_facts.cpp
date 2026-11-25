/// @file macro_facts.cpp
/// The 27 condition functions of the table 0x00AD1560, as the answers our world can give. Each fact keeps the
/// address of the function it follows so a later task can replace a conservative answer with a modelled source.

#include "macro_facts.hpp"

#include "ow/core/strings.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/frame_script.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>

namespace ow::ui {

namespace {

using macro::Condition;
namespace uf = net::uf;

/// 0x005EEB00's leading digits, for one of the split arguments.
int argumentNumber(std::string_view text) {
    const std::array<std::string_view, 1> arguments{text};
    return macro::numericArgument(arguments);
}

/// Most of the table's functions compare their numeric answer with the first argument (0x005EEB00).
std::optional<bool> numericAnswer(std::optional<bool> value, std::span<const std::string_view> arguments) {
    if (!value || arguments.empty()) {
        return value;
    }
    return (*value ? 1 : 0) == macro::numericArgument(arguments);
}

/// The functions that compare arguments with a number directly (0x005EF200, 0x005EF270, 0x005EEFB0, 0x005EF2E0).
bool equalsNumber(int value, std::span<const std::string_view> arguments) {
    return std::ranges::any_of(arguments,
                               [value](std::string_view argument) { return argumentNumber(argument) == value; });
}

bool hasArgument(std::span<const std::string_view> arguments, std::string_view text) {
    return std::ranges::any_of(arguments, [text](std::string_view argument) { return core::iequals(argument, text); });
}

/// The unit a condition names: 0x005EF5C0 resolves an empty unit as the target (emptyIsTarget=1).
std::uint64_t unitGuid(const GameWorld* world, std::string_view unit) {
    if (world == nullptr) {
        return 0;
    }
    const UnitToken token = resolveUnit(*world, unit.empty() ? "target" : unit);
    return token.valid ? token.guid : 0;
}

const object::Object* unitObject(const GameWorld* world, std::string_view unit) {
    const std::uint64_t guid = unitGuid(world, unit);
    return guid != 0 && world != nullptr ? world->objects().find(guid) : nullptr;
}

bool unitIsDead(const object::Object& object) {
    const bool ghost =
        object.type() == net::ObjectTypeId::Player && (object.u32(uf::PLAYER_FLAGS) & net::player_flag::Ghost) != 0;
    return object.u32(uf::UNIT_FIELD_HEALTH) == 0 || ghost;
}

/// Whether the unit is a member of our party or raid: 0x005EED70's fallback for a member whose object is absent.
bool groupMember(const GameWorld& world, std::string_view unit, std::uint64_t guid) {
    if (guid == 0) {
        return false;
    }
    return std::ranges::any_of(world.partyMembers(), [&](const net::PartyMember& member) {
        return member.guid == guid || (!unit.empty() && core::iequals(member.name, unit));
    });
}

/// The group facts of 0x005EEED0: no argument asks for any group, "party" for a party, "raid" for a raid.
std::optional<bool> groupFact(const GameWorld* world, std::span<const std::string_view> arguments) {
    const bool group = world != nullptr && world->partyLeader() != 0 && !world->partyMembers().empty();
    const bool raid = group && world->partyIsRaid();
    if (arguments.empty()) {
        return group;
    }
    bool answer = false;
    for (const std::string_view argument : arguments) {
        answer =
            answer || (core::iequals(argument, "party") && group && !raid) || (core::iequals(argument, "raid") && raid);
    }
    return answer;
}

/// The active form as GetShapeshiftForm(1) answers it (0x005EEFB0): 0 for none, else its 1-based index.
int activeForm(const GameWorld* world) {
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (self == nullptr) {
        return 0;
    }
    const auto* book = world->spellBook();
    const std::size_t count = book != nullptr ? book->forms.size() : 0;
    for (std::size_t i = count; i != 0; --i) {
        if (world->shapeshiftFormState(i - 1).active) {
            return static_cast<int>(i);
        }
    }
    // A form whose aura is not in the spellbook's list still leaves bytes_2's byte 3 set (GetShapeshiftForm).
    if (self->byte(uf::UNIT_FIELD_BYTES_2, 3) != 0) {
        return static_cast<int>(count) + 1;
    }
    return 0;
}

/// 0x005EFBD0 accepts a pet's display name or its creature's name, compared without case.
std::optional<bool> petFact(const GameWorld* world, std::span<const std::string_view> arguments) {
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (self == nullptr) {
        return false;
    }
    const std::uint64_t charm = self->u64(uf::UNIT_FIELD_CHARM);
    const std::uint64_t petGuid = charm != 0 ? charm : self->u64(uf::UNIT_FIELD_SUMMON);
    const auto* pet = world->objects().find(petGuid);
    if (pet == nullptr) {
        return false;
    }
    if (arguments.empty()) {
        return true;
    }
    std::array<std::string_view, 2> names{world->petName(), world->name(*pet)};
    const std::uint32_t entry = pet->u32(uf::OBJECT_FIELD_ENTRY);
    const std::string_view creature = world->creatureName(entry);
    if (!creature.empty()) {
        names[1] = creature;
    }
    return std::ranges::any_of(arguments, [&](std::string_view argument) {
        return (!names[0].empty() && core::iequals(argument, names[0])) ||
               (!names[1].empty() && core::iequals(argument, names[1]));
    });
}

/// 0x005EF040 asks the keyboard state for shift/ctrl/alt, as one word or by name.
bool modifierHeld(const KeyModifiers& modifiers, std::string_view name) {
    if (core::iequals(name, "shift")) {
        return modifiers.shift;
    }
    if (core::iequals(name, "ctrl") || core::iequals(name, "control")) {
        return modifiers.ctrl;
    }
    if (core::iequals(name, "alt")) {
        return modifiers.alt;
    }
    return false;
}

/// 0x005EF0D0 compares the last button's name, or a digit's button name, without case.
bool buttonMatches(std::span<const std::string_view> arguments, MouseButton last) {
    return std::ranges::any_of(arguments, [last](std::string_view argument) {
        const int number = argumentNumber(argument);
        return (number >= 1 && number <= 5 && number == static_cast<int>(last) + 1) ||
               core::iequals(argument, mouseButtonName(last));
    });
}

/// The localization keys at g_equipLocationNames (0x00AC7FD8, 29 entries), in inventory-type order.
constexpr std::array<std::string_view, 29> kEquipLocationNames{
    "",
    "INVTYPE_HEAD",
    "INVTYPE_NECK",
    "INVTYPE_SHOULDER",
    "INVTYPE_BODY",
    "INVTYPE_CHEST",
    "INVTYPE_WAIST",
    "INVTYPE_LEGS",
    "INVTYPE_FEET",
    "INVTYPE_WRIST",
    "INVTYPE_HAND",
    "INVTYPE_FINGER",
    "INVTYPE_TRINKET",
    "INVTYPE_WEAPON",
    "INVTYPE_SHIELD",
    "INVTYPE_RANGED",
    "INVTYPE_CLOAK",
    "INVTYPE_2HWEAPON",
    "INVTYPE_BAG",
    "INVTYPE_TABARD",
    "INVTYPE_ROBE",
    "INVTYPE_WEAPONMAINHAND",
    "INVTYPE_WEAPONOFFHAND",
    "INVTYPE_HOLDABLE",
    "INVTYPE_AMMO",
    "INVTYPE_THROWN",
    "INVTYPE_RANGEDRIGHT",
    "INVTYPE_QUIVER",
    "INVTYPE_RELIC",
};

std::uint32_t equippedEntry(const GameWorld& world, int slot) {
    const auto* self = world.objects().find(world.player());
    if (self == nullptr) {
        return 0;
    }
    const std::uint64_t guid = self->u64(static_cast<std::uint16_t>(uf::PLAYER_FIELD_INV_SLOT_HEAD + (2 * slot)));
    const auto* item = world.objects().find(guid);
    return item != nullptr ? item->u32(uf::OBJECT_FIELD_ENTRY) : 0;
}

/// 0x005EFD70 either asks for an equipment location (FUN_005176F0) or walks the equipped items looking for a
/// class or subclass name (FUN_00517740, over ItemClass.dbc and ItemSubClass.dbc as the client's tables do).
bool equippedMatches(const GameWorld& world, const net::ItemStats& item, std::string_view argument) {
    if (item.inventoryType < kEquipLocationNames.size() &&
        core::iequals(argument, kEquipLocationNames[static_cast<std::size_t>(item.inventoryType)])) {
        return true;
    }
    return core::iequals(argument, world.itemClassName(item.itemClass)) ||
           core::iequals(argument, world.itemSubClassName(item.itemClass, item.subClass));
}

bool equippedFact(const GameWorld* world, std::span<const std::string_view> arguments) {
    if (world == nullptr) {
        return false;
    }
    for (const std::string_view argument : arguments) {
        for (int slot = 0; slot < invslot::kEquipEnd; ++slot) {
            const std::uint32_t entry = equippedEntry(*world, slot);
            if (entry == 0) {
                continue;
            }
            const auto* stats = world->cachedItem(entry);
            if (stats != nullptr && equippedMatches(*world, *stats, argument)) {
                return true;
            }
        }
    }
    return false;
}

/// 0x005EFEB0 checks the caster's channel and its spell name against the arguments.
bool channelFact(const GameWorld* world, std::span<const std::string_view> arguments) {
    if (world == nullptr || world->objects().find(world->player()) == nullptr) {
        return false;
    }
    const auto channel = world->channel(world->player());
    if (!channel) {
        return false;
    }
    if (arguments.empty()) {
        return true;
    }
    const auto spell = world->spell(channel->spellId);
    if (!spell) {
        return false;
    }
    return hasArgument(arguments, spell->name);
}

/// 0x005EF490's cursor type names (the switch over DAT_00BD0748).
std::string_view cursorKind(const FrameScript& script) {
    const auto& cursor = script.environment().cursor;
    if (cursor.item.has_value()) {
        return "item";
    }
    if (cursor.repair) {
        return "merchant";
    }
    if (cursor.action != 0) {
        return net::isMacroAction(cursor.action) ? "macro" : "spell";
    }
    return {};
}

/// The unit-object and group conditions of 0x00AD1560.
std::optional<bool> unitObjectFact(const GameWorld* world, Condition condition, std::string_view unit,
                                   std::span<const std::string_view> arguments) {
    switch (condition) {
    case Condition::Combat: {
        // 0x005EF710: the player's or its pet's UNIT_FIELD_FLAGS 0x80000 (action_api.cpp's combatFact).
        const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
        if (self == nullptr) {
            return numericAnswer(false, arguments);
        }
        bool combat = (self->u32(uf::UNIT_FIELD_FLAGS) & net::unit_flag::InCombat) != 0;
        if (!combat) {
            const std::uint64_t charm = self->u64(uf::UNIT_FIELD_CHARM);
            const auto* pet = world->objects().find(charm != 0 ? charm : self->u64(uf::UNIT_FIELD_SUMMON));
            combat = pet != nullptr && (pet->u32(uf::UNIT_FIELD_FLAGS) & net::unit_flag::InCombat) != 0;
        }
        return numericAnswer(combat, arguments);
    }
    case Condition::Exists: {
        // 0x005EED70: the object, or a group member's stats when it has no object.
        const std::uint64_t guid = unitGuid(world, unit);
        if (guid == 0) {
            return numericAnswer(false, arguments);
        }
        const auto* object = world->objects().find(guid);
        return numericAnswer(object != nullptr || groupMember(*world, unit, guid), arguments);
    }
    case Condition::Help:
    case Condition::Harm: {
        // 0x005EF7B0 / 0x005EF830: CGUnit_C__CanAssist with flag 0, and CGUnit_C__CanAttack.
        const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
        const auto* target = unitObject(world, unit);
        const bool answer =
            self != nullptr && target != nullptr &&
            (condition == Condition::Help ? canAssist(*world, *self, *target) : world->canAttack(*self, *target));
        return numericAnswer(answer, arguments);
    }
    case Condition::Party:
        // 0x005EEDE0: FUN_0052C8C0's party count, with a numeric argument to compare it with.
        return numericAnswer(world != nullptr && !world->partyMembers().empty() && !world->partyIsRaid(), arguments);
    case Condition::Raid:
        // 0x005EEE20: FUN_0052C8C0's party or FUN_00573200's raid, compared with the numeric argument.
        return numericAnswer(world != nullptr && !world->partyMembers().empty(), arguments);
    case Condition::Dead: {
        // 0x005EF8B0: health, the ghost flag, or the group member's status byte.
        const auto* object = unitObject(world, unit);
        return numericAnswer(object != nullptr && unitIsDead(*object), arguments);
    }
    default: return std::nullopt;
    }
}

/// The group, spell, item and zone-lookup conditions of 0x00AD1560.
std::optional<bool> unitLookupFact(const GameWorld* world, Condition condition,
                                   std::span<const std::string_view> arguments) {
    switch (condition) {
    case Condition::Flyable:
        // 0x005EEE70: the zone's flyable flag (FUN_0051A1D0 / FUN_007261B0), not modelled yet.
        return numericAnswer(false, arguments);
    case Condition::Stealth: {
        // 0x005EFB70: +0xD0 +0x112 bit 2, UNIT_FIELD_BYTES_1 byte 2's creep flag.
        const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
        return numericAnswer(self != nullptr && object::isCreeping(*self), arguments);
    }
    case Condition::Group:
        // 0x005EEED0: "party" or "raid" arguments pick which group, no argument asks for either.
        return groupFact(world, arguments);
    case Condition::Stance: {
        // 0x005EEFB0: SpellBook_GetShapeshiftForm(1), compared with each argument's leading digits.
        const int form = activeForm(world);
        return arguments.empty() ? std::optional<bool>(form != 0) : equalsNumber(form, arguments);
    }
    case Condition::Pet:
        // 0x005EFBD0: the pet's or its creature's display name.
        return petFact(world, arguments);
    case Condition::Equipped:
        // 0x005EFD70 (also 0x005EFDB0 for "worn"): an equipment location or item class/subclass name.
        return equippedFact(world, arguments);
    case Condition::Channeling:
        // 0x005EFEB0: a running channel, and its spell name when one is given.
        return channelFact(world, arguments);
    default: return std::nullopt;
    }
}

/// The unit conditions of 0x00AD1560, split in two so each helper stays short.
std::optional<bool> unitFact(const GameWorld* world, Condition condition, std::string_view unit,
                             std::span<const std::string_view> arguments) {
    if (const std::optional<bool> value = unitObjectFact(world, condition, unit, arguments)) {
        return value;
    }
    return unitLookupFact(world, condition, arguments);
}

/// The world-state conditions of 0x00AD1560.
std::optional<bool> stateFact(const GameWorld* world, Condition condition,
                              std::span<const std::string_view> arguments) {
    switch (condition) {
    case Condition::Swimming: {
        // 0x005EFA40: the local player's +0xA30 flag 0x200000 (movement_flag::Swimming).
        const bool swimming = world != nullptr && world->objects().find(world->player()) != nullptr &&
                              (world->movementFlags() & net::movement_flag::Swimming) != 0;
        return numericAnswer(swimming, arguments);
    }
    case Condition::Flying: {
        // 0x005EFAA0: the mover +0x44 flag 0x2000000 (movement_flag::Flying).
        const bool flying = world != nullptr && world->objects().find(world->player()) != nullptr &&
                            (world->movementFlags() & net::movement_flag::Flying) != 0;
        return numericAnswer(flying, arguments);
    }
    case Condition::Mounted:
        // 0x005EFB00: +0x9C0 >= 1 without +0xA30's 0x10000000 dismount.
        return numericAnswer(world != nullptr && world->mounted(), arguments);
    case Condition::ActionBar:
        // 0x005EF200: DAT_00C1E598 + 1, GameWorld's 1-based actionPage(); no argument never passes.
        return equalsNumber(world != nullptr ? world->actionPage() : 1, arguments);
    case Condition::BonusBar:
        // 0x005EF270: the bonus-bar offset; no argument never passes.
        return equalsNumber(world != nullptr ? world->bonusBarOffset() : 0, arguments);
    case Condition::Spec:
        // 0x005EF2E0: FUN_005C57A0(0) + 1, compared with each argument's digits; no argument never passes.
        return equalsNumber(world != nullptr ? world->talentSpec() + 1 : 0, arguments);
    case Condition::VehicleUi:
    case Condition::UnitHasVehicleUi: {
        // 0x005EF430 / 0x005EF470: the seat record's VehicleSeat.dbc flag 0x20000000.
        const auto seat = world != nullptr ? world->vehicleSeat(world->player()) : std::nullopt;
        return seat.has_value() && (seat->seatFlags & 0x20000000) != 0;
    }
    default: return std::nullopt;
    }
}

/// The minimap, keyboard and cursor conditions of 0x00AD1560, from the frame script's environment.
std::optional<bool> inputFact(const FrameScript& script, Condition condition,
                              std::span<const std::string_view> arguments) {
    const auto& environment = script.environment();
    switch (condition) {
    case Condition::Indoors:
        // 0x005EF980: FUN_0071B7F0's inverse, the minimap's indoor flag the host keeps each frame.
        return numericAnswer(environment.minimap.indoors, arguments);
    case Condition::Outdoors:
        // 0x005EF9E0: FUN_0071B7F0, the same flag not inverted.
        return numericAnswer(!environment.minimap.indoors, arguments);
    case Condition::Modifier: {
        // 0x005EF040: the keyboard state, by name or with no argument for any of them.
        if (arguments.empty()) {
            return environment.modifiers.shift || environment.modifiers.ctrl || environment.modifiers.alt;
        }
        for (const std::string_view argument : arguments) {
            if (modifierHeld(environment.modifiers, argument)) {
                return true;
            }
        }
        return false;
    }
    case Condition::Button:
        // 0x005EF0D0: the last button (LeftButton by default), by name or number.
        return arguments.empty() || buttonMatches(arguments, environment.lastButton);
    case Condition::Cursor: {
        // 0x005EF490: the cursor's type name (or any type with no argument).
        const std::string_view kind = cursorKind(script);
        return arguments.empty() ? std::optional<bool>(!kind.empty()) : hasArgument(arguments, kind);
    }
    default: return std::nullopt;
    }
}

} // namespace

macro::ConditionFacts macroFacts(const FrameScript& script, const GameWorld* world) {
    return [&script, world](Condition condition, std::string_view unit,
                            std::span<const std::string_view> arguments) -> std::optional<bool> {
        if (condition == Condition::Always) {
            // Table entry 0 (0x008C8DE0) always answers true; conditionTest skips it before asking the facts.
            return true;
        }
        if (const std::optional<bool> value = unitFact(world, condition, unit, arguments)) {
            return value;
        }
        if (const std::optional<bool> value = stateFact(world, condition, arguments)) {
            return value;
        }
        return inputFact(script, condition, arguments);
    };
}

} // namespace ow::ui
