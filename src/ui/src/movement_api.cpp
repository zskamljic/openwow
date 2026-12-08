/// @file movement_api.cpp
/// The movement functions FrameXML's bindings call (T-0341): MOVEFORWARD runs MoveForwardStart on the key's down
/// and MoveForwardStop on its up, and so on. Each sets or clears a bit of the input control
/// (environment.input, input_control.hpp), which the host's player controller reads every frame. The client's
/// table 0x00AD1938 (MoveForwardStart 0x005FC200, ...) and the stand and target functions of 0x00AC80B0;
/// docs/re/bindings.md.
///
/// Each of the client's functions first asks 0x005191C0 whether the calling code may use a protected function
/// (tainted addon code gets ADDON_ACTION_FORBIDDEN, T-0101). The check is in the registration wrapper
/// (lua_helpers.hpp), so all of these entries refuse tainted calls before changing any input flag.

#include "lua_helpers.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/object/unit.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/input_control.hpp"
#include "ow/ui/inventory.hpp"

#include <array>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string_view>

namespace ow::ui {

namespace {

namespace uf = net::uf;
using lua::flagArg;
using lua::owner;

InputControl& inputOf(lua_State* L) { return owner(L).environment().input; }

// The active player's unit, or null (orig: ObjectManager_FindByGuid on the active player's guid, type mask 8).
const object::Object* playerOf(lua_State* L) {
    const GameWorld* world = owner(L).environment().world;
    if (world == nullptr) {
        return nullptr;
    }
    const auto* unit = world->objects().find(world->player());
    return unit != nullptr && object::isUnit(*unit) ? unit : nullptr;
}

// MoveForwardStart and the others that only set or clear one bit (orig: 0x005FC200, ...). The client then
// updates the mover from the flags (0x005FBBC0); our player controller reads them each frame.
template <std::uint32_t Flag> int start(lua_State* L) {
    inputOf(L).set(Flag);
    return 0;
}
template <std::uint32_t Flag> int stop(lua_State* L) {
    inputOf(L).clear(Flag);
    return 0;
}

// JumpOrAscendStart() (orig: 0x005FBF80): sets the ascend bit, which swims and flies up while held. On land the
// client jumps on the press (0x0072EB80); our player controller jumps from the bit.
int jumpOrAscendStart(lua_State* L) {
    if (playerOf(L) != nullptr) {
        inputOf(L).set(InputControl::kAscend);
    }
    return 0;
}

// ToggleAutoRun() (orig: 0x005FC190): the autorun bit flips.
int toggleAutoRun(lua_State* L) {
    InputControl& input = inputOf(L);
    if (input.has(InputControl::kAutoRun)) {
        input.clear(InputControl::kAutoRun);
    } else {
        input.set(InputControl::kAutoRun);
    }
    return 0;
}

constexpr std::uint8_t kStandStateDead = 7;

// ToggleRun() (orig: 0x005FAAE0): walking and running swap for a living player (UNIT_FIELD_HEALTH above 0, and
// 0x005FA9E0: not in the dead stand state). The client also refuses it on a vehicle without seat flag 0x400, when
// 0x0074BA40 answers, and with the movement flags 0x100A00 (0x005FA9E0); openwow has no vehicles, and the movement
// flags are the player controller's, so those are not tested here.
int toggleRun(lua_State* L) {
    const auto* player = playerOf(L);
    if (player != nullptr && static_cast<std::int32_t>(player->u32(uf::UNIT_FIELD_HEALTH)) > 0 &&
        player->byte(uf::UNIT_FIELD_BYTES_1, 0) != kStandStateDead) {
        inputOf(L).toggleWalk();
    }
    return 0;
}

// SitStandOrDescendStart() (orig: Script_SitStandOrDescendStart @ 0x0051B1D0): sets the descend bit (0x005FC0F0),
// then asks to sit when standing (UNIT_FIELD_BYTES_1 byte 0 is 0) and to stand otherwise. The client skips the
// stand state while flying (movement flag 0x2000000); openwow does not fly yet (T-0203).
int sitStandOrDescendStart(lua_State* L) {
    const auto* player = playerOf(L);
    if (player == nullptr) {
        return 0;
    }
    inputOf(L).set(InputControl::kDescend);
    owner(L).environment().world->requestStandState(player->byte(uf::UNIT_FIELD_BYTES_1, 0) == 0 ? 1 : 0);
    return 0;
}

// ToggleSheath() (orig: 0x0051A6B0): the active player's 0x006E23A0, which refuses or draws/puts away its weapons with
// their arm animations. Nothing without a player; returns nothing.
int toggleSheath(lua_State* L) {
    if (playerOf(L) != nullptr) {
        owner(L).environment().world->toggleSheath();
    }
    return 0;
}

// ClearTarget() (orig: Script_ClearTarget @ 0x00525FC0): 1 when there was a target, else nil.
int clearTarget(lua_State* L) {
    GameWorld* world = owner(L).environment().world;
    lua::pushFlag(L, world != nullptr && world->clearTarget());
    return 1;
}

// FlipCameraYaw(degrees) (orig: 0x005FF2C0): the camera turned by that many degrees (0x009E2B40: pi/180).
int flipCameraYaw(lua_State* L) {
    if (lua_isnumber(L, 1) == 0) {
        return lua::raise(L, "Usage: FlipCameraYaw(degrees)");
    }
    if (GameWorld* world = lua::worldOf(L)) {
        world->turnCamera(static_cast<float>(lua_tonumber(L, 1)) * std::numbers::pi_v<float> / 180.0f);
    }
    return 0;
}

// TargetUnit("unit"|"name"[, exact]) (orig: 0x00525A30): the token, else the nearest unit of that name
// (GameUI_ResolveUnitByTokenOrName 0x00520190, type mask 8, any unit), becomes the target when it is a unit we have
// or a member of our group (0x005259E0 -> GameUI_SetTarget 0x00524BF0). Not done: the raid's out-of-sight members
// (0x00573200).
int targetUnit(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return 0;
    }
    // Script_TargetUnit @ 0x00525A30: 0x0084E0E0 gives "" for a missing argument, and 0x00520190 resolves
    // an empty token with emptyIsTarget=1 - so TargetUnit() with no name targets the current target.
    const char* text = lua_tostring(L, 1);
    const std::string_view name = text != nullptr ? text : "";
    const bool exact = flagArg(L, 2);
    std::uint64_t guid = 0;
    if (const UnitToken token = resolveUnit(*world, name.empty() ? std::string_view("target") : name); token.valid) {
        guid = token.guid;
    } else {
        // The client passes type mask 8, Tab mode 0, FLT_MAX as the starting score and 1 for
        // arenaFriendsOnly (not modelled: no arena state).
        guid = unitByName(*world, name, 0x8, 0, exact);
    }
    const auto party = world->partyMembers();
    if (guid != 0 &&
        (world->objects().find(guid) != nullptr || std::ranges::contains(party, guid, &net::PartyMember::guid))) {
        world->setTarget(guid);
    }
    return 0;
}

// TargetNearest(0), TargetNearestEnemy(1), TargetNearestEnemyPlayer(2), TargetNearestFriend(3),
// TargetNearestFriendPlayer(4), TargetNearestPartyMember(5), TargetNearestRaidMember(6) @ 0x00525A90..0x00525C00:
// each reads its optional `reverse` flag and calls GameUI_TabTarget(reverse, mode) 0x00524FC0. The first six
// also clear the running macro's 0x20 bit; our macros do not keep that bit (T-0101/T-0341).
template <int Mode> int targetNearest(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->targetNearest(Mode, flagArg(L, 1));
    }
    return 0;
}

