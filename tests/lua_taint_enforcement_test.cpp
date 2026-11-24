// T-0101: a tainted call to a protected Lua API is refused and fires the client's event.
//
// The addresses and event ids are from Wow.exe 12340 (docs/re/lua.md): Script_CheckProtected
// 0x005191C0, Script_SignalBlockedAction 0x00513530 and the event-name table 0x00C24EB0. The
// assertions below are the client's behaviour, not a design choice: the source and the "Name()"
// action are separate arguments for ADDON_ACTION_*, with no source argument for MACRO_ACTION_*.

#include "ui_fixture.hpp"

#include "ow/ui/input_control.hpp"

#include <doctest/doctest.h>

#include <string>

namespace {

struct EnforcementUi : ow::test::UiFixture {
    EnforcementUi() : UiFixture(ow::ui::kGameFrameTypes) {
        files["T.toc"] = "A.xml\n";
        files["A.xml"] = "<Ui/>";
        load("T.toc", 0); // installs the frame factory CreateFrame needs
        script->registerGameApi();
    }

    std::string eval(const std::string& code) {
        if (!vm.run(code, "test")) {
            return "error: " + vm.errors().back();
        }
        return global("out");
    }

    bool inputSet() { return input().has(ow::ui::InputControl::kForward); }

    ow::ui::InputControl& input() { return script->environment().input; }
};

} // namespace

TEST_CASE("taint enforcement: a protected call from tainted code fires ADDON_ACTION_FORBIDDEN") {
    EnforcementUi ui;
    CHECK(ui.eval(R"(
out = 'no event'
local f = CreateFrame('Frame')
f:RegisterEvent('ADDON_ACTION_FORBIDDEN')
f:SetScript('OnEvent', function(self, event, source, action)
  out = event .. '|' .. tostring(source) .. '|' .. tostring(action)
end)
forceinsecure()
MoveForwardStart()
)") == "ADDON_ACTION_FORBIDDEN|*** TaintForced ***|MoveForwardStart()");
    CHECK_FALSE(ui.inputSet()); // the client checks before setting the input bit

    // A new execution starts secure: the same call now moves and fires nothing.
    CHECK(ui.eval("out = 'none' MoveForwardStart()") == "none");
    CHECK(ui.inputSet());
}

TEST_CASE("taint enforcement: a blocked-action handler that calls another protected function is silent") {
    EnforcementUi ui;
    CHECK(ui.eval(R"(
out = 'no event'
local f = CreateFrame('Frame')
f:RegisterEvent('ADDON_ACTION_FORBIDDEN')
f:SetScript('OnEvent', function(self, event, source, action)
  out = (out == 'no event') and 1 or (out + 1)
  forceinsecure()
  MoveForwardStop()   -- refused by the reentry guard; must not fire a second event
end)
MoveForwardStart()      -- secure: the bit is set so the refused stop is observable
)") == "no event");
    CHECK(ui.inputSet());

    CHECK(ui.eval(R"(
out = 'no event'
forceinsecure()
MoveForwardStop()
)") == "1");
    CHECK(ui.inputSet()); // the handler's own protected call was refused too
}
