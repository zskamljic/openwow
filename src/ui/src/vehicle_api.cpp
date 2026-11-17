/// @file vehicle_api.cpp
/// The vehicle functions FrameXML's player frame, vehicle menu bar and unit frames ask (T-0359), over
/// ui::GameWorld's seat and active mover. docs/re/vehicles.md.

#include "lua_helpers.hpp"

#include "ow/ui/game_world.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace ow::ui {

namespace {

// VehicleSeat.dbc flags the Lua functions test.
constexpr std::uint32_t kSeatCanEnterOrExit = 0x02000000;
constexpr std::uint32_t kSeatHasVehicleUi = 0x20000000;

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
    {.name = "CanExitVehicle", .func = canExitVehicle},
    {.name = "VehicleExit", .func = vehicleExit},
});

} // namespace

void FrameScript::registerVehicleApi() { lua::setFunctions(state(), LUA_GLOBALSINDEX, *this, kVehicleGlobals); }

} // namespace ow::ui
