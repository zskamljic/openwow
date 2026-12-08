// T-0577: the add-ons a player installs (orig: AddOns.cpp, docs/re/addons.md).
#include "test_env.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/file.hpp"
#include "ow/ui/addons.hpp"
#include "ow/ui/interface.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow_lua.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace {

namespace fsys = std::filesystem;
using ow::ui::AddOnCatalog;
using ow::ui::parseAddOnToc;

void write(const fsys::path& file, std::string_view text) {
    fsys::create_directories(file.parent_path());
    REQUIRE(ow::core::writeFile(file, ow::core::asBytes(text)).has_value());
}

std::string global(ow::ui::Interface& ui, const char* name) {
    lua_State* L = ui.vm().state();
    lua_getglobal(L, name);
    const char* text = lua_tostring(L, -1);
    std::string out = text != nullptr ? text : (lua_isnil(L, -1) ? "nil" : "?");
    lua_pop(L, 1);
    return out;
}

// The checks' answer as Lua sees it.
std::string reason(AddOnCatalog& addOns, std::string_view name, bool ignoreLoadOnDemand = true,
                   bool checkVersion = true) {
    const auto check = addOns.canLoad(name, ignoreLoadOnDemand, checkVersion);
    return check.ok ? "ok" : ow::ui::addOnReasonText(check.reason, check.dependency);
}

} // namespace

// orig: 0x005F86A0. Only "##" lines count; keys are prefixes ("Dependencies" is a "Dep" line); "Title-deDE" is kept
// only on a deDE client and then replaces Title; lists split on spaces and commas.
TEST_CASE("ui: an add-on's TOC as the client reads it") {
    const std::string toc = "\xEF\xBB\xBF## Interface: 30300\r\n"
                            "## Title: Atlas\r\n"
                            "## Title-deDE: Atlas (Deutsch)\r\n"
                            "## Notes: Instance maps\r\n"
                            "## X-Website: http://example.invalid\r\n"
                            "## Version : 1.2\r\n"
                            "## Revision: 77 extra\r\n"
                            "## Dependencies: Core, Lib\r\n"
                            "## RequiredDeps: Third\r\n"
                            "## OptionalDeps: Opt1 ,Opt2\r\n"
                            "## LoadWith: Blizzard_TalentUI\r\n"
                            "## LoadManagers: AddonLoader\r\n"
                            "## SavedVariables: AtlasOptions, AtlasDB\r\n"
                            "## SavedVariablesPerCharacter: AtlasChar\r\n"
                            "## DefaultState: Disabled\r\n"
                            "## LoadOnDemand: 1\r\n"
                            "## Secure: 0\r\n"
                            "# Title: a comment, not metadata\r\n"
                            "Atlas.lua\r\n";
    const auto addOn = parseAddOnToc("Atlas", toc, "enUS");
    CHECK(addOn.interfaceVersion == 30300);
    CHECK(addOn.revision == 77);
    REQUIRE(addOn.value("Title") != nullptr);
    CHECK(*addOn.value("Title") == "Atlas");
    CHECK(*addOn.value("notes") == "Instance maps");
    CHECK(*addOn.value("X-Website") == "http://example.invalid");
    CHECK(*addOn.value("Version") == "1.2"); // the key's spaces before ':' are trimmed
    CHECK(addOn.requiredDeps == std::vector<std::string>{"Core", "Lib", "Third"});
    CHECK(addOn.optionalDeps == std::vector<std::string>{"Opt1", "Opt2"});
    CHECK(addOn.loadWith == std::vector<std::string>{"Blizzard_TalentUI"});
    CHECK(addOn.loadManagers == std::vector<std::string>{"AddonLoader"});
    CHECK(addOn.savedVariables == std::vector<std::string>{"AtlasOptions", "AtlasDB"});
    CHECK(addOn.savedVariablesPerCharacter == std::vector<std::string>{"AtlasChar"});
    CHECK_FALSE(addOn.defaultEnabled);
    CHECK(addOn.loadOnDemand);
    CHECK_FALSE(addOn.secure);
    CHECK(*parseAddOnToc("Atlas", toc, "deDE").value("Title") == "Atlas (Deutsch)");
    // No Title line: the name.
    CHECK(*parseAddOnToc("Bare", "Bare.lua\n", "enUS").value("Title") == "Bare");
}

