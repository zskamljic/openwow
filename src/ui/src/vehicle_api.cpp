/// @file vehicle_api.cpp
/// The vehicle functions FrameXML's player frame, vehicle menu bar and unit frames ask (T-0359), over
/// ui::GameWorld's seat and active mover. docs/re/vehicles.md.

#include "lua_helpers.hpp"

#include "ow/ui/game_world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace ow::ui {

namespace {

// VehicleSeat.dbc flags the Lua functions test.
constexpr std::uint32_t kSeatCanEnterOrExit = 0x02000000;
constexpr std::uint32_t kSeatControlSeat = 0x00000800;
constexpr std::uint32_t kSeatHasVehicleUi = 0x20000000;
constexpr std::uint32_t kSeatCanSwitch = 1U << 0x1A;
constexpr std::uint32_t kSeatEjectable = 0x20;

std::optional<GameWorld::VehicleSeatState> seatOf(lua_State* L, const char* token) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return std::nullopt;
    }
    const auto unit = resolveUnit(*world, token);
    return unit.valid && unit.guid != 0 ? world->vehicleSeat(unit.guid) : std::nullopt;
}

// orig: 0x005FB560 - the active mover exists, our player sits on a vehicle (state 3), the mover is that vehicle or
// our player, and our seat's flags have `mask`.
bool canExit(lua_State* L, std::uint32_t mask) {
    const GameWorld* world = lua::worldOf(L);
    if (world == nullptr) {
        return false;
    }
    const auto mover = world->activeMover();
    const auto me = world->player();
    if (mover == 0 || world->objects().find(mover) == nullptr) {
        return false;
    }
    const auto seat = world->vehicleSeat(me);
    return seat && seat->seated && (mover == seat->vehicle || mover == me) && (seat->seatFlags & mask) != 0;
}

// UnitInVehicle("unit") (orig: 0x006133D0): 1 for a unit seated on a vehicle (passenger state 3), else nil. Units of
// the group not in sight answer from the party data (0x00513C30, flag 0x200); there is no group yet.
int unitInVehicle(lua_State* L) {
    const char* token = lua::checkString(L, 1, "Usage: UnitInVehicle(\"unit\")");
    const auto seat = seatOf(L, token);
    return lua::pushFlag(L, seat && seat->seated);
}

// UnitUsingVehicle("unit") (orig: 0x006134A0): as UnitInVehicle, but any passenger state (entering too).
int unitUsingVehicle(lua_State* L) {
    const char* token = lua::checkString(L, 1, "Usage: UnitUsingVehicle(\"unit\")");
    return lua::pushFlag(L, seatOf(L, token).has_value());
}

// UnitHasVehicleUI("unit") (orig: 0x00613740 over 0x00613600): the unit's seat has VehicleSeat flag 0x20000000.
int unitHasVehicleUi(lua_State* L) {
    const char* token = lua_tostring(L, 1);
    const auto seat = token != nullptr ? seatOf(L, token) : std::nullopt;
    lua::pushBoolean(L, seat && (seat->seatFlags & kSeatHasVehicleUi) != 0);
    return 1;
}

// CanExitVehicle() (orig: 0x005FB9C0): 0x005FB560 with the seat flag 0x02000000.
int canExitVehicle(lua_State* L) { return lua::pushFlag(L, canExit(L, kSeatCanEnterOrExit)); }

// UnitVehicleSkin("unit") (orig: 0x006137D0): the seat's skin name. Without a seat record the function pushes
// nothing at all, so Lua reads nil and `select('#', ...)` is 0.
int unitVehicleSkin(lua_State* L) {
    const char* token = lua::checkString(L, 1, R"(Usage: UnitVehicleSkin("unit"))");
    const auto seat = seatOf(L, token);
    if (!seat) {
        return 0;
    }
    lua_pushstring(L, vehicleSkinName(seat->skin));
    return 1;
}

// UnitInVehicleControlSeat("unit") (orig: 0x00613700): the seat flag 0x800 as a Lua boolean - 0x0084E4D0 is
// lua_pushboolean (the same helper pushes UnitControllingVehicle's answer and IsPossessBarVisible's).
int unitInVehicleControlSeat(lua_State* L) {
    const char* token = lua::checkString(L, 1, R"(Usage: UnitInVehicleControlSeat("unit"))");
    const auto seat = seatOf(L, token);
    lua::pushBoolean(L, seat && (seat->seatFlags & kSeatControlSeat) != 0);
    return 1;
}

// UnitControllingVehicle("unit") (orig: 0x00613570): true only for a unit at passenger state 3 whose transport is
// the vehicle it controls (the client's unit +0x34). The seat's `controlling` bit is that comparison, in HudWorld.
int unitControllingVehicle(lua_State* L) {
    const char* token = lua::checkString(L, 1, R"(Usage: UnitControllingVehicle("unit"))");
    const auto seat = seatOf(L, token);
    lua::pushBoolean(L, seat && seat->seated && seat->controlling);
    return 1;
}

// UnitVehicleSeatCount("unit") (orig: 0x00613830 -> FUN_00757470 0x00757470): the kit's passenger words at
// +0x18..+0x34 are Vehicle.dbc's seat ids, and the count is how many are nonzero. Openwow has no child vehicles
// to recurse into. FUN_0074C650 0x0074C650 resolves the kit; 0 without one.
int unitVehicleSeatCount(lua_State* L) {
    const char* token = lua::checkString(L, 1, R"(Usage: UnitVehicleSeatCount("unit"))");
    const auto seat = seatOf(L, token);
    lua_pushnumber(L, seat && seat->seated ? seat->seatCount : 0.0);
    return 1;
}

