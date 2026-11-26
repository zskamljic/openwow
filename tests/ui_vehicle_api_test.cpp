/// @file ui_vehicle_api_test.cpp
/// The vehicle Lua state and the four enter/exit events (T-0460): what VehicleMenuBar.lua and PlayerFrame.lua
/// read of the player's seat, and the argument order of FUN_00748810 0x00748810 / FUN_00749650 0x00749650.
/// docs/re/vehicles.md.
#include "ui_fixture.hpp"

#include "test_env.hpp"

#include "ow/net/update_fields.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/load_log.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using ow::test::UiFixture;
using ow::ui::EventArg;
using ow::ui::GameWorld;
using SeatState = GameWorld::VehicleSeatState;

namespace {

constexpr std::uint64_t kPlayer = 0x11;
constexpr std::uint64_t kVehicle = 0xF150006F34007622ULL;

// Stampy's driver seat (VehicleSeat.dbc 1705): Flags 0x6200080B has control 0x800 and vehicle UI 0x20000000, but
// not bit 26 (0x04000000) that UnitVehicleSeatInfo's last answer reads. Field 45 at +0xB4 is 0x10 in the DBC (not
// ejectable), and +0xB0's skin is 0 ("Natural"). Vehicle.dbc 121's flags are 0x4008E002; seats are 1705/1706.
// Verified with owtool's dump.
constexpr std::uint32_t kSeatFlags = 0x6200080B;

struct VehicleWorld : GameWorld {
    ow::object::ObjectManager manager;
    std::optional<VehicleSeatState> seat;
    bool possess = false;
    std::uint64_t mover = 0;
    std::vector<VehicleEvent> events;
    std::vector<std::uint32_t> exits;

    VehicleWorld() {
        ow::net::UpdateBlock create;
        create.type = ow::net::UpdateType::CreateObject2;
        create.guid = kPlayer;
        create.objectType = ow::net::ObjectTypeId::Player;
        manager.apply(create);
        create.guid = kVehicle;
        create.objectType = ow::net::ObjectTypeId::Unit;
        manager.apply(create);
    }
    const ow::object::ObjectManager& objects() const override { return manager; }
    std::uint64_t player() const override { return kPlayer; }
    std::uint64_t target() const override { return 0; }
    std::uint64_t focus() const override { return 0; }
    std::uint64_t mouseover() const override { return 0; }
    std::string_view name(const ow::object::Object& o) const override {
        return o.guid() == kVehicle ? "Stampy" : "Owbot";
    }
    int reaction(const ow::object::Object&, const ow::object::Object&) const override { return 4; }
    bool canAttack(const ow::object::Object&, const ow::object::Object&) const override { return false; }
    const ow::net::CreatureName* creature(const ow::object::Object&) const override { return nullptr; }
    std::optional<VehicleSeatState> vehicleSeat(std::uint64_t unit) const override {
        return unit == kPlayer || unit == kVehicle ? seat : std::nullopt;
    }
    bool possessBarVisible() const override { return possess; }
    std::uint64_t activeMover() const override { return mover; }
    void exitVehicle(std::uint32_t flags) override { exits.push_back(flags); }
    std::vector<VehicleEvent> takeVehicleEvents() override { return std::exchange(events, {}); }
};

struct VehicleUi : UiFixture {
    VehicleWorld world;
    VehicleUi() {
        script->registerGameApi(); // registers the vehicle globals too
        script->environment().world = &world;
    }
    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }
};

SeatState stampySeat() {
    SeatState state{
        .vehicle = kVehicle,
        .vehicleId = 1731,
        .vehicleFlags = 0x4008E002, // Vehicle.dbc 121: neither aim bar bit is set
        .seatId = 1705,
        .seatFlags = kSeatFlags,
        .seatFlags2 = 0x10, // VehicleSeat.dbc 1705's +0xB4, so not ejectable in the live capture
        .skin = 0,
        .seatIndex = 0,
        .seatCount = 2, // Vehicle.dbc 121 has seats 1705 and 1706
        .name = "Owbot",
        .seated = true,
        .controlling = true,
    };
    state.kitSeatFlags[0] = kSeatFlags;
    state.kitSeatFlags2[0] = 0x10;
    state.kitSeatFlags[1] = 0x0200000F; // VehicleSeat.dbc 1706
    return state;
}

} // namespace

