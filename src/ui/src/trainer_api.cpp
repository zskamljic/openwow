/// @file trainer_api.cpp
/// The trainer functions Blizzard_TrainerUI calls (T-0336; the registration table 0x00ACF3E8), over
/// FrameScript::Environment::trainer (trainer_frame.hpp). docs/re/merchant.md "Trainers".

#include "lua_helpers.hpp"
#include "trainer_rules.hpp"

#include "ow/core/cvar.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/ui/chat.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/spell_text.hpp"
#include "ow/ui/trainer_frame.hpp"

#include <array>
#include <format>
#include <string>

namespace ow::ui {

namespace {

using db::schema::Spell;
using lua::owner;

TrainerFrame& trainerOf(lua_State* L) { return owner(L).environment.trainer; }
GameWorld* worldOf(lua_State* L) { return owner(L).environment.world; }

void fire(lua_State* L, const std::vector<TrainerFrame::Event>& events) {
    auto& script = owner(L);
    for (const auto& e : events) {
        script.fireEvent(e.name, std::span<const EventArg>(e.args));
    }
}

void pushString(lua_State* L, std::string_view s) { lua_pushlstring(L, s.data(), s.size()); }
/// A C string the client pushes with lua_pushstring: nil for a null one.
void pushText(lua_State* L, std::string_view s, bool present) {
    if (present) {
        pushString(L, s);
    } else {
        lua_pushnil(L);
    }
}

/// The service-type filter: the cvar serviceTypeFilter (orig: 0x00BD09E4), 3 (available, unavailable) by default.
std::uint32_t typeFilter(lua_State* L) {
    const auto* cvars = owner(L).environment.cvars;
    const core::CVar* cvar = cvars != nullptr ? cvars->find("serviceTypeFilter") : nullptr;
    return cvar != nullptr ? static_cast<std::uint32_t>(cvar->getInt()) : 3;
}

void setTypeFilter(lua_State* L, std::uint32_t mask) {
    if (auto* cvars = owner(L).environment.cvars; cvars != nullptr) {
        cvars->setInt("serviceTypeFilter", static_cast<std::int32_t>(mask));
    }
    if (const GameWorld* world = worldOf(L); world != nullptr) {
        fire(L, trainerOf(L).refilter(*world, mask));
    }
}

/// A row's spell record, for a service row (not a header).
std::optional<db::RecordView> serviceRecord(lua_State* L, int index) {
    const auto* row = trainerOf(L).row(index);
    if (row == nullptr || row->spell < 0 || worldOf(L) == nullptr) {
        return std::nullopt;
    }
    return trainer::spellRecord(*worldOf(L), static_cast<std::uint32_t>(row->spell));
}

/// The service-type names (0x00593DB0): "available" 0, "unavailable" 1, "used" 2; 6 for anything else.
int serviceType(std::string_view name) {
    if (core::iequals(name, "available")) {
        return 0;
    }
    if (core::iequals(name, "unavailable")) {
        return 1;
    }
    return core::iequals(name, "used") ? 2 : 6;
}

/// The tradeskill groups' names (the GlobalStrings keys at 0x00A13E08 + 0x40 * key).
constexpr std::array<const char*, 4> kTradeskillGroups{
    nullptr,
    "TRADESKILL_SERVICE_STEP",
    "TRADESKILL_SERVICE_LEARN",
    "TRADESKILL_SERVICE_PASSIVE",
};

// GetNumTrainerServices() (orig: 0x00593D10): the visible rows.
int getNumTrainerServices(lua_State* L) {
    lua_pushnumber(L, trainerOf(L).visibleCount());
    return 1;
}

// GetTrainerServiceInfo(index) (orig: 0x00595090): name, subText (the rank), "header" / "available" / "unavailable"
// / "used", isExpanded (nil only for a collapsed header).
int getTrainerServiceInfo(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetTrainerServiceInfo(index)") - 1;
    const auto& frame = trainerOf(L);
    const auto* row = frame.row(index);
    const GameWorld* world = worldOf(L);
    if (row == nullptr || world == nullptr) {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnumber(L, 1);
        return 4;
    }
    if (row->spell >= 0) {
        const auto rec = trainer::spellRecord(*world, static_cast<std::uint32_t>(row->spell));
        pushText(L, rec ? rec->getString(Spell::kSpellName) : std::string_view(), rec.has_value());
        pushText(L, rec ? rec->getString(Spell::kRank) : std::string_view(), rec.has_value());
        // 0x00594260: 0 available, 2 used, anything else unavailable.
        const char* state = "unavailable";
        if (row->service.state == TrainerFrame::kAvailable) {
            state = "available";
        } else if (row->service.state == TrainerFrame::kUsed) {
            state = "used";
        }
        lua_pushstring(L, state);
        lua_pushnumber(L, 1);
        return 4;
    }
    // A header: the group's name (0x00594E80), "" for the subtext.
    if (frame.type() == TrainerFrame::kTradeskillType) {
        const char* key = row->group < kTradeskillGroups.size() ? kTradeskillGroups[row->group] : nullptr;
        pushText(L, key != nullptr ? owner(L).globalText(key) : std::string(), key != nullptr);
    } else {
        const std::string_view name = trainer::skillLineName(*world, row->group);
        pushText(L, name, !name.empty());
    }
    lua_pushstring(L, "");
    lua_pushstring(L, "header");
    const auto group = frame.headerGroup(index);
    lua::pushFlag(L, !group || !frame.groups()[static_cast<std::size_t>(*group)].collapsed);
    return 4;
}

// SelectTrainerService(index) (orig: 0x005943A0).
int selectTrainerService(lua_State* L) {
    trainerOf(L).select(lua::truncatedArg(L, 1, "Usage: SelectTrainerService(index)") - 1);
    return 0;
}

// GetTrainerSelectionIndex() (orig: 0x00594430): the selected row + 1, nil for none.
int getTrainerSelectionIndex(lua_State* L) {
    if (const auto index = trainerOf(L).selection()) {
        lua_pushnumber(L, *index + 1);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

// IsTradeskillTrainer() (orig: 0x00593D50).
int isTradeskillTrainer(lua_State* L) {
    lua::pushFlag(L, trainerOf(L).type() == TrainerFrame::kTradeskillType);
    return 1;
}

// GetTrainerGreetingText() (orig: 0x00593D90).
int getTrainerGreetingText(lua_State* L) {
    pushString(L, trainerOf(L).greeting());
    return 1;
}

/// The item a profession recipe makes (a tradeskill trainer's create-item spell, effect 0's item type).
std::uint32_t createdItem(lua_State* L, const db::RecordView& rec) {
    const std::uint32_t e = trainer::effect(rec, 0);
    const bool creates =
        e == trainer::kEffectCreateItem || e == trainer::kEffectCreateItem2 || e == trainer::kEffectCreateRandomItem;
    if (trainerOf(L).type() != TrainerFrame::kTradeskillType || !creates) {
        return 0;
    }
    return rec.getUInt32(Spell::kEffectItemType0);
}

// GetTrainerServiceIcon(index) (orig: 0x00595150): the recipe's item's icon, else the spell's icon.
int getTrainerServiceIcon(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetTrainerServiceIcon(index)") - 1;
    const auto rec = serviceRecord(L, index);
    const GameWorld* world = worldOf(L);
    if (rec) {
        if (const std::uint32_t item = createdItem(L, *rec); item != 0) {
            if (const auto* stats = world->item(item)) {
                pushString(L, std::format("Interface\\Icons\\{}", world->itemIcon(stats->displayId)));
                return 1;
            }
        }
        if (const auto view = world->spell(rec->getUInt32(Spell::kId)); view && !view->icon.empty()) {
            pushString(L, view->icon);
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

// GetTrainerServiceSkillLine(index) (orig: 0x005952F0): the skill line of the first effect that has one.
int getTrainerServiceSkillLine(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetTrainerServiceSkillLine(index)") - 1;
    const auto rec = serviceRecord(L, index);
    const GameWorld* world = worldOf(L);
    for (int i = 0; rec && i < 3; ++i) {
        const std::uint32_t e = trainer::effect(*rec, i);
        if (e == 0) {
            continue;
        }
        std::uint32_t line = 0;
        if (e == trainer::kEffectSkillStep) {
            line = trainer::miscValue(*rec, i);
        } else {
            std::uint32_t spell = rec->getUInt32(Spell::kId);
            if (e == trainer::kEffectLearnSpell && trainer::targetA(*rec, i) != trainer::kTargetPet) {
                spell = trainer::triggerSpell(*rec, i);
            }
            line = world->spellSkillLine(spell);
        }
        if (const std::string_view name = trainer::skillLineName(*world, line); !name.empty()) {
            pushString(L, name);
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

// GetTrainerServiceCost(index) (orig: 0x00594480): cost, profDialog, profButton.
int getTrainerServiceCost(lua_State* L) {
    const auto* row = trainerOf(L).row(lua::truncatedArg(L, 1, "Usage: GetTrainerServiceCost(index)") - 1);
    lua_pushnumber(L, row != nullptr ? row->service.cost : 0);
    lua_pushnumber(L, row != nullptr ? row->service.profDialog : 0);
    lua_pushnumber(L, row != nullptr ? row->service.profButton : 0);
    return 3;
}

// GetTrainerServiceLevelReq(index) (orig: 0x00594530).
int getTrainerServiceLevelReq(lua_State* L) {
    const auto* row = trainerOf(L).row(lua::truncatedArg(L, 1, "Usage: GetTrainerServiceLevelReq(index)") - 1);
    lua_pushnumber(L, row != nullptr ? row->service.level : 0);
    return 1;
}

// GetTrainerServiceSkillReq(index) (orig: 0x00595470): the skill's name, the value needed, whether we have it.
int getTrainerServiceSkillReq(lua_State* L) {
    const auto* row = trainerOf(L).row(lua::truncatedArg(L, 1, "Usage: GetTrainerServiceSkillReq(index)") - 1);
    const GameWorld* world = worldOf(L);
    const auto* self = world != nullptr ? world->objects().find(world->player()) : nullptr;
    if (row != nullptr && self != nullptr && row->service.skill != 0 && row->service.skillValue != 0) {
        const std::string_view name = trainer::skillLineName(*world, row->service.skill);
        if (!name.empty()) {
            const auto slot = trainer::skillSlot(*self, row->service.skill);
            pushString(L, name);
            lua_pushnumber(L, row->service.skillValue);
            lua::pushFlag(L, slot && trainer::skillValue(*self, *slot) >= static_cast<int>(row->service.skillValue));
            return 3;
        }
    }
    lua_pushnil(L);
    lua_pushnumber(L, 0);
    lua_pushnumber(L, 1);
    return 3;
}

// GetTrainerServiceNumAbilityReq(index) (orig: 0x005945B0): how many spells it needs.
int getTrainerServiceNumAbilityReq(lua_State* L) {
    const auto* row = trainerOf(L).row(lua::truncatedArg(L, 1, "Usage: GetTrainerServiceAbilityReq(index)") - 1);
    int n = 0;
    for (const std::uint32_t a : row != nullptr ? row->service.abilities : std::array<std::uint32_t, 3>{}) {
        n += static_cast<std::int32_t>(a) > 0 ? 1 : 0;
    }
    lua_pushnumber(L, n);
    return 1;
}

// GetTrainerServiceAbilityReq(index, abilityIndex) (orig: 0x005955E0): "name (rank)" and whether we know it.
int getTrainerServiceAbilityReq(lua_State* L) {
    constexpr const char* kUsage = "Usage: GetTrainerServiceAbilityReq(index)";
    const int index = lua::truncatedArg(L, 1, kUsage) - 1;
    const int ability = lua::truncatedArg(L, 2, kUsage) - 1;
    const auto* row = trainerOf(L).row(index);
    const GameWorld* world = worldOf(L);
    std::string text;
    bool has = true;
    if (row != nullptr && world != nullptr && ability >= 0 && ability < 3) {
        const std::uint32_t spell = row->service.abilities[static_cast<std::size_t>(ability)];
        if (const auto rec = trainer::spellRecord(*world, spell)) {
            const std::string_view name = rec->getString(Spell::kSpellName);
            const std::string_view rank = rec->getString(Spell::kRank);
            text = rank.empty() ? std::string(name) : std::format("{} ({})", name, rank);
            has = world->knowsSpell(spell, true);
        }
    }
    pushText(L, text, !text.empty());
    lua::pushFlag(L, has);
    return 2;
}

// GetTrainerServiceStepReq(index) (orig: 0x005957D0): the row's step requirement (+0x20) is never filled from the
// packet (0x006D12C0 zeroes it), so this is always nil, nil.
int getTrainerServiceStepReq(lua_State* L) {
    lua::truncatedArg(L, 1, "Usage: GetTrainerServiceStepReq(index)");
    lua_pushnil(L);
    lua_pushnil(L);
    return 2;
}

// GetTrainerServiceDescription(index) (orig: 0x005959D0): the spell's description with its codes filled in, else a
// recipe's item's description.
int getTrainerServiceDescription(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetTrainerServiceDescription(index)") - 1;
    const auto rec = serviceRecord(L, index);
    const GameWorld* world = worldOf(L);
    if (rec) {
        if (const std::string_view text = rec->getString(Spell::kDescription);
            !text.empty() && world->database() != nullptr) {
            pushString(
                L, formatSpellText(*world->database(), rec->getUInt32(Spell::kId), text, world->spellTextContext()));
            return 1;
        }
        if ((rec->getUInt32(Spell::kAttributes) & trainer::kAttrTradeskill) != 0) {
            if (const std::uint32_t item = createdItem(L, *rec); item != 0) {
                if (const auto* stats = world->item(item); stats != nullptr && !stats->description.empty()) {
                    pushString(L, stats->description);
                    return 1;
                }
            }
        }
    }
    lua_pushnil(L);
    return 1;
}

// IsTrainerServiceSkillStep(index) (orig: 0x00595B60): an effect raises a skill's tier.
int isTrainerServiceSkillStep(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: IsTrainerServiceSkillStep(index)") - 1;
    const auto rec = serviceRecord(L, index);
    bool step = false;
    for (int i = 0; rec && i < 3; ++i) {
        step = step || trainer::effect(*rec, i) == trainer::kEffectSkillStep;
    }
    lua::pushFlag(L, step);
    return 1;
}

// GetTrainerServiceStepIncrease(index) (orig: 0x00595C40): INCREASE_POTENTIAL with the skill and how far it raises
// it (the tier times 5; the step it would follow, +0x20, is never filled), for a service not used yet.
int getTrainerServiceStepIncrease(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetTrainerServiceStepIncrease(index)") - 1;
    const auto* row = trainerOf(L).row(index);
    const auto rec = serviceRecord(L, index);
    for (int i = 0; rec && row != nullptr && i < 3; ++i) {
        if (trainer::effect(*rec, i) != trainer::kEffectSkillStep) {
            continue;
        }
        const int tier = trainer::effectValue(*rec, i);
        const std::string_view name = trainer::skillLineName(*worldOf(L), trainer::miscValue(*rec, i));
        if (row->service.state == TrainerFrame::kUsed || tier == 0 || name.empty()) {
            break;
        }
        const std::string format = owner(L).globalText("INCREASE_POTENTIAL");
        const std::array args{std::string(name), std::to_string(tier * 5)};
        pushString(L, fillFormat(format, args));
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

// BuyTrainerService(index) (orig: 0x00595E60): one service, or with an index under 1 every visible one.
int buyTrainerService(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: BuyTrainerService(index)") - 1;
    GameWorld* world = worldOf(L);
    if (world == nullptr) {
        return 0;
    }
    const auto& frame = trainerOf(L);
    if (index < 0) {
        for (int i = 0; i < frame.visibleCount(); ++i) {
            frame.buy(*world, i); // orig: 0x00594E50
        }
        return 0;
    }
    frame.buy(*world, index);
    return 0;
}

/// The on/off/exclusive arguments both filter setters take, applied to `mask`'s bit `bit`.
std::uint32_t switchBit(lua_State* L, std::uint32_t mask, int bit, const char* missing) {
    if (lua_isnumber(L, 2) == 0) {
        lua::raise(L, "{}", missing);
    }
    const std::uint32_t one = bit < 32 ? 1U << bit : 0;
    if (static_cast<int>(lua_tonumber(L, 2)) == 0) {
        return mask & ~one;
    }
    if (lua_isnumber(L, 3) != 0 && static_cast<int>(lua_tonumber(L, 3)) != 0) {
        return one;
    }
    return mask | one;
}

// SetTrainerServiceTypeFilter("type", on/off[, exclusive]) (orig: 0x00595EC0): "all" shows every state.
int setTrainerServiceTypeFilter(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: SetTrainerServiceTypeFilter(\"type\", on/off [, exclusive])");
    }
    const std::string_view name = lua_tostring(L, 1);
    if (core::iequals(name, "all")) {
        setTypeFilter(L, 7);
        return 0;
    }
    const int type = serviceType(name);
    if (type == 6) {
        return lua::raise(L, "Bad service type in SetTrainerServiceTypeFilter");
    }
    setTypeFilter(L, switchBit(L, typeFilter(L), type, "Missing on/off parameter in SetTrainerServiceTypeFilter"));
    return 0;
}

// GetTrainerServiceTypeFilter("type") (orig: 0x00593E10).
int getTrainerServiceTypeFilter(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, "Usage: GetTrainerServiceTypeFilter(\"type\")");
    }
    const int type = serviceType(lua_tostring(L, 1));
    if (type == 6) {
        return lua::raise(L, "Bad service type in GetTrainerServiceTypeFilter");
    }
    lua::pushFlag(L, (typeFilter(L) & (1U << type)) != 0);
    return 1;
}

// SetTrainerSkillLineFilter(index[, on/off, exclusive]) (orig: 0x00596010): an index under 1 shows every group.
int setTrainerSkillLineFilter(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: SetTrainerSkillLineFilter(index [, on\\off, exclusive])") - 1;
    auto& frame = trainerOf(L);
    const GameWorld* world = worldOf(L);
    if (world == nullptr) {
        return 0;
    }
    if (index < 0) {
        fire(L, frame.setSkillLineFilter(*world, 0xFFFFFFFF, typeFilter(L)));
        return 0;
    }
    if (static_cast<std::size_t>(index) >= frame.groups().size()) {
        return lua::raise(L, "Bad skill line in SetTrainerSkillLineFilter");
    }
    const std::uint32_t mask =
        switchBit(L, frame.skillLineFilter(), index, "Missing on//off parameter in SetTrainerSkillLineFilter");
    fire(L, frame.setSkillLineFilter(*world, mask, typeFilter(L)));
    return 0;
}

// GetTrainerSkillLineFilter(index) (orig: 0x00593EB0): an index under 1 asks whether every group is shown.
int getTrainerSkillLineFilter(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetTrainerSkillLineFilter(index)") - 1;
    const auto& frame = trainerOf(L);
    const std::uint32_t mask = frame.skillLineFilter();
    const auto groups = static_cast<int>(frame.groups().size());
    if (index < 0) {
        bool all = true;
        for (int g = 0; g < groups; ++g) {
            all = all && g < 32 && (mask & (1U << g)) != 0;
        }
        lua::pushFlag(L, all);
        return 1;
    }
    if (index >= groups) {
        return lua::raise(L, "Bad skill line in GetTrainerSkillLineFilter");
    }
    lua::pushFlag(L, index < 32 && (mask & (1U << index)) != 0);
    return 1;
}

// GetTrainerSkillLines() (orig: 0x00594650): the groups' skill-line names (nil where SkillLine has none).
int getTrainerSkillLines(lua_State* L) {
    const auto& groups = trainerOf(L).groups();
    for (const auto& g : groups) {
        const std::string_view name = worldOf(L) != nullptr ? trainer::skillLineName(*worldOf(L), g.key) : "";
        pushText(L, name, !name.empty());
    }
    return static_cast<int>(groups.size());
}

/// Collapse/ExpandTrainerSkillLine (orig: 0x00596150 / 0x005961F0): a header's group, or every group for an index
/// under 1.
int collapseOrExpand(lua_State* L, bool expand, const char* usage, const char* bad) {
    const int index = lua::truncatedArg(L, 1, usage) - 1;
    auto& frame = trainerOf(L);
    const GameWorld* world = worldOf(L);
    if (world == nullptr) {
        return 0;
    }
    std::uint32_t mask = expand ? 0xFFFFFFFF : 0;
    if (index >= 0) {
        const auto group = frame.headerGroup(index);
        if (!group) {
            return lua::raise(L, "{}", bad);
        }
        const std::uint32_t bit = *group < 32 ? 1U << *group : 0;
        mask = expand ? frame.expanded() | bit : frame.expanded() & ~bit;
    }
    fire(L, frame.setExpanded(*world, mask, typeFilter(L)));
    return 0;
}

int collapseTrainerSkillLine(lua_State* L) {
    return collapseOrExpand(L, false, "Usage: CollapseTrainerSkillLine(index)",
                            "Bad skill line in CollapseTrainerSkillLine");
}

int expandTrainerSkillLine(lua_State* L) {
    return collapseOrExpand(L, true, "Usage: ExpandTrainerSkillLine(index)",
                            "Bad skill line in ExpandTrainerSkillLine");
}

// GetTrainerServiceItemLink(index) (orig: 0x00596290): a recipe's item's link.
int getTrainerServiceItemLink(lua_State* L) {
    const int index = lua::truncatedArg(L, 1, "Usage: GetTrainerServiceItemLink(index)") - 1;
    const auto rec = serviceRecord(L, index);
    const std::uint32_t item = rec ? createdItem(L, *rec) : 0;
    const auto* stats = item != 0 ? worldOf(L)->item(item) : nullptr;
    if (stats == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    pushString(L, itemLink(*stats, item, 0, 0, 0, 0));
    return 1;
}

// OpenTrainer() (orig: 0x00595040): asks the player itself for a list. CloseTrainer() (orig: 0x00594370).
int openTrainer(lua_State* L) {
    if (GameWorld* world = worldOf(L); world != nullptr && world->objects().find(world->player()) != nullptr) {
        world->trainerList(world->player());
    }
    return 0;
}

int closeTrainer(lua_State* L) {
    if (GameWorld* world = worldOf(L); world != nullptr) {
        fire(L, trainerOf(L).close(*world));
    }
    return 0;
}

constexpr auto kTrainerGlobals = std::to_array<luaL_Reg>({
    {.name = "OpenTrainer", .func = openTrainer},
    {.name = "CloseTrainer", .func = closeTrainer},
    {.name = "GetNumTrainerServices", .func = getNumTrainerServices},
    {.name = "GetTrainerServiceInfo", .func = getTrainerServiceInfo},
    {.name = "SelectTrainerService", .func = selectTrainerService},
    {.name = "IsTradeskillTrainer", .func = isTradeskillTrainer},
    {.name = "GetTrainerSelectionIndex", .func = getTrainerSelectionIndex},
    {.name = "GetTrainerGreetingText", .func = getTrainerGreetingText},
    {.name = "GetTrainerServiceIcon", .func = getTrainerServiceIcon},
    {.name = "GetTrainerServiceSkillLine", .func = getTrainerServiceSkillLine},
    {.name = "GetTrainerServiceCost", .func = getTrainerServiceCost},
    {.name = "GetTrainerServiceLevelReq", .func = getTrainerServiceLevelReq},
    {.name = "GetTrainerServiceSkillReq", .func = getTrainerServiceSkillReq},
    {.name = "GetTrainerServiceNumAbilityReq", .func = getTrainerServiceNumAbilityReq},
    {.name = "GetTrainerServiceAbilityReq", .func = getTrainerServiceAbilityReq},
    {.name = "GetTrainerServiceStepReq", .func = getTrainerServiceStepReq},
    {.name = "GetTrainerServiceDescription", .func = getTrainerServiceDescription},
    {.name = "IsTrainerServiceSkillStep", .func = isTrainerServiceSkillStep},
    {.name = "GetTrainerServiceStepIncrease", .func = getTrainerServiceStepIncrease},
    {.name = "BuyTrainerService", .func = buyTrainerService},
    {.name = "SetTrainerServiceTypeFilter", .func = setTrainerServiceTypeFilter},
    {.name = "SetTrainerSkillLineFilter", .func = setTrainerSkillLineFilter},
    {.name = "GetTrainerServiceTypeFilter", .func = getTrainerServiceTypeFilter},
    {.name = "GetTrainerSkillLineFilter", .func = getTrainerSkillLineFilter},
    {.name = "GetTrainerSkillLines", .func = getTrainerSkillLines},
    {.name = "CollapseTrainerSkillLine", .func = collapseTrainerSkillLine},
    {.name = "ExpandTrainerSkillLine", .func = expandTrainerSkillLine},
    {.name = "GetTrainerServiceItemLink", .func = getTrainerServiceItemLink},
});

} // namespace

void FrameScript::registerTrainerApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kTrainerGlobals); }

} // namespace ow::ui