// UnitVehicleSeatInfo("unit", index) (orig: 0x006138C0 -> FUN_007579E0 0x007579E0): five answers for each
// kit seat with a nonzero Vehicle.dbc id; no values for any other index. FUN_00757550 0x00757550 walks the
// kit in seat order, so an unoccupied seat names the vehicle itself. FUN_00757550's control type is "None"
// without flag 0x800, else "Root" (there are no child vehicles in openwow). The third answer is nil; the last
// two are booleans: +0xB4 0x20 and +4 bit 26.
int unitVehicleSeatInfo(lua_State* L) {
    const char* token = lua::checkString(L, 1, R"(Usage: UnitVehicleSeatInfo("unit", index))");
    const int index = lua::checkInt(L, 2, R"(Usage: UnitVehicleSeatInfo("unit", index))");
    const auto seat = seatOf(L, token);
    if (!seat || !seat->seated || index < 1 || std::cmp_greater(index, seat->seatCount)) {
        return 0;
    }
    const auto i = static_cast<std::size_t>(index - 1);
    const auto flags = seat->kitSeatFlags[i];
    lua_pushstring(L, (flags & kSeatControlSeat) != 0 ? "Root" : "None");
    std::string name;
    if (i == seat->seatIndex) {
        name = seat->name;
    } else if (const GameWorld* world = lua::worldOf(L); world != nullptr) {
        const auto* vehicle = world->objects().find(seat->vehicle);
        if (vehicle != nullptr) {
            name = world->name(*vehicle);
        }
    }
    lua_pushstring(L, name.c_str());
    lua::returnNil(L);
    lua::pushBoolean(L, (seat->kitSeatFlags2[i] & kSeatEjectable) != 0);
    lua::pushBoolean(L, (flags & kSeatCanSwitch) != 0);
    return 5;
}

// IsVehicleAimAngleAdjustable / IsVehicleAimPowerAdjustable (orig: 0x005F9F70 / 0x005F9FE0): the controlled
// unit's kit is Vehicle.dbc's record at kit +0xC; its Flags +4 bits 0x400 and 0x800 enable the two bars. A
// unit without that kit, and the original's Stampy with flags 0x4008E002, push one nil (0x0084E280). With the
// bit set the client pushes the number 1 (not a boolean).
int vehicleAimAdjustable(lua_State* L, std::uint32_t bit) {
    const GameWorld* world = lua::worldOf(L);
    const auto seat = world != nullptr ? world->vehicleSeat(world->player()) : std::nullopt;
    if (seat && seat->seated && seat->controlling && (seat->vehicleFlags & bit) != 0) {
        lua_pushnumber(L, 1.0);
    } else {
        lua::returnNil(L);
    }
    return 1;
}

int isVehicleAimAngleAdjustable(lua_State* L) { return vehicleAimAdjustable(L, 0x400); }
int isVehicleAimPowerAdjustable(lua_State* L) { return vehicleAimAdjustable(L, 0x800); }

// IsPossessBarVisible() (orig: 0x005A8820): the vehicle ride's aura hides the possess bar, so this is the player's
// possess-aura check (HudWorld::possessBarVisible) and not a function of the seat alone.
int isPossessBarVisible(lua_State* L) {
    const GameWorld* world = lua::worldOf(L);
    return world != nullptr && world->possessBarVisible() ? lua::returnTrue(L) : lua::returnFalse(L);
}

// VehicleExit() (orig: 0x005FB660): with an active mover, refused unless CanExitVehicle would say 1 (GameError 0x30,
// ERR_SPELL_FAILED_S with SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW, whose text it shows), else the request 0x0074C7F0
// (Session::exitVehicle).
int vehicleExit(lua_State* L) {
    GameWorld* world = lua::worldOf(L);
    if (world == nullptr || world->activeMover() == 0 || world->objects().find(world->activeMover()) == nullptr) {
        return 0;
    }
    if (!canExit(L, kSeatCanEnterOrExit)) {
        world->postChatLine(uiErrorLine("SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW"));
        return 0;
    }
    const auto seat = world->vehicleSeat(world->player());
    world->exitVehicle(seat ? seat->seatFlags : 0);
    return 0;
}

constexpr auto kVehicleGlobals = std::to_array<luaL_Reg>({
    {.name = "UnitInVehicle", .func = unitInVehicle},
    {.name = "UnitUsingVehicle", .func = unitUsingVehicle},
    {.name = "UnitHasVehicleUI", .func = unitHasVehicleUi},
    {.name = "UnitVehicleSkin", .func = unitVehicleSkin},
    {.name = "UnitInVehicleControlSeat", .func = unitInVehicleControlSeat},
    {.name = "UnitControllingVehicle", .func = unitControllingVehicle},
    {.name = "UnitVehicleSeatCount", .func = unitVehicleSeatCount},
    {.name = "UnitVehicleSeatInfo", .func = unitVehicleSeatInfo},
    {.name = "IsVehicleAimAngleAdjustable", .func = isVehicleAimAngleAdjustable},
    {.name = "IsVehicleAimPowerAdjustable", .func = isVehicleAimPowerAdjustable},
    {.name = "IsPossessBarVisible", .func = isPossessBarVisible},
    {.name = "CanExitVehicle", .func = canExitVehicle},
    {.name = "VehicleExit", .func = vehicleExit},
});

} // namespace

void FrameScript::registerVehicleApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kVehicleGlobals); }

} // namespace ow::ui