TEST_CASE("vehicle API: with no seat record the functions answer as the client does") {
    VehicleUi ui;
    // Script_UnitVehicleSkin pushes nothing at all without a seat; the others push zeros/nil.
    CHECK(ui.eval("out = select('#', UnitVehicleSkin('player'))") == "0");
    // The client pushes no value at all; assigning that to a local yields nil. Passing zero results straight to
    // tostring() would be a Lua argument error, which is itself the client's behaviour.
    CHECK(ui.eval("local skin = UnitVehicleSkin('player') out = tostring(skin)") == "nil");
    CHECK(ui.eval("out = tostring(UnitInVehicleControlSeat('player'))") == "false");
    CHECK(ui.eval("out = tostring(UnitControllingVehicle('player'))") == "false");
    CHECK(ui.eval("out = UnitVehicleSeatCount('player')") == "0");
    CHECK(ui.eval("out = select('#', UnitVehicleSeatInfo('player', 1))") == "0");
    CHECK(ui.eval("out = tostring(IsPossessBarVisible())") == "false");
    // Both aim predicates exist in the client: 0x0084E280 pushes one nil, not false and not zero results.
    CHECK(ui.eval("out = select('#', IsVehicleAimAngleAdjustable()) .. select('#', IsVehicleAimPowerAdjustable())") ==
          "11");
}

TEST_CASE("vehicle API: the seat's skin, flags and seat info come from the DBC facts") {
    VehicleUi ui;
    ui.world.seat = stampySeat();
    CHECK(ui.eval("out = UnitVehicleSkin('player')") == "Natural");
    CHECK(ui.eval("out = tostring(UnitInVehicleControlSeat('player'))") == "true");
    CHECK(ui.eval("out = tostring(UnitControllingVehicle('player'))") == "true");
    // FUN_00757470 0x00757470 counts the kit's nonzero Vehicle.dbc seat ids, not only occupied seats. The
    // diagnostic called these with "vehicle", which resolves through our mover to the same kit.
    CHECK(ui.eval("out = UnitVehicleSeatCount('player') .. UnitVehicleSeatCount('vehicle')") == "22");
    CHECK(ui.eval("local a,b,c,d,e = UnitVehicleSeatInfo('vehicle', 1) out = "
                  "a..'/'..b..'/'..tostring(c)..'/'..tostring(d)..'/'..tostring(e)") == "Root/Owbot/nil/false/false");
    // The second seat has no other passenger: FUN_00757550 0x00757550 names the vehicle itself.
    CHECK(ui.eval("local a,b,c,d,e = UnitVehicleSeatInfo('vehicle', 2) out = "
                  "a..'/'..b..'/'..tostring(c)..'/'..tostring(d)..'/'..tostring(e)") == "None/Stampy/nil/false/false");
    CHECK(ui.eval("out = select('#', UnitVehicleSeatInfo('vehicle', 3))") == "0");
    // The live Stampy kit (flags 0x4008E002) has neither aim bar bit: one nil from each.
    CHECK(ui.eval("out = select('#', IsVehicleAimAngleAdjustable()) .. select('#', IsVehicleAimPowerAdjustable())") ==
          "11");
    ui.world.seat->vehicleFlags |= 0x400; // 0x005F9F70 pushes the number 1, not a boolean
    CHECK(ui.eval("out = IsVehicleAimAngleAdjustable() .. tostring(IsVehicleAimPowerAdjustable())") == "1nil");

    // Skin 1 is Mechanical; anything past the two strings at 0x00AD8660 is the empty string.
    ui.world.seat->skin = 1;
    CHECK(ui.eval("out = UnitVehicleSkin('player')") == "Mechanical");
    ui.world.seat->skin = 2;
    CHECK(ui.eval("out = '[' .. UnitVehicleSkin('player') .. ']'") == "[]");

    // Without flag 0x800 the seat is not a control seat and its type is "None"; bit 26 says switchable.
    ui.world.seat->seatFlags = 0x20000000;
    ui.world.seat->seatFlags2 = 0;
    ui.world.seat->kitSeatFlags[0] = 0x20000000;
    ui.world.seat->kitSeatFlags2[0] = 0;
    CHECK(ui.eval("out = tostring(UnitInVehicleControlSeat('player'))") == "false");
    CHECK(ui.eval("out = select(1, UnitVehicleSeatInfo('player', 1))") == "None");
    CHECK(ui.eval("out = tostring(select(4, UnitVehicleSeatInfo('player', 1)))") == "false");
    CHECK(ui.eval("out = type(select(5, UnitVehicleSeatInfo('player', 1)))") == "boolean");
    // Passenger state 3 is required for UnitControllingVehicle, even with the control flag set.
    ui.world.seat->seatFlags = kSeatFlags;
    ui.world.seat->seated = false;
    CHECK(ui.eval("out = tostring(UnitControllingVehicle('player'))") == "false");
    CHECK(ui.eval("out = UnitVehicleSeatCount('player')") == "0");
}