// TargetLastTarget/LastEnemy/LastFriend @ 0x00525D70/0x00525DF0/0x00525E50: the previous target slots.
int targetLastTarget(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->targetLastTarget();
    }
    return 0;
}
int targetLastEnemy(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->targetLastEnemy();
    }
    return 0;
}
int targetLastFriend(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->targetLastFriend();
    }
    return 0;
}

// IsMounted() (orig: 0x006125A0): 1 on a mount, else nil.
int isMounted(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushFlag(L, world != nullptr && world->mounted());
    return 1;
}

// Dismount() (orig: 0x0051D170): off the mount (GameWorld::dismount); nothing returned.
int dismount(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->dismount();
    }
    return 0;
}

// IsSwimming/IsFalling (orig: 0x006124A0 / 0x00612430): the active player's movement flags
// 0x200000 (swimming) and 0x1000 (falling, unless rooted, 0x800); 1 or nil.
int isSwimming(lua_State* L) {
    const object::Object* player = playerOf(L);
    const auto movement = player != nullptr ? player->movement() : std::nullopt;
    lua::pushFlag(L, movement.has_value() && (movement->flags & net::movement_flag::Swimming) != 0);
    return 1;
}
int isFalling(lua_State* L) {
    const object::Object* player = playerOf(L);
    const auto movement = player != nullptr ? player->movement() : std::nullopt;
    const bool falling = movement.has_value() && (movement->flags & net::movement_flag::Falling) != 0 &&
                         (movement->flags & net::movement_flag::Root) == 0;
    lua::pushFlag(L, falling);
    return 1;
}

