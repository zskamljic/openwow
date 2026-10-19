// owtool ui — load a UI the way the client does, without rendering it.
//
//   owtool [--client DIR] ui load <toc> [--debug N] [--game] [--list-frames]
//
// Prints the load log in the client's format (Logs/GlueXML.log / FrameXML.log without the time
// stamp), then a summary on stderr. `--debug 1` is the client's FrameXML_Debug(1): every file,
// template and frame is listed, so the output can be diffed against a log the original wrote
// (`OW_FRAMEXML_DEBUG=1 tools/run-original.sh --hook`, docs/re/ui.md). `--game` registers the
// in-game frame types instead of the glue ones. `--list-frames` prints every frame and region name,
// one per line and `frame NAME` / `region NAME` tagged, which is what the original's frame list is
// diffed against (T-0146: `tools/orig-lua.sh` with a `GetObjectType()` walk over the globals).

#include "ow/core/bytes.hpp"
#include "ow/ui/frame_xml.hpp"
#include "ow/vfs/filesystem.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <print>
#include <string>
#include <utility>
#include <vector>

namespace {

int runLoad(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    int debugLevel = 0;
    bool game = false;
    bool listFrames = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--game") {
            game = true;
        } else if (args[i] == "--list-frames") {
            listFrames = true;
        } else if (args[i] == "--debug" && i + 1 < args.size()) {
            const auto& value = args[++i];
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), debugLevel);
            if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
                std::println(stderr, "--debug wants a number, got '{}'", value);
                return 2;
            }
        } else {
            std::println(stderr, "unknown option {}", args[i]);
            return 2;
        }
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
    return ok ? 0 : 1;
}

} // namespace

int runUi(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.size() >= 2 && args[0] == "load") return runLoad(fs, {args.begin() + 1, args.end()});
    std::println(stderr, "usage: owtool ui load <toc> [--debug N] [--game]");
    return 2;
}
