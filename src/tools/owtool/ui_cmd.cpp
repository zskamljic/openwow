// owtool ui — load a UI the way the client does, without rendering it.
//
//   owtool [--client DIR] ui load <toc> [--debug N] [--game [--enter-world]] [--list-frames] [--screen W H] [--pixels
//   H]
//                     [--event NAME ARG]... [--draw-list] [--lua FILE]
//
// Prints the load log in the client's format (Logs/GlueXML.log / FrameXML.log without the time
// stamp), then a summary on stderr. `--debug 1` is the client's FrameXML_Debug(1): every file,
// template and frame is listed, so the output can be diffed against a log the original wrote
// (`OW_FRAMEXML_DEBUG=1 tools/run-original.sh --hook`, docs/re/ui.md). `--game` registers the
// in-game frame types and API instead of the glue ones; `--enter-world` then fires what the client fires once
// the player is in the world (VARIABLES_LOADED, PLAYER_LOGIN, PLAYER_ENTERING_WORLD), and the add-ons that
// loads are logged after the load, as in FrameXML.log. `--list-frames` prints every frame and region name,
// one per line and `frame NAME` / `region NAME` tagged, which is what the original's frame list is
// diffed against (T-0146: `tools/orig-lua.sh` with a `GetObjectType()` walk over the globals).
// `--lua FILE` runs a Lua file after the load, with `OwPrint(...)` printing its arguments tab-separated,
// as `tools/orig-lua.sh -f FILE` does in the original, so one script measures both (T-0114: frame
// rectangles). `--screen W H` is the screen in UI units (GetScreenWidth/GetScreenHeight; default 1024x768);
// `--pixels H` the window's height in pixels, which fonts are rasterised at (T-0217; default: H UI units);
// `--event NAME ARG` fires an event after the load (SET_GLUE_SCREEN login, as the client does at the login).
// After the events the screen is laid out once for drawing (backdrops are cut for their size, T-0218), and
// `--draw-list` prints what would be drawn, in order: strata, level, layer, rectangle, texture or text; with
// `--lua` it is printed after the script, laid out again, so a script can show a panel first (T-0246).

#include "commands.hpp"
#include "ow/core/args.hpp"
#include "ow/ui/font.hpp"
#include "ow/ui/frame_draw.hpp"
#include "ow/ui/frame_xml.hpp"
#include "ow/ui/interface.hpp"
#include "ow/vfs/filesystem.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <print>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

// --draw-list: one line per region to draw, in order: frame, strata, level, layer, rectangle, alpha, and
// the texture or the text.
void printDrawItems(const ow::ui::DrawList& drawList) {
    for (const auto& item : drawList.items()) {
        const auto& r = *item.region;
        const ow::ui::Frame& frame = *r.parent();
        std::string_view what = r.texture;
        if (r.solidColor) {
            what = "SolidTexture";
        }
        if (r.type() == "FontString") {
            what = r.text;
        }
        std::println("{}\t{}\t{}\t{}\t{:.2f} {:.2f} {:.2f} {:.2f}\t{:.2f}\t{}", frame.name(),
                     ow::ui::frameStrataName(frame.strata), frame.level, ow::ui::drawLayerName(r.layer), item.rect.left,
                     item.rect.bottom, item.rect.right, item.rect.top, item.alpha, what);
    }
}

// --lua FILE: runs the file with OwPrint(...) printing its arguments tab-separated. False when it cannot be
// read or fails.
bool runLuaFile(ow::ui::ScriptVm& vm, const std::string& luaFile) {
    const std::ifstream in(luaFile, std::ios::binary);
    if (!in) {
        std::println(stderr, "owtool ui load: cannot read {}", luaFile);
        return false;
    }
    std::stringstream code;
    code << in.rdbuf();
    lua_State* L = vm.state();
    lua_pushcfunction(L, [](lua_State* s) {
        const int n = lua_gettop(s);
        std::string line;
        for (int i = 1; i <= n; ++i) {
            if (i > 1) {
                line += '\t';
            }
            lua_getglobal(s, "tostring");
            lua_pushvalue(s, i);
            lua_call(s, 1, 1);
            line += lua_tostring(s, -1);
            lua_pop(s, 1);
        }
        std::println("{}", line);
        return 0;
    });
    lua_setglobal(L, "OwPrint");
    if (!vm.run(code.str(), luaFile)) {
        for (const auto& error : vm.errors()) {
            std::println(stderr, "lua: {}", error);
        }
        return false;
    }
    return true;
}

// --character NAME,RACE,CLASS,SEX,LEVEL: the glue screens' selection, which "player" answers with.
void setCharacter(ow::ui::Interface& ui, const std::string& character) {
    std::array<std::string, 5> f;
    std::istringstream in(character);
    for (auto& field : f) {
        std::getline(in, field, ',');
    }
    const auto number = [](std::string_view s) {
        int value = 0;
        const auto [end, ec] = std::from_chars(s.begin(), s.end(), value);
        return ec == std::errc{} && end == s.end() ? value : 0;
    };
    auto& c = ui.script().environment().character;
    c.name = f[0];
    c.race = number(f[1]);
    c.classId = number(f[2]);
    c.sex = number(f[3]);
    c.level = number(f[4]);
}