// orig: 0x005F7E90 and the reason table 0x00AD17B4.
TEST_CASE("ui: whether an add-on may load, and why not") {
    AddOnCatalog addOns;
    addOns.add(parseAddOnToc("Core", "## Interface: 30300\n", "enUS"));
    addOns.add(parseAddOnToc("Old", "## Interface: 20400\n", "enUS"));
    addOns.add(parseAddOnToc("Ancient", "## Interface: 11200\n", "enUS"));
    addOns.add(parseAddOnToc("NoVersion", "## Title: x\n", "enUS"));
    addOns.add(parseAddOnToc("Off", "## Interface: 30300\n## DefaultState: disabled\n", "enUS"));
    addOns.add(parseAddOnToc("Lazy", "## Interface: 30300\n## LoadOnDemand: 1\n## Dependencies: Core\n", "enUS"));
    addOns.add(parseAddOnToc("NeedsGhost", "## Interface: 30300\n## Dependencies: Ghost\n", "enUS"));
    addOns.add(parseAddOnToc("NeedsOff", "## Interface: 30300\n## Dependencies: Off\n", "enUS"));
    addOns.add(parseAddOnToc("NeedsNeedsOff", "## Interface: 30300\n## Dependencies: NeedsOff\n", "enUS"));
    addOns.add(parseAddOnToc("CycleA", "## Interface: 30300\n## Dependencies: CycleB\n", "enUS"));
    addOns.add(parseAddOnToc("CycleB", "## Interface: 30300\n## Dependencies: CycleA\n", "enUS"));
    addOns.add(parseAddOnToc("core", "## Interface: 11200\n", "enUS")); // a second spelling is skipped
    addOns.finish();

    CHECK(reason(addOns, "Core") == "ok");
    CHECK(reason(addOns, "Nobody") == "MISSING");
    CHECK(reason(addOns, "Old") == "INTERFACE_VERSION");
    CHECK(reason(addOns, "Old", true, false) == "ok"); // "Load out of date AddOns" (checkAddonVersion 0)
    CHECK(reason(addOns, "Ancient", true, false) == "INCOMPATIBLE");
    CHECK(reason(addOns, "NoVersion", true, false) == "INCOMPATIBLE");
    CHECK(reason(addOns, "Off") == "DISABLED");
    CHECK(reason(addOns, "Lazy") == "ok");
    CHECK(reason(addOns, "Lazy", false) == "DEMAND_LOADED");
    CHECK(reason(addOns, "NeedsGhost") == "DEP_MISSING");
    CHECK(reason(addOns, "NeedsOff") == "DEP_DISABLED");
    CHECK(reason(addOns, "NeedsNeedsOff") == "DEP_DISABLED"); // the deepest reason
    CHECK(reason(addOns, "CycleA") == "ok");                  // the guard answers loadable
    CHECK(addOns.all().size() == 11);

    // AddOns.txt: a line wins over DefaultState; anything but "disabled" enables.
    addOns.loadStates("Core: disabled\r\nOff: enabled\r\nGhost: yes\r\n");
    CHECK_FALSE(addOns.enabled("core"));
    CHECK(addOns.enabled("Off"));
    CHECK_FALSE(addOns.enabled("Ghost")); // not known
    CHECK_FALSE(addOns.statesChanged());
    addOns.setEnabled("Core", false);
    CHECK_FALSE(addOns.statesChanged()); // no change
    addOns.setEnabled("Core", true);
    addOns.setEnabled("Lazy", false);
    CHECK(addOns.statesChanged());
    CHECK(addOns.statesText() == "Core: enabled\r\nOff: enabled\r\nGhost: enabled\r\nLazy: disabled\r\n");
}

// orig: 0x005F7910 sorts the list GetAddOnInfo indexes by Title, else name, ignoring case.
TEST_CASE("ui: the add-on list is sorted by title") {
    AddOnCatalog addOns;
    addOns.add(parseAddOnToc("b", "## Title: zeta\n", "enUS"));
    addOns.add(parseAddOnToc("a", "## Title: Mu\n", "enUS"));
    addOns.add(parseAddOnToc("c", "", "enUS"));
    addOns.finish();
    REQUIRE(addOns.visibleCount() == 3);
    CHECK(addOns.visible(0)->name == "c");
    CHECK(addOns.visible(1)->name == "a");
    CHECK(addOns.visible(2)->name == "b");
    CHECK(addOns.visible(3) == nullptr);
}

