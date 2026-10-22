// owtool ui — load a UI the way the client does, without rendering it.
//
//   owtool [--client DIR] ui load <toc> [--debug N] [--game] [--list-frames] [--screen W H] [--lua FILE]
//
// Prints the load log in the client's format (Logs/GlueXML.log / FrameXML.log without the time
// stamp), then a summary on stderr. `--debug 1` is the client's FrameXML_Debug(1): every file,
// template and frame is listed, so the output can be diffed against a log the original wrote
// (`OW_FRAMEXML_DEBUG=1 tools/run-original.sh --hook`, docs/re/ui.md). `--game` registers the
// in-game frame types instead of the glue ones. `--list-frames` prints every frame and region name,
// one per line and `frame NAME` / `region NAME` tagged, which is what the original's frame list is
// diffed against (T-0146: `tools/orig-lua.sh` with a `GetObjectType()` walk over the globals).
// `--lua FILE` runs a Lua file after the load, with `OwPrint(...)` printing its arguments tab-separated,
// as `tools/orig-lua.sh -f FILE` does in the original, so one script measures both (T-0114: frame
// rectangles). `--screen W H` is the screen in UI units (GetScreenWidth/GetScreenHeight; default 1024x768).

#include "ow/core/args.hpp"
#include "ow/core/bytes.hpp"
#include "ow/formats/blp.hpp"
#include "ow/ui/frame_xml.hpp"
#include "ow/vfs/filesystem.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <print>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

int runLoad(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    int debugLevel = 0;
    bool game = false;
    bool listFrames = false;
    std::string luaFile;
    std::optional<std::pair<float, float>> screen;
    ow::core::ArgParser p{std::span{args}.subspan(1), "owtool ui load"};
    while (p.next()) {
        if (p.is("--game")) {
            game = true;
        } else if (p.is("--list-frames")) {
            listFrames = true;
        } else if (p.is("--debug")) {
            debugLevel = p.asInt32(debugLevel); // the client's FrameXML_Debug levels are small ints
        } else if (p.is("--lua")) {
            luaFile = p.text();
        } else if (p.is("--screen")) {
            const float width = p.asFloat();
            screen = std::pair{width, p.asFloat()};
        } else {
            p.fail("unknown option");
        }
    }
    if (p.failed()) {
        std::println(stderr, "owtool ui load: {}", p.what());
        return 2;
    }
    ow::ui::FrameRegistry registry(game ? std::span<const std::string_view>(ow::ui::kGameFrameTypes)
                                        : std::span<const std::string_view>(ow::ui::kGlueFrameTypes));
    auto vm = ow::ui::ScriptVm::create();
    if (!vm) {
        std::println(stderr, "{}", vm.error());
        return 1;
    }
    const auto reader = [&](std::string_view path) -> std::optional<std::string> {
        auto data = fs.read(path);
        if (!data) return std::nullopt;
        const auto chars = ow::core::asChars(std::span<const std::uint8_t>(*data));
        return std::string(chars.begin(), chars.end());
    };
    // Declared after the registry and the VM it points into, so it goes first.
    const auto script = ow::ui::FrameScript::create(*vm, registry);
    if (!game) script->registerGlueApi();
    // A texture without a size takes its image's: read the BLP's header (".blp" when the path has none).
    script->imageSize = [&fs](std::string_view path) -> std::optional<std::pair<float, float>> {
        std::string file(path);
        if (!file.contains('.')) {
            file += ".blp";
        }
        const auto data = fs.read(file);
        if (!data) {
            return std::nullopt;
        }
        const auto blp = ow::formats::BlpFile::parse(*data);
        if (!blp) {
            return std::nullopt;
        }
        return std::pair{static_cast<float>(blp->width()), static_cast<float>(blp->height())};
    };
    if (screen) {
        script->environment.screenWidth = screen->first;
        script->environment.screenHeight = screen->second;
    }
    ow::ui::FrameXmlLoader loader(reader, registry, *script, debugLevel);
    ow::ui::LoadLog log;
    const bool ok = loader.loadToc(args[0], log);
    std::print("{}", log.text());
    std::println(stderr, "{} frames, {} templates, {} load-log problems, {} Lua errors", registry.frames().size(),
                 registry.templateCount(), log.problemCount(), vm->errors().size());
    for (const auto& error : vm->errors()) std::println(stderr, "lua: {}", error);
    if (listFrames) {
        // The names, for the diff against the original's frame list (T-0146). Sorted so the diff does
        // not depend on creation order.
        std::vector<std::pair<std::string, bool>> names; // name, isFrame
        for (const auto& frame : registry.frames()) names.emplace_back(std::string(frame->name()), true);
        for (const auto& frame : registry.frames())
            for (const auto* region : frame->regions()) names.emplace_back(std::string(region->name()), false);
        std::ranges::sort(names);
        for (const auto& [name, isFrame] : names) std::println("{} {}", isFrame ? "frame" : "region", name);
    }
    if (!luaFile.empty()) {
        const std::ifstream in(luaFile, std::ios::binary);
        if (!in) {
            std::println(stderr, "owtool ui load: cannot read {}", luaFile);
            return 1;
        }
        std::stringstream code;
        code << in.rdbuf();
        lua_State* L = vm->state();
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
        if (!vm->run(code.str(), luaFile)) {
            for (const auto& error : vm->errors()) {
                std::println(stderr, "lua: {}", error);
            }
            return 1;
        }
    }
    return ok ? 0 : 1;
}

} // namespace

int runUi(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.size() >= 2 && args[0] == "load") return runLoad(fs, {args.begin() + 1, args.end()});
    std::println(stderr, "usage: owtool ui load <toc> [--debug N] [--game]");
    return 2;
}