namespace {

// owtool ui load's options.
struct LoadArgs {
    int debugLevel = 0;
    bool game = false;
    bool enterWorld = false;
    std::string character; // --character NAME,RACE,CLASS,SEX,LEVEL: the glue's selection "player" answers with
    bool listFrames = false;
    bool printDrawList = false;
    std::string luaFile;
    std::optional<std::pair<float, float>> screen;
    std::optional<float> pixelHeight; // --pixels: the window's height in pixels, which fonts are rasterised at
    std::vector<std::pair<std::string, std::string>> events; // --event NAME ARG: fired after the load, in order
};

std::optional<LoadArgs> parseLoadArgs(const std::vector<std::string>& args) {
    LoadArgs a;
    ow::core::ArgParser p{std::span{args}.subspan(1), "owtool ui load"};
    while (p.next()) {
        if (p.is("--game")) {
            a.game = true;
        } else if (p.is("--enter-world")) {
            a.enterWorld = true;
        } else if (p.is("--character")) {
            a.character = p.text();
        } else if (p.is("--list-frames")) {
            a.listFrames = true;
        } else if (p.is("--draw-list")) {
            a.printDrawList = true;
        } else if (p.is("--debug")) {
            a.debugLevel = p.asInt32(a.debugLevel); // the client's FrameXML_Debug levels are small ints
        } else if (p.is("--lua")) {
            a.luaFile = p.text();
        } else if (p.is("--screen")) {
            const float width = p.asFloat();
            a.screen = std::pair{width, p.asFloat()};
        } else if (p.is("--pixels")) {
            a.pixelHeight = p.asFloat();
        } else if (p.is("--event")) {
            std::string name(p.text());
            a.events.emplace_back(std::move(name), std::string(p.text()));
        } else {
            p.fail("unknown option");
        }
    }
    if (p.failed()) {
        std::println(stderr, "owtool ui load: {}", p.what());
        return std::nullopt;
    }
    return a;
}

// The names, for the diff against the original's frame list (T-0146). Sorted so the diff does
// not depend on creation order.
void listFrameNames(const ow::ui::FrameRegistry& registry) {
    std::vector<std::pair<std::string, bool>> names; // name, isFrame
    for (const auto& frame : registry.frames()) {
        names.emplace_back(std::string(frame->name()), true);
    }
    for (const auto& frame : registry.frames()) {
        for (const auto* region : frame->regions()) {
            names.emplace_back(std::string(region->name()), false);
        }
    }
    std::ranges::sort(names);
    for (const auto& [name, isFrame] : names) {
        std::println("{} {}", isFrame ? "frame" : "region", name);
    }
}

} // namespace

int runLoad(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    const auto parsed = parseLoadArgs(args);
    if (!parsed) {
        return 2;
    }
    const LoadArgs& a = *parsed;
    ow::ui::InterfaceOptions options{.game = a.game, .pixelHeight = a.pixelHeight, .debugLevel = a.debugLevel};
    if (a.screen) {
        options.screenWidth = a.screen->first;
        options.screenHeight = a.screen->second;
    }
    auto created = ow::ui::Interface::create(fs, options);
    if (!created) {
        std::println(stderr, "{}", created.error());
        return 1;
    }
    ow::ui::Interface& ui = **created;
    if (!a.character.empty()) {
        setCharacter(ui, a.character);
    }
    const ow::ui::FrameRegistry& registry = ui.registry();
    ow::ui::ScriptVm* vm = &ui.vm();
    ow::ui::LoadLog log;
    const bool ok = ui.load(args[0], log);
    std::print("{}", log.text());
    if (a.enterWorld) {
        ui.enterWorld();
    }
    // What LoadAddOn loaded, as the client appends it to FrameXML.log.
    std::print("{}", ui.addOnLog().text());
    // What the client does next, e.g. SET_GLUE_SCREEN login when it shows the login screen: the
    // options panels fill in their labels then (BlizzardOptionsPanel_OnEvent).
    for (const auto& [event, arg] : a.events) {
        const std::array eventArgs{arg};
        ui.script().fireEvent(event, eventArgs);
    }
    // One frame's layout for drawing, as the client lays out what it shows.
    const ow::ui::DrawList& drawList = ui.layout();
    if (a.printDrawList && a.luaFile.empty()) {
        printDrawItems(drawList);
    }
    std::println(stderr, "{} frames, {} templates, {} load-log problems, {} Lua errors", registry.frames().size(),
                 registry.templateCount(), log.problemCount(), vm->errors().size());
    for (const auto& error : vm->errors()) {
        std::println(stderr, "lua: {}", error);
    }
    if (a.listFrames) {
        listFrameNames(registry);
    }
    if (!a.luaFile.empty()) {
        if (!runLuaFile(*vm, a.luaFile)) {
            return 1;
        }
        if (a.printDrawList) {
            printDrawItems(ui.layout());
        }
    }
    return ok ? 0 : 1;
}

} // namespace

int runUi(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.size() >= 2 && args[0] == "load") {
        return runLoad(fs, {args.begin() + 1, args.end()});
    }
    std::println(stderr, "usage: owtool ui load <toc> [--debug N] [--game]");
    return 2;
}