// orig: 0x00818B50 / 0x008183A0. Decoded by hand from the format strings: "\r\n<name> = ", "{\r\n", "%s",
// ", -- [%d]\r\n", "%s[", "] = ", ",\r\n", "%s}" with depth tabs, "%.16g", and the "nil --[[ ... ]]" notes.
TEST_CASE("ui: saved variables are written as the client writes them") {
    auto vm = ow::ui::ScriptVm::create();
    REQUIRE(vm.has_value());
    REQUIRE(vm->run(R"(
        Plain = 1.5
        Text = 'a"b\\c\n\r' .. string.char(0)
        List = {10, "x", true}
        Nested = {inner = {flag = false}}
        Loop = {}; Loop.self = Loop
        Fn = {f = function() end}
        BadKey = {[{}] = 1}
    )",
                    "test"));
    using ow::ui::savedVariablesText;
    CHECK(savedVariablesText(vm->state(), {"Plain"}) == "\r\nPlain = 1.5\r\n");
    CHECK(savedVariablesText(vm->state(), {"Missing"}) == "\r\nMissing = nil\r\n");
    CHECK(savedVariablesText(vm->state(), {"Text"}) == "\r\nText = \"a\\\"b\\\\c\\n\\r\\000\"\r\n");
    CHECK(savedVariablesText(vm->state(), {"List"}) ==
          "\r\nList = {\r\n\t10, -- [1]\r\n\t\"x\", -- [2]\r\n\ttrue, -- [3]\r\n}\r\n");
    CHECK(savedVariablesText(vm->state(), {"Nested"}) ==
          "\r\nNested = {\r\n\t[\"inner\"] = {\r\n\t\t[\"flag\"] = false,\r\n\t},\r\n}\r\n");
    CHECK(savedVariablesText(vm->state(), {"Loop"}) ==
          "\r\nLoop = {\r\n\t[\"self\"] = nil --[[ skipped recursive table ]],\r\n}\r\n");
    CHECK(savedVariablesText(vm->state(), {"Fn"}) ==
          "\r\nFn = {\r\n\t[\"f\"] = nil --[[ skipped inline function ]],\r\n}\r\n");
    CHECK(savedVariablesText(vm->state(), {"BadKey"}) ==
          "\r\nBadKey = {\r\n\t--[[ skipped entry with table key ]]\r\n}\r\n");
    // A name with another character is skipped; two names follow each other; the file ends in CRLF.
    CHECK(savedVariablesText(vm->state(), {"Not.Valid", "Plain", "Plain"}) == "\r\nPlain = 1.5\r\nPlain = 1.5\r\n");
    CHECK(savedVariablesText(vm->state(), {}) == "\r\n");
}