// GetPlayerFacing (orig: 0x0060A490): the active camera's unit facing, or the camera's own +0x11c
// when it has no unit. Ours takes the local player's last movement orientation, or 0 without one.
int getPlayerFacing(lua_State* L) {
    const object::Object* player = playerOf(L);
    lua_pushnumber(L, player != nullptr ? player->orientation() : 0.0);
    return 1;
}

// SpellIsTargeting() (orig: 0x007FDCD0): 1 while a cast waits for its target (g_spellPendingCast), else nil.
int spellIsTargeting(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    lua::pushFlag(L, world != nullptr && world->spellTargeting());
    return 1;
}

// ReplaceEnchant() (orig: 0x005167A0): the item REPLACE_ENCHANT asked about goes to the waiting spell
// (Spell_C_ApplyPendingTarget 0x0080BC80, without 0x005210D0's checks); nothing when it is gone or nothing waits.
int replaceEnchant(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->replaceEnchant();
    }
    return 0;
}

// BindEnchant() (orig: 0x00522F70): BIND_ENCHANT said yes; the item goes to Spell_C_TargetItem again with its prompts
// passed (0x005210D0(item, 1)).
int bindEnchant(lua_State* L) {
    if (GameWorld* world = lua::worldOf(L)) {
        world->confirmItemTarget();
    }
    return 0;
}

// EndBoundTradeable("type") (orig: 0x005233D0): "itemenchant" as BindEnchant, "spellenchant" casts the weapon spell
// that asked again (Spell_C_CastSpellAsPlayer with its prompt passed). Not done: its third type, which ends a trade
// (0x005C4FF0; nothing we have asks it).
int endBoundTradeable(lua_State* L) {
    if (lua_isstring(L, 1) == 0) {
        return lua::raise(L, R"(Usage: EndBoundTradeable("type"))");
    }
    const std::string_view type = lua_tostring(L, 1);
    if (GameWorld* world = lua::worldOf(L)) {
        if (type == "itemenchant") {
            world->confirmItemTarget();
        } else if (type == "spellenchant") {
            world->castSpellEnchant();
        }
    }
    return 0;
}

// EndRefund(choice) (orig: 0x00523370): 1 as BindEnchant; 2 ends a trade (0x005C4FF0, not done). Nothing we have asks
// END_REFUND yet (docs/re/spell-rules.md "Item targets").
int endRefund(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world != nullptr && lua_isnumber(L, 1) != 0 && static_cast<int>(lua_tonumber(L, 1)) == 1) {
        world->confirmItemTarget();
    }
    return 0;
}

