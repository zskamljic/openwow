#pragma once
/// @file ui_fixture.hpp
/// A UI made of in-memory files, for the ui and frame-script tests.

#include "ow/ui/frame_xml.hpp"

#include "ow_luacpp.h"

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ow::test {

// Loaded with the glue frame types at debug level 1 unless told otherwise. The loader of the last
// load() stays, as in a running UI, so CreateFrame works after it.
struct UiFixture {
    UiFixture() = default;
    /// With other frame types than the glue screens' (ui::kGameFrameTypes: Cooldown, GameTooltip, ...).
    explicit UiFixture(std::span<const std::string_view> types) : registry(types) {}

    std::map<std::string, std::string> files;
    ui::FrameRegistry registry{ui::kGlueFrameTypes};
    ui::ScriptVm vm = *ui::ScriptVm::create();
    std::unique_ptr<ui::FrameScript> script = ui::FrameScript::create(vm, registry);
    ui::LoadLog log;
    std::unique_ptr<ui::FrameXmlLoader> loader; // after the script, which must outlive it

    std::string load(std::string_view toc, int debugLevel = 1) {
        const auto reader = [this](std::string_view path) -> std::optional<std::string> {
            const auto it = files.find(std::string(path));
            return it == files.end() ? std::nullopt : std::optional(it->second);
        };
        loader = std::make_unique<ui::FrameXmlLoader>(reader, registry, *script, debugLevel);
        loader->loadToc(toc, log);
        return log.text();
    }

    std::string global(const char* name) const {
        lua_getfield(vm.state(), LUA_GLOBALSINDEX, name);
        const char* value = lua_tostring(vm.state(), -1);
        std::string out = value != nullptr ? value : "<nil>";
        lua_pop(vm.state(), 1);
        return out;
    }
};

} // namespace ow::test