// The whole path over a client directory with loose add-ons only: the scan, the start-up load with `...`, the
// dependency order, ADDON_LOADED, LoadAddOn's answers, and the saved variables written at shutdown and read back.
TEST_CASE("ui: a loose add-on loads, runs and keeps its saved variables") {
    const auto root = ow::test::tempDir("ui-addons");
    std::error_code ec;
    fsys::remove_all(root, ec);
    const auto addOnsDir = root / "client" / "Interface" / "AddOns";
    write(addOnsDir / "Alpha" / "Alpha.toc", "## Interface: 30300\n## Title: Alpha\n## Dependencies: Base\n"
                                             "## SavedVariables: AlphaDB\n## SavedVariablesPerCharacter: AlphaChar\n"
                                             "alpha.lua\n");
    write(addOnsDir / "Alpha" / "ALPHA.LUA", "local name, ns = ...\nAlphaArgs = name .. ':' .. type(ns)\n"
                                             "Order = (Order or '') .. 'alpha;'\n");
    write(addOnsDir / "base" / "base.toc", "## Interface: 30300\nbase.lua\n");
    write(addOnsDir / "base" / "base.lua", "Order = (Order or '') .. 'base;'\n");
    write(addOnsDir / "Lazy" / "Lazy.toc", "## Interface: 30300\n## LoadOnDemand: 1\nlazy.lua\n");
    write(addOnsDir / "Lazy" / "lazy.lua", "LazyRan = 'yes'\n");
    write(addOnsDir / "Old" / "Old.toc", "## Interface: 20400\nold.lua\n");
    write(addOnsDir / "Old" / "old.lua", "OldRan = 'yes'\n");
    write(addOnsDir / "NoToc" / "readme.txt", "not an add-on\n");

    ow::vfs::FileSystem fs;
    CHECK(fs.mountClient(root / "client") == 0);
    ow::ui::InterfaceOptions options;
    options.game = true;
    options.addOnFiles = {
        .wtf = root / "WTF",
        .account = "tester",
        .realm = "Realm",
        .character = "Hero",
        .installed = true,
    };
    {
        auto ui = ow::ui::Interface::create(fs, options);
        REQUIRE(ui.has_value());
        auto& interface = **ui;
        CHECK(interface.addOns().all().size() == 4); // NoToc has no .toc
        REQUIRE(interface.vm().run(R"(
            local f = CreateFrame("Frame")
            f:RegisterEvent("ADDON_LOADED")
            f:SetScript("OnEvent", function(_, _, name) Loaded = (Loaded or '') .. name .. ';' end)
        )",
                                   "test"));
        interface.loadStartupAddOns();
        CHECK(global(interface, "Order") == "base;alpha;");
        CHECK(global(interface, "AlphaArgs") == "Alpha:table");
        CHECK(global(interface, "Loaded") == "base;Alpha;");
        CHECK(global(interface, "LazyRan") == "nil");
        CHECK(global(interface, "OldRan") == "nil"); // checkAddonVersion defaults to 1

        REQUIRE(interface.vm().run(R"(
            NumAddOns = GetNumAddOns()
            local name, title, notes, enabled, loadable, why, security = GetAddOnInfo("Old")
            OldInfo = strjoin(",", name, tostring(title), tostring(notes), tostring(enabled), tostring(loadable),
                              tostring(why), security)
            local a, b = LoadAddOn("Lazy")
            LazyLoad = tostring(a) .. "," .. tostring(b)
            local c, d = LoadAddOn("Ghost")
            GhostLoad = tostring(c) .. "," .. tostring(d)
            local loading, loaded = IsAddOnLoaded("Lazy")
            LazyState = tostring(loading) .. "," .. tostring(loaded)
            FirstTitle = select(2, GetAddOnInfo(1))
            AlphaDeps = strjoin(",", GetAddOnDependencies("Alpha"))
            AlphaDB = {count = 3, names = {"x", "y"}}
            AlphaChar = "hero's"
            DisableAddOn("Lazy")
        )",
                                   "test"));
        CHECK(global(interface, "NumAddOns") == "4");
        CHECK(global(interface, "OldInfo") == "Old,Old,nil,1,nil,INTERFACE_VERSION,INSECURE");
        CHECK(global(interface, "LazyLoad") == "1,nil");
        CHECK(global(interface, "LazyRan") == "yes");
        CHECK(global(interface, "GhostLoad") == "nil,MISSING");
        CHECK(global(interface, "LazyState") == "1,1");
        CHECK(global(interface, "FirstTitle") == "Alpha");
        CHECK(global(interface, "AlphaDeps") == "Base");
        interface.saveAddOns();
    }
    const auto accountFile = root / "WTF" / "Account" / "TESTER" / "SavedVariables" / "Alpha.lua";
    const auto characterFile = root / "WTF" / "Account" / "TESTER" / "Realm" / "Hero" / "SavedVariables" / "Alpha.lua";
    REQUIRE(fsys::exists(accountFile));
    REQUIRE(fsys::exists(characterFile));
    CHECK(fsys::exists(root / "WTF" / "Account" / "TESTER" / "Realm" / "Hero" / "AddOns.txt"));
    CHECK_FALSE(fsys::exists(root / "WTF" / "Account" / "TESTER" / "SavedVariables" / "base.lua")); // none listed
    const auto saved = ow::core::readFile(characterFile);
    REQUIRE(saved.has_value());
    CHECK(std::string(ow::core::asChars(*saved)) == "\r\nAlphaChar = \"hero's\"\r\n");
    {
        auto ui = ow::ui::Interface::create(fs, options);
        REQUIRE(ui.has_value());
        auto& interface = **ui;
        CHECK_FALSE(interface.addOns().enabled("Lazy")); // AddOns.txt came back
        REQUIRE(interface.vm().run(R"(
            local f = CreateFrame("Frame")
            f:RegisterEvent("ADDON_LOADED")
            f:SetScript("OnEvent", function(_, _, name)
                if name == "Alpha" then SeenAtLoad = AlphaDB and AlphaDB.count end
            end)
        )",
                                   "test"));
        interface.loadStartupAddOns();
        CHECK(global(interface, "SeenAtLoad") == "3"); // read before ADDON_LOADED
        CHECK(global(interface, "AlphaChar") == "hero's");
        CHECK(interface.vm().run("SecondName = AlphaDB.names[2]", "test"));
        CHECK(global(interface, "SecondName") == "y");
        // ResetDisabledAddOns (0x00511A40) drops this session's changes for the file's states.
        CHECK(interface.vm().run(R"(DisableAddOn("Alpha") ResetDisabledAddOns())", "test"));
        CHECK(interface.addOns().enabled("Alpha"));
        CHECK_FALSE(interface.addOns().enabled("Lazy"));
    }
    fsys::remove_all(root, ec);
}