TEST_CASE("vehicle API: IsPossessBarVisible asks about the possess aura, not the seat") {
    VehicleUi ui;
    ui.world.seat = stampySeat();
    CHECK(ui.eval("out = tostring(IsPossessBarVisible())") == "false"); // the ride aura hides it
    ui.world.possess = true;
    CHECK(ui.eval("out = tostring(IsPossessBarVisible())") == "true");
}

// MainMenuBar.lua:106 calls VehicleMenuBar_SetSkin(skin, IsVehicleAimAngleAdjustable()) after showing the bar.
// With the aim global absent the callback aborted there and the XML's unnamed art textures stayed blank (T-0505).
TEST_CASE("vehicle art: entering a vehicle skins the menu bar like FrameXML does" *
          doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::clientDir().value_or("")) > 0);
    auto created = ow::ui::Interface::create(
        fs, {.game = true, .screenWidth = 1228.8f, .screenHeight = 768.0f, .pixelHeight = 1200.0f});
    REQUIRE(created.has_value());
    ow::ui::Interface& ui = **created;
    VehicleWorld world;
    world.seat = stampySeat();
    ui.script().environment().world = &world;
    ow::ui::LoadLog log;
    REQUIRE(ui.load("Interface\\FrameXML\\FrameXML.toc", log));
    ui.enterWorld();
    const auto out = [&ui] {
        lua_getglobal(ui.vm().state(), "out");
        std::string value = lua_tostring(ui.vm().state(), -1);
        lua_pop(ui.vm().state(), 1);
        return value;
    };
    const auto errors = ui.vm().errorCount(); // FrameXML's load has unrelated missing APIs in this bare fixture
    REQUIRE(ui.vm().run("VehicleMenuBar.skin = 'Natural' MainMenuBar_ToVehicleArt() out = "
                        "VehicleMenuBar:IsShown() and 1 or 0",
                        "test"));
    CHECK(out() == "1");
    CHECK(ui.vm().errorCount() == errors);
    REQUIRE(ui.vm().run("out = VehicleMenuBarArtFrameOVERLAY1:GetTexture()", "test"));
    CHECK(out() == "Interface\\Vehicles\\UI-Vehicles-Endcap-Organic-bottle");
    REQUIRE(ui.vm().run("out = VehicleMenuBar:GetWidth() .. 'x' .. VehicleMenuBar:GetHeight()", "test"));
    CHECK(out() == "869x53"); // Natural without a pitch slider (VehicleMenuBar.lua:300)
}