// SpellTargetItem(itemID|"name"|"itemlink") (orig: 0x008007E0): while the waiting spell takes an item (pending bits
// 0x4010), a carried copy of the item (Inventory_FindByEntry 0x00754A20; a name or link through 0x00754AF0) is clicked
// (Spell_C_TargetItem). Its Script_CheckProtected(2) is conditional on CSimpleTop+0x1250, which our client leaves in
// the allowed state, so tainted calls are not refused (T-0101).
int spellTargetItem(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    std::uint32_t entry = 0;
    if (lua_type(L, 1) == LUA_TNUMBER) {
        entry = static_cast<std::uint32_t>(lua_tonumber(L, 1));
    } else if (lua_isstring(L, 1) != 0) {
        entry = world != nullptr ? itemByName(*world, lua_tostring(L, 1)) : 0;
    } else {
        return lua::raise(L, R"(Usage: SpellTargetItem(itemID|"name"|"itemlink"))");
    }
    if (world == nullptr || !world->spellCanTargetItem() || entry == 0) {
        return 0;
    }
    if (const object::Object* item = carriedItem(*world, entry)) {
        world->spellTargetItem(item->guid());
    }
    return 0;
}

// SpellStopTargeting() (orig: Script_SpellStopTargeting @ 0x00809E30): a cast waiting for its target is dropped
// (0x00806200); 1 when there was one, else nil.
int spellStopTargeting(lua_State* L) {
    GameWorld* world = owner(L).environment().world;
    lua::pushFlag(L, world != nullptr && world->stopTargeting());
    return 1;
}

// FollowUnit("unit"[, exactMatch]) (orig: Script_FollowUnit @ 0x005224C0): follows a unit token (none or "": the
// target) or a player by name (click-to-move action 3); the refusals are game errors, which GameWorld::followUnit
// makes. Nothing returns.
int followUnit(lua_State* L) {
    GameWorld* world = owner(L).environment().world;
    if (world == nullptr) {
        return 0;
    }
    const char* text = lua_tostring(L, 1);
    const std::string_view unit = text != nullptr ? text : "";
    // 0x00520190 resolves with emptyIsTarget set: "/follow" alone follows the target.
    const UnitToken token = resolveUnit(*world, unit.empty() ? std::string_view("target") : unit);
    if (token.valid) {
        world->followUnit(unit, token.guid != kNoUnit ? token.guid : 0);
        return 0;
    }
    // Not a token: a name, first among the players we can assist (0x10, Tab mode 3), then among all units (8,
    // mode 0); the second argument asks for the whole name rather than its start.
    const bool exact = lua_toboolean(L, 2) != 0;
    std::uint64_t guid = unitByName(*world, unit, 0x10, 3, exact);
    if (guid == 0) {
        guid = unitByName(*world, unit, 0x8, 0, exact);
    }
    world->followUnit(unit, guid != 0 ? std::optional<std::uint64_t>(guid) : std::nullopt);
    return 0;
}

