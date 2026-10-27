// owtool ui — load a UI the way the client does, without rendering it.
//
//   owtool [--client DIR] ui load <toc> [--debug N] [--game] [--list-frames] [--screen W H] [--pixels H]
//                     [--event NAME ARG]... [--draw-list] [--lua FILE]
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
// rectangles). `--screen W H` is the screen in UI units (GetScreenWidth/GetScreenHeight; default 1024x768);
// `--pixels H` the window's height in pixels, which fonts are rasterised at (T-0217; default: H UI units);
// `--event NAME ARG` fires an event after the load (SET_GLUE_SCREEN login, as the client does at the login).
// After the events the screen is laid out once for drawing (backdrops are cut for their size, T-0218), and
// `--draw-list` prints what would be drawn, in order: strata, level, layer, rectangle, texture or text.

#include "ow/core/args.hpp"
#include "ow/core/bytes.hpp"
#include "ow/formats/blp.hpp"
#include "ow/ui/font.hpp"
#include "ow/ui/frame_draw.hpp"
#include "ow/ui/frame_xml.hpp"
#include "ow/vfs/filesystem.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <print>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

// What the host gives the UI: the screen in UI units and pixels, a texture's image size (the BLP's
// header, ".blp" when the path has none) and the fonts FontStrings are measured with (T-0217).
void setUpHost(ow::ui::FrameScript& script, const ow::vfs::FileSystem& fs, ow::ui::FontMeasure& fonts,
               const std::optional<std::pair<float, float>>& screen, const std::optional<float>& pixelHeight) {
    script.imageSize = [&fs](std::string_view path) -> std::optional<std::pair<float, float>> {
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
        script.environment.screenWidth = screen->first;
        script.environment.screenHeight = screen->second;
    }
    // Pixels per UI unit: the window's pixel height over the UI's height (768); without --pixels, one.
    const float pixelsPerUnit = pixelHeight ? *pixelHeight / script.environment.screenHeight : 1.0f;
    if (pixelHeight) {
        script.environment.pixelHeight = static_cast<int>(*pixelHeight);
        script.environment.pixelWidth =
            static_cast<int>(*pixelHeight * script.environment.screenWidth / script.environment.screenHeight);
    }
    script.textSize = [&fonts, pixelsPerUnit](const ow::ui::FontSpec& font, std::string_view text, float wrapWidth) {
        return fonts.measure(font, text, pixelsPerUnit, wrapWidth);
    };
}

int runLoad(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    int debugLevel = 0;
    bool game = false;
    bool listFrames = false;
    bool printDrawList = false;
    std::string luaFile;
    std::optional<std::pair<float, float>> screen;
    std::optional<float> pixelHeight; // --pixels: the window's height in pixels, which fonts are rasterised at
    std::vector<std::pair<std::string, std::string>> events; // --event NAME ARG: fired after the load, in order
    ow::core::ArgParser p{std::span{args}.subspan(1), "owtool ui load"};
    while (p.next()) {
        if (p.is("--game")) {
            game = true;
        } else if (p.is("--list-frames")) {
            listFrames = true;
        } else if (p.is("--draw-list")) {
            printDrawList = true;
        } else if (p.is("--debug")) {
            debugLevel = p.asInt32(debugLevel); // the client's FrameXML_Debug levels are small ints
        } else if (p.is("--lua")) {
            luaFile = p.text();
        } else if (p.is("--screen")) {
            const float width = p.asFloat();
            screen = std::pair{width, p.asFloat()};
        } else if (p.is("--pixels")) {
            pixelHeight = p.asFloat();
        } else if (p.is("--event")) {
            std::string name(p.text());
            events.emplace_back(std::move(name), std::string(p.text()));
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
    // The fonts FontStrings are measured with (T-0217); before the script, whose hook points at it.
    ow::ui::FontMeasure fonts(reader);
    // Declared after the registry and the VM it points into, so it goes first.
    const auto script = ow::ui::FrameScript::create(*vm, registry);
    if (!game) script->registerGlueApi();
    setUpHost(*script, fs, fonts, screen, pixelHeight);
    ow::ui::FrameXmlLoader loader(reader, registry, *script, debugLevel);
    ow::ui::LoadLog log;
    const bool ok = loader.loadToc(args[0], log);
    std::print("{}", log.text());
    // What the client does next, e.g. SET_GLUE_SCREEN login when it shows the login screen: the
    // options panels fill in their labels then (BlizzardOptionsPanel_OnEvent).
    for (const auto& [event, arg] : events) {
        const std::array eventArgs{arg};
        script->fireEvent(event, eventArgs);
    }
    // One frame's layout for drawing, as the client lays out what it shows.
    ow::ui::DrawList drawList;
    drawList.collect(registry, ow::ui::Screen{.width = script->environment.screenWidth,
                                              .height = script->environment.screenHeight});
    if (printDrawList) {
        for (const auto& item : drawList.items()) {
            const auto& r = *item.region;
            const ow::ui::Frame& frame = *r.parent();
            std::println("{}\t{}\t{}\t{}\t{:.2f} {:.2f} {:.2f} {:.2f}\t{:.2f}\t{}", frame.name(),
                         ow::ui::frameStrataName(frame.strata), frame.level, ow::ui::drawLayerName(r.layer),
                         item.rect.left, item.rect.bottom, item.rect.right, item.rect.top, item.alpha,
                         r.type() == "FontString" ? r.text : (r.solidColor ? "SolidTexture" : r.texture));
        }
    }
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
