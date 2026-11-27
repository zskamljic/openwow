/// @file interface.cpp
#include "ow/ui/interface.hpp"
#include "ow/ui/toc.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/m2.hpp"
#include "ow/vfs/filesystem.hpp"

#include "ow_lua.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <span>
#include <utility>

namespace ow::ui {

namespace {

std::span<const std::string_view> frameTypes(bool game) {
    return game ? std::span<const std::string_view>(kGameFrameTypes)
                : std::span<const std::string_view>(kGlueFrameTypes);
}

// The tables the game API answers from (FrameScript::Environment). The client reads its locale's strings
// from the first slot, which is where a locale's own archives keep them.
void loadGameTables(const vfs::FileSystem& fs, FrameScript::Environment& environment) {
    if (const auto classes = db::loadDbc<db::schema::ChrClasses>(fs)) {
        for (const auto& row : *classes) {
            using C = db::schema::ChrClasses;
            environment.classes.push_back({
                .id = static_cast<int>(row.getUInt32(C::kId)),
                .name = std::string(row.getLocString(C::kName)),
                .female = std::string(row.getLocString(C::kNameFemale)),
                .male = std::string(row.getLocString(C::kNameMale)),
                .file = std::string(row.getString(C::kFilename)),
                .expansion = static_cast<int>(row.getUInt32(C::kRequiredExpansion)),
            });
        }
    }
    // A race's faction group: its faction template's group mask, then the first FactionGroup with that bit
    // and a name (orig: UnitFactionGroup 0x0060D0A0; the in-memory rows' +0x0C and +4/+8/+0x0C).
    const auto templates = db::loadDbc<db::schema::FactionTemplate>(fs);
    const auto groups = db::loadDbc<db::schema::FactionGroup>(fs);
    const auto factionGroup = [&](std::uint32_t templateId) -> std::pair<std::string, std::string> {
        using F = db::schema::FactionGroup;
        if (!templates || !groups) {
            return {};
        }
        const auto row = templates->find(templateId);
        if (!row) {
            return {};
        }
        const std::uint32_t mask = row->getUInt32(db::schema::FactionTemplate::kFactionGroup);
        for (const auto& group : *groups) {
            const std::uint32_t bit = group.getUInt32(F::kMask);
            if (bit < 32 && (mask & (1U << bit)) != 0 && !group.getLocString(F::kNameFemale).empty()) {
                return {std::string(group.getLocString(F::kName)), std::string(group.getLocString(F::kNameFemale))};
            }
        }
        return {};
    };
    if (const auto races = db::loadDbc<db::schema::ChrRaces>(fs)) {
        for (const auto& row : *races) {
            using R = db::schema::ChrRaces;
            auto [group, groupName] = factionGroup(row.getUInt32(R::kFactionId));
            environment.races.push_back({
                .id = static_cast<int>(row.getUInt32(R::kId)),
                .name = std::string(row.getLocString(R::kName)),
                .female = std::string(row.getLocString(R::kNameFemale)),
                .male = std::string(row.getLocString(R::kNameMale)),
                .file = std::string(row.getString(R::kClientFileString)),
                .factionGroup = std::move(group),
                .factionName = std::move(groupName),
                .expansion = static_cast<int>(row.getUInt32(R::kRequiredExpansion)),
            });
        }
    }
    if (const auto titles = db::loadDbc<db::schema::CharTitles>(fs)) {
        for (const auto& row : *titles) {
            environment.maxTitleId =
                std::max(environment.maxTitleId, static_cast<int>(row.getUInt32(db::schema::CharTitles::kId)));
        }
    }
    // PaperDollItemFrame: the slot's frame name, its texture and its inventory slot, one 4-byte field each.
    if (const auto slots = db::loadDbc<db::schema::PaperDollItemFrame>(fs)) {
        using P = db::schema::PaperDollItemFrame;
        for (const auto& row : *slots) {
            environment.inventorySlots.push_back({
                .name = std::string(row.getString(P::kName)),
                .texture = std::string(row.getString(P::kTexture)),
                .id = static_cast<int>(row.getUInt32(P::kSlot)),
            });
        }
    }
}

// The client's loose files first, then the archives: FrameXML.toc, FrameScript::RunFile, SimpleHTML's
// file= and the other UI reads pass flags 1 to SFile_OpenFile (0x00424B50), and FUN_00424780 checks its
// scanned disk index before falling back to SFile_LookupFile (0x00460EA0 -> 0x0045FA10). T-0413,
// docs/re/vfs.md. SimpleHTML's tos.html and the like live loose under Data/<locale>/.
std::optional<std::string> readUiFile(const vfs::FileSystem& fs, std::string_view path) {
    std::vector<std::uint8_t> bytes;
    if (auto loose = fs.readLoose(path)) {
        bytes = std::move(*loose);
    } else if (auto data = fs.read(path)) {
        bytes = std::move(*data);
    } else {
        return std::nullopt;
    }
    const auto chars = core::asChars(std::span<const std::uint8_t>(bytes));
    return std::string(chars.begin(), chars.end());
}

} // namespace

Interface::Interface(Token /*token*/, const vfs::FileSystem& fs, InterfaceOptions options, ScriptVm vm)
    : m_fs(&fs), m_cvars(options.cvars != nullptr ? options.cvars : &m_ownCVars),
      m_reader([&fs](std::string_view path) -> std::optional<std::string> { return readUiFile(fs, path); }),
      m_registry(frameTypes(options.game)), m_vm(std::move(vm)), m_fonts(m_reader),
      m_script(FrameScript::create(m_vm, m_registry)) {
    if (options.game) {
        m_script->registerGameApi();
        loadGameTables(fs, m_script->environment());
        m_script->loadAddOn = [this](std::string_view name) { return loadAddOn(name); };
        m_script->addOnLoaded = [this](std::string_view name) {
            return std::ranges::any_of(m_loadedAddOns, [&](const std::string& n) { return core::iequals(n, name); });
        };
    } else {
        m_script->registerGlueApi();
        // The character screen reads the race and class tables.
        loadGameTables(fs, m_script->environment());
    }
    // The client registers its CVars before either UI (lastCharacterIndex, realmName, ...); a host's registry
    // already has them (and Config.wtf's values).
    if (options.cvars == nullptr) {
        core::registerClientCVars(m_ownCVars, m_script->environment().locale);
    }
    // The rest the client registers once the world is entered (the game UI's 0x0051D9B0, the camera, the
    // full-screen effects ...), before FrameXML loads; the glue screens do not know them. A second world keeps them.
    if (options.game) {
        core::registerWorldCVars(*m_cvars, m_script->environment().locale);
    }
    m_script->environment().cvars = m_cvars;
    // A texture's image size, from its BLP header (".blp" when the path has none).
    m_script->imageSize = [this](std::string_view path) -> std::optional<std::pair<float, float>> {
        std::string file(path);
        if (!file.contains('.')) {
            file += ".blp";
        }
        const auto data = m_fs->read(file);
        if (!data) {
            return std::nullopt;
        }
        const auto blp = formats::BlpFile::parse(*data);
        if (!blp) {
            return std::nullopt;
        }
        return std::pair{static_cast<float>(blp->width()), static_cast<float>(blp->height())};
    };
    // A model's header box and cameras (Model:SetModel); the client takes .mdx/.mdl names for .m2 too.
    m_script->modelInfo = [this](std::string_view path) -> std::optional<FrameScript::ModelInfo> {
        const auto data = m_fs->read(formats::m2Path(path));
        if (!data) {
            return std::nullopt;
        }
        const auto m2 = formats::parseM2(*data);
        if (!m2) {
            return std::nullopt;
        }
        return FrameScript::ModelInfo{.box = m2->bounds, .cameras = m2->cameras.size()};
    };
    auto& environment = m_script->environment();
    environment.screenWidth = options.screenWidth;
    environment.screenHeight = options.screenHeight;
    // Pixels per UI unit: the window's pixel height over the UI's height (768); without one, one.
    if (options.pixelHeight) {
        m_pixelsPerUnit = *options.pixelHeight / options.screenHeight;
        environment.pixelHeight = static_cast<int>(*options.pixelHeight);
        environment.pixelWidth = static_cast<int>(*options.pixelHeight * options.screenWidth / options.screenHeight);
    }
    // A FontString's font is rasterised at its height times its effective scale (orig: 0x00483750);
    // GetStringWidth/Height then report the size divided by that scale (0x00483E80/0x00483FA0). Passing
    // `m_pixelsPerUnit * scale` makes FontMeasure do both, and keeps the caller's units unscaled. T-0478.
    m_script->textSize = [this](const FontSpec& font, std::string_view text, float wrapWidth, float scale) {
        return m_fonts.measure(font, text, m_pixelsPerUnit * scale, wrapWidth);
    };
    m_script->textCaret = [this](const FontSpec& font, std::string_view text, std::size_t at, float scale) {
        return m_fonts.caretX(font, text, at, m_pixelsPerUnit * scale);
    };
    m_script->textLayout = [this](const FontSpec& font, std::string_view text, float wrapWidth, float scale,
                                  TextLayout& out) {
        const float perUnit = m_pixelsPerUnit * scale;
        if (!m_fonts.layout(font, text, perUnit, wrapWidth, out)) {
            return false;
        }
        // The frame script works in UI units; the renderer keeps its own pixel layout (T-0504).
        for (auto& glyph : out.glyphs) {
            glyph.x = static_cast<int>(std::lround(static_cast<float>(glyph.x) / perUnit));
        }
        for (auto& line : out.lines) {
            line.width = static_cast<int>(std::lround(static_cast<float>(line.width) / perUnit));
        }
        out.px = static_cast<int>(std::lround(static_cast<float>(out.px) / perUnit));
        out.lineStep = static_cast<int>(std::lround(static_cast<float>(out.lineStep) / perUnit));
        out.height = static_cast<int>(std::lround(static_cast<float>(out.height) / perUnit));
        return true;
    };
    m_loader = std::make_unique<FrameXmlLoader>(m_reader, m_registry, *m_script, options.debugLevel);
    m_debugLevel = options.debugLevel;
}

Interface::~Interface() = default;

std::expected<std::unique_ptr<Interface>, std::string> Interface::create(const vfs::FileSystem& fs,
                                                                         InterfaceOptions options) {
    auto vm = ScriptVm::create();
    if (!vm) {
        return std::unexpected(vm.error());
    }
    return std::make_unique<Interface>(Token{}, fs, options, std::move(*vm));
}

bool Interface::load(std::string_view toc, LoadLog& log) { return m_loader->loadToc(toc, log); }

// orig: LoadAddOn 0x00528920 -> 0x005F80B0. The add-on is the directory Interface\AddOns\<name> with a
// <name>.toc; it loads at most once ("Loading add-on <name>" heads its block in FrameXML.log) and fires
// ADDON_LOADED with its name. What the client checks before (0x005F7E90: disabled, banned, corrupt, the
// interface version, its dependencies) is not modelled: every add-on the archives have loads.
std::string Interface::loadAddOn(std::string_view name) {
    if (std::ranges::any_of(m_loadedAddOns, [&](const std::string& n) { return core::iequals(n, name); })) {
        return {};
    }
    const std::string toc = std::format(R"(Interface\AddOns\{}\{}.toc)", name, name);
    if (!m_fs->exists(toc)) {
        return "MISSING";
    }
    m_loadedAddOns.emplace_back(name);
    LoadLog block;
    m_loader->loadToc(toc, block);
    m_addOnLog.append(std::move(block), std::format("Loading add-on {}", name), m_debugLevel);
    const std::array args{std::string(name)};
    m_script->fireEvent("ADDON_LOADED", args);
    return {};
}

// orig: CGGameUI::Initialize 0x0052A980, after FrameXML.toc and Bindings.xml: the add-ons that load at
// start (0x005F84A0; ours are all load-on-demand), the saved variables (0x00512930; none kept), then the
// account data's callback 0x00518BF0 fires VARIABLES_LOADED (at once when the data is cached, which is
// the order here; later when it waits for the server), and with the player in the world 0x00528010
// fires PLAYER_LOGIN (once per UI) and PLAYER_ENTERING_WORLD.
UiScale gameUiScale(bool useUiScale, float uiScale, float aspect, float pixelHeight) {
    constexpr float kMinimum = 0.64f;    // 0x009FF0AC
    constexpr float kMinimumAuto = 0.9f; // 0x00A02A34
    constexpr float kUiHeight = 768.0f;  // 0x00A02A38
    // A window narrower than 4:3 (aspect * 3 < 4) gets at most aspect * 3/4.
    const auto narrowed = [aspect](float scale) {
        return aspect * 3.0f < 4.0f ? std::min(scale, aspect * 0.75f) : scale;
    };
    if (useUiScale) {
        if (const float scale = narrowed(uiScale); scale >= kMinimum) {
            return {.scale = scale, .fromCVar = true};
        }
    }
    const float scale = narrowed(pixelHeight <= kUiHeight ? 1.0f : kUiHeight / pixelHeight);
    return {.scale = std::max({scale, kMinimumAuto, kMinimum})};
}

// orig: 0x005F84A0 - the add-ons that load at start: every one the client knows of whose TOC does not say
// "## LoadOnDemand: 1". Of the archives' Blizzard add-ons that is Blizzard_TokenUI alone (checked live: loaded at
// login, TokenFrame there); they load by name, as the list the client walks is sorted.
void Interface::loadStartupAddOns() {
    std::vector<std::string> names;
    m_fs->list(R"(Interface\AddOns\*\*.toc)", [&](std::string_view path) {
        // Interface\AddOns\<name>\<name>.toc only.
        const auto parts = path.substr(std::string_view(R"(Interface\AddOns\)").size());
        const auto slash = parts.find_first_of("\\/");
        if (slash == std::string_view::npos) {
            return;
        }
        const auto dir = parts.substr(0, slash);
        if (core::iequals(parts.substr(slash + 1), std::format("{}.toc", dir))) {
            names.emplace_back(dir);
        }
    });
    std::ranges::sort(names, {}, [](const std::string& n) { return core::toLowerAscii(n); });
    for (const auto& name : names) {
        const auto text = m_fs->read(std::format(R"(Interface\AddOns\{}\{}.toc)", name, name));
        if (!text) {
            continue;
        }
        const Toc toc = parseToc(core::asChars(std::span<const std::uint8_t>(*text)));
        if (toc.value("LoadOnDemand") != "1") {
            loadAddOn(name);
        }
    }
}

bool Interface::loadBindings() {
    if (const auto wtf = m_fs->read(R"(WTF\DefaultBindings.wtf)")) {
        m_bindings.loadWtf(core::asChars(std::span<const std::uint8_t>(*wtf)));
    }
    const auto xml = m_fs->read(R"(Interface\FrameXML\Bindings.xml)");
    if (!xml || !m_bindings.loadXml(core::asChars(std::span<const std::uint8_t>(*xml)))) {
        return false;
    }
    // orig: 0x00562B80 copies a loaded binding set into the current one (set 3) and then fires UPDATE_BINDINGS,
    // which the action buttons answer by reading their keys (ActionButton_UpdateHotkeys).
    m_script->environment().bindings = &m_bindings;
    m_script->fireEvent("UPDATE_BINDINGS");
    return true;
}

bool Interface::runBinding(std::string_view key, bool down, bool (*wanted)(std::string_view command)) {
    const Bindings::Command* command = m_bindings.commandFor(key);
    if (command == nullptr || !wanted(command->name) || (!down && !command->runOnUp)) {
        return false;
    }
    lua_State* L = m_vm.state();
    lua_pushstring(L, down ? "down" : "up");
    lua_setglobal(L, "keystate");
    m_vm.run(command->script, command->name);
    return true;
}

void Interface::enterWorld() {
    loadStartupAddOns(); // only the game UI enters the world
    m_script->fireEvent("VARIABLES_LOADED");
    // The character's chat settings (orig: 0x00508320 without a chat-cache.txt): the original fires these right
    // after VARIABLES_LOADED (measured, T-0329).
    for (const auto& e : m_script->environment().chat.settingsEvents()) {
        m_script->fireEvent(e.name, std::span<const EventArg>(e.args));
    }
    // orig: 0x005240E0 after the account data (VARIABLES_LOADED) and before PLAYER_LOGIN.
    applyUiScale();
    m_inWorld = true;
    m_script->fireEvent("PLAYER_LOGIN");
    m_script->fireEvent("PLAYER_ENTERING_WORLD");
    // orig: 0x00528010 then clears the pet info (0x005D6E60 -> 0x005D6900 with no pet), which always ends in
    // 0x005D4AD0's PET_BAR_UPDATE: PetPaperDollFrame hides the Pets tab on it when there is no pet or companion.
    m_script->fireEvent("PET_BAR_UPDATE");
}

void Interface::applyUiScale() {
    if (Frame* parent = m_registry.findFrame("UIParent")) {
        auto& environment = m_script->environment();
        const core::CVar* widescreen = m_cvars->find("widescreen");
        const core::CVar* useUiScale = m_cvars->find("useUiScale");
        const core::CVar* uiScale = m_cvars->find("uiScale");
        const float aspect = (widescreen != nullptr && widescreen->getBool())
                                 ? environment.screenWidth / environment.screenHeight
                                 : 4.0f / 3.0f;
        const UiScale scale =
            gameUiScale(useUiScale != nullptr && useUiScale->getBool(), uiScale != nullptr ? uiScale->getFloat() : 1.0f,
                        aspect, static_cast<float>(environment.pixelHeight));
        parent->layout.scale = scale.scale;
        environment.uiParentScale = scale.scale;
        // UIParent's SetScale (0x00513240, 0x0051FB80) fires UPDATE_FLOATING_CHAT_WINDOWS (event 0x211); the
        // automatic path then DISPLAY_SIZE_CHANGED (0x1C1).
        m_script->fireEvent("UPDATE_FLOATING_CHAT_WINDOWS");
        if (!scale.fromCVar) {
            m_script->fireEvent("DISPLAY_SIZE_CHANGED");
        }
    }
}

void Interface::resize(float screenWidth, float pixelHeight) {
    auto& environment = m_script->environment();
    environment.screenWidth = screenWidth;
    m_pixelsPerUnit = pixelHeight / environment.screenHeight;
    environment.pixelHeight = static_cast<int>(pixelHeight);
    environment.pixelWidth = static_cast<int>(pixelHeight * screenWidth / environment.screenHeight);
    if (m_inWorld) {
        applyUiScale();
    }
}

void Interface::startGlue(std::string_view screen) {
    const std::array none{std::string{}};
    m_script->fireEvent("FRAMES_LOADED", none);
    const std::array first{std::string(screen)};
    m_script->fireEvent("SET_GLUE_SCREEN", first);
}

const DrawList& Interface::layout(const Frame* highlighted) {
    m_script->layoutMessageLogs(); // the message frames' lines for their size, scroll and fading
    m_drawList.collect(m_registry, screen(), highlighted, m_script.get());
    return m_drawList;
}

Screen Interface::screen() const {
    return {.width = m_script->environment().screenWidth, .height = m_script->environment().screenHeight};
}

} // namespace ow::ui