// PitchUp/Down set their bits as the client's do; our player controller does not pitch from the keys yet (it
// pitches with the mouse while swimming).
constexpr auto kMovementGlobals = std::to_array<luaL_Reg>({
    {.name = "JumpOrAscendStart", .func = jumpOrAscendStart},
    {.name = "AscendStop", .func = stop<InputControl::kAscend>},   // orig: 0x005FC0A0
    {.name = "DescendStop", .func = stop<InputControl::kDescend>}, // orig: 0x005FC140
    {.name = "ToggleRun", .func = toggleRun},
    {.name = "ToggleAutoRun", .func = toggleAutoRun},
    {.name = "MoveForwardStart", .func = start<InputControl::kForward>},     // orig: 0x005FC200
    {.name = "MoveForwardStop", .func = stop<InputControl::kForward>},       // orig: 0x005FC250
    {.name = "MoveBackwardStart", .func = start<InputControl::kBackward>},   // orig: 0x005FC290
    {.name = "MoveBackwardStop", .func = stop<InputControl::kBackward>},     // orig: 0x005FC2E0
    {.name = "TurnLeftStart", .func = start<InputControl::kTurnLeft>},       // orig: 0x005FC320
    {.name = "TurnLeftStop", .func = stop<InputControl::kTurnLeft>},         // orig: 0x005FC360
    {.name = "TurnRightStart", .func = start<InputControl::kTurnRight>},     // orig: 0x005FC3B0
    {.name = "TurnRightStop", .func = stop<InputControl::kTurnRight>},       // orig: 0x005FC3F0
    {.name = "StrafeLeftStart", .func = start<InputControl::kStrafeLeft>},   // orig: 0x005FC440
    {.name = "StrafeLeftStop", .func = stop<InputControl::kStrafeLeft>},     // orig: 0x005FC490
    {.name = "StrafeRightStart", .func = start<InputControl::kStrafeRight>}, // orig: 0x005FC4D0
    {.name = "StrafeRightStop", .func = stop<InputControl::kStrafeRight>},   // orig: 0x005FC520
    {.name = "PitchUpStart", .func = start<InputControl::kPitchUp>},         // orig: 0x005FC8E0
    {.name = "PitchUpStop", .func = stop<InputControl::kPitchUp>},           // orig: 0x005FC570
    {.name = "PitchDownStart", .func = start<InputControl::kPitchDown>},     // orig: 0x005FC920
    {.name = "PitchDownStop", .func = stop<InputControl::kPitchDown>},       // orig: 0x005FC5C0
    {.name = "SitStandOrDescendStart", .func = sitStandOrDescendStart},
    {.name = "ToggleSheath", .func = toggleSheath},
    {.name = "ClearTarget", .func = clearTarget},
    {.name = "FollowUnit", .func = followUnit},
    {.name = "SpellStopTargeting", .func = spellStopTargeting},
    {.name = "SpellIsTargeting", .func = spellIsTargeting},
    {.name = "IsMounted", .func = isMounted},
    {.name = "IsSwimming", .func = isSwimming},
    {.name = "IsFalling", .func = isFalling},
    {.name = "GetPlayerFacing", .func = getPlayerFacing},
    {.name = "FlipCameraYaw", .func = flipCameraYaw},
    {.name = "TargetUnit", .func = targetUnit},                      // orig: 0x00525A30
    {.name = "TargetNearest", .func = targetNearest<0>},             // orig: 0x00525A90
    {.name = "TargetNearestEnemy", .func = targetNearest<1>},        // orig: 0x00525AD0
    {.name = "TargetNearestEnemyPlayer", .func = targetNearest<2>},  // orig: 0x00525B10
    {.name = "TargetNearestFriend", .func = targetNearest<3>},       // orig: 0x00525B50
    {.name = "TargetNearestFriendPlayer", .func = targetNearest<4>}, // orig: 0x00525B90
    {.name = "TargetNearestPartyMember", .func = targetNearest<5>},  // orig: 0x00525BD0
    {.name = "TargetNearestRaidMember", .func = targetNearest<6>},   // orig: 0x00525C00
    {.name = "TargetLastTarget", .func = targetLastTarget},          // orig: 0x00525D70
    {.name = "TargetLastEnemy", .func = targetLastEnemy},            // orig: 0x00525DF0
    {.name = "TargetLastFriend", .func = targetLastFriend},          // orig: 0x00525E50
    {.name = "Dismount", .func = dismount},
    {.name = "ReplaceEnchant", .func = replaceEnchant},
    {.name = "BindEnchant", .func = bindEnchant},
    {.name = "EndBoundTradeable", .func = endBoundTradeable},
    {.name = "EndRefund", .func = endRefund},
    {.name = "SpellTargetItem", .func = spellTargetItem},
});

} // namespace

void FrameScript::registerMovementApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kMovementGlobals); }

} // namespace ow::ui