TEST_CASE("vehicle events: the transitions keep the captured order and arguments") {
    using Kind = GameWorld::VehicleEvent::Kind;
    using Phase = GameWorld::VehicleEvent::Phase;
    const auto seat = stampySeat();

    const auto entering = ow::ui::vehicleEventArgs(Kind::Entering, seat);
    CHECK(entering == std::vector<EventArg>{"player", true, "Natural", "", true, 0.0});
    CHECK(ow::ui::vehicleEventArgs(Kind::Entered, seat) == entering);
    for (const Kind kind : {Kind::Exiting, Kind::Exited}) {
        CHECK(ow::ui::vehicleEventArgs(kind, seat) == std::vector<EventArg>{"player"});
    }
    for (const Kind kind : {Kind::PassengersChanged, Kind::VehicleUpdate}) {
        CHECK(ow::ui::vehicleEventArgs(kind, seat).empty());
    }
    CHECK(std::string(ow::ui::vehicleEventName(Kind::Entering)) == "UNIT_ENTERING_VEHICLE");
    CHECK(std::string(ow::ui::vehicleEventName(Kind::Entered)) == "UNIT_ENTERED_VEHICLE");
    CHECK(std::string(ow::ui::vehicleEventName(Kind::Exiting)) == "UNIT_EXITING_VEHICLE");
    CHECK(std::string(ow::ui::vehicleEventName(Kind::Exited)) == "UNIT_EXITED_VEHICLE");
    CHECK(std::string(ow::ui::vehicleEventName(Kind::PassengersChanged)) == "VEHICLE_PASSENGERS_CHANGED");
    CHECK(std::string(ow::ui::vehicleEventName(Kind::VehicleUpdate)) == "VEHICLE_UPDATE");

    // A frame's queue is drained once; the app fires the BeforeActions events, ActionWatch's bonus-bar signal,
    // then the AfterActions ones. That is the order the 2026-11-17 Stampy capture showed on entering.
    VehicleUi ui;
    ui.world.events = {
        {.kind = Kind::Entering, .phase = Phase::BeforeActions, .args = entering},
        {.kind = Kind::PassengersChanged, .phase = Phase::BeforeActions, .args = {}},
        {.kind = Kind::VehicleUpdate, .phase = Phase::AfterActions, .args = {}},
        {.kind = Kind::Entered, .phase = Phase::AfterActions, .args = entering},
    };
    std::vector<std::string> fired;
    const auto fire = [&fired](const std::vector<GameWorld::VehicleEvent>& events, Phase phase) {
        for (const auto& event : events) {
            if (event.phase == phase) {
                fired.emplace_back(ow::ui::vehicleEventName(event.kind));
            }
        }
    };
    auto events = ui.world.takeVehicleEvents();
    fire(events, Phase::BeforeActions);
    fired.emplace_back("UPDATE_BONUS_ACTIONBAR"); // ActionWatch sees the bar change to 5 between the phases
    fire(events, Phase::AfterActions);
    CHECK(fired == std::vector<std::string>{"UNIT_ENTERING_VEHICLE", "VEHICLE_PASSENGERS_CHANGED",
                                            "UPDATE_BONUS_ACTIONBAR", "VEHICLE_UPDATE", "UNIT_ENTERED_VEHICLE"});
    CHECK(ui.world.takeVehicleEvents().empty());

    // Leaving fires only the two unit events, both before ActionWatch's bonus-bar reset.
    ui.world.events = {
        {.kind = Kind::Exiting, .phase = Phase::BeforeActions, .args = ow::ui::vehicleEventArgs(Kind::Exiting, seat)},
        {.kind = Kind::Exited, .phase = Phase::BeforeActions, .args = ow::ui::vehicleEventArgs(Kind::Exited, seat)},
    };
    fired.clear();
    events = ui.world.takeVehicleEvents();
    fire(events, Phase::BeforeActions);
    CHECK(fired == std::vector<std::string>{"UNIT_EXITING_VEHICLE", "UNIT_EXITED_VEHICLE"});
}
