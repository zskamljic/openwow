/// @file interface.cpp
#include "ow/ui/interface.hpp"
#include "ow/ui/toc.hpp"

#include "ow/core/bytes.hpp"
#include "ow/core/file.hpp"
#include "ow/core/log.hpp"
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
#include <optional>
#include <span>
#include <string_view>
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
                return {std::string(group.getString(F::kName)), std::string(group.getLocString(F::kNameFemale))};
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

// A model's header box, cameras and sequences (Model:SetModel); the client takes .mdx/.mdl names for .m2 too. Each
// animation id with its first sequence's length (the data sequence's when it is an alias).
std::optional<FrameScript::ModelInfo> modelInfo(const vfs::FileSystem& fs, std::string_view path) {
    const auto data = fs.read(formats::m2Path(path));
    if (!data) {
        return std::nullopt;
    }
    const auto m2 = formats::parseM2(*data);
    if (!m2) {
        return std::nullopt;
    }
    FrameScript::ModelInfo info{.box = m2->bounds, .cameras = m2->cameras.size(), .sequences = {}};
    for (std::size_t i = 0; i < m2->sequences.size(); ++i) {
        const auto id = m2->sequences[i].id;
        if (m2->sequences[i].variation == 0 && m2->findSequence(id) == i) {
            info.sequences.emplace_back(id, m2->sequences[m2->dataSequence(i)].duration);
        }
    }
    return info;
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
        m_script->addOns = &m_addOns;
        m_script->resetAddOnStates = [this] { loadAddOnStates(); };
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
    m_script->modelInfo = [this](std::string_view path) { return modelInfo(*m_fs, path); };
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
    if (options.game) {
        m_addOnFiles = std::move(options.addOnFiles);
        scanAddOns();
    }
}

Interface::~Interface() = default;

std::expected<std::unique_ptr<Interface>, std::string> Interface::create(const vfs::FileSystem& fs,
                                                                         InterfaceOptions options) {
    auto vm = ScriptVm::create();
    if (!vm) {
        return std::unexpected(vm.error());
    }
    return std::make_unique<Interface>(Token{}, fs, std::move(options), std::move(*vm));
}

bool Interface::load(std::string_view toc, LoadLog& log) { return m_loader->loadToc(toc, log); }

std::filesystem::path Interface::accountDir() const {
    return m_addOnFiles.wtf / "Account" / core::toUpperAscii(m_addOnFiles.account);
}

std::filesystem::path Interface::characterDir() const {
    return accountDir() / m_addOnFiles.realm / m_addOnFiles.character;
}

// orig: 0x005F8F50. The disk first (0x00404A80 over the client directory's index), then the archives' listing:
// each directory under Interface\AddOns holding a .toc file is an add-on when <dir>\<dir>.toc reads
// (0x005F8E80 -> 0x005F86A0), the first spelling of a name winning. The disk index's order is Windows' (names
// compared upper-cased); under Wine it is whatever the directory gives, so ours sorts as NTFS lists.
void Interface::scanAddOns() {
    const std::string_view root = R"(Interface\AddOns\)";
    const auto add = [&](const std::string& dir) {
        if (m_addOns.find(dir) != nullptr) {
            return;
        }
        const auto text = m_reader(std::format(R"({}{}\{}.toc)", root, dir, dir));
        if (text) {
            m_addOns.add(parseAddOnToc(dir, *text, m_script->environment().locale));
        }
    };
    std::vector<std::string> disk;
    m_fs->listLoose(root, [&](std::string_view name, bool isDirectory) {
        if (!m_addOnFiles.installed || !isDirectory) {
            return;
        }
        bool hasToc = false;
        m_fs->listLoose(std::format("{}{}", root, name),
                        [&](std::string_view file, bool) { hasToc = hasToc || core::iendsWith(file, ".toc"); });
        if (hasToc) {
            disk.emplace_back(name);
        }
    });
    std::ranges::sort(disk, {}, [](const std::string& n) { return core::toUpperAscii(n); });
    for (const auto& dir : disk) {
        add(dir);
    }
    std::vector<std::string> archived;
    m_fs->list(std::format("{}*.toc", root), [&](std::string_view path) {
        const auto rest = path.substr(root.size());
        const auto slash = rest.find_first_of("\\/");
        if (slash != std::string_view::npos) {
            archived.emplace_back(rest.substr(0, slash));
        }
    });
    std::ranges::sort(archived, {}, [](const std::string& n) { return core::toUpperAscii(n); });
    for (const auto& dir : archived) {
        add(dir);
    }
    // No server answer is kept yet (SMSG_ADDON_INFO, 0x005F79A0): nothing is hidden, and a Secure add-on counts as
    // signed (0x008165E0 answering 3 for the archives' Blizzard add-ons), which is what the client ends with.
    for (auto& addOn : m_addOns.all()) {
        if (addOn.secure) {
            addOn.security = AddOnSecurity::Secure;
        }
    }
    m_addOns.finish();
    loadAddOnStates();
}

// orig: 0x005F91E0, the character's file, else the account's (then the character's is written at logout).
void Interface::loadAddOnStates() {
    if (m_addOnFiles.wtf.empty()) {
        m_addOns.loadStates({});
        return;
    }
    if (const auto bytes = core::readFile(characterDir() / "AddOns.txt")) {
        m_addOns.loadStates(core::asChars(std::span<const std::uint8_t>(*bytes)));
    } else if (const auto account = core::readFile(accountDir() / "AddOns.txt")) {
        m_addOns.loadStates(core::asChars(std::span<const std::uint8_t>(*account)));
        m_addOns.markStatesChanged();
    } else {
        m_addOns.loadStates({});
    }
}

// orig: LoadAddOn 0x00528920: 0x005F80B0 with LoadOnDemand allowed; when it does not load, 0x005F7E90's reason
// ("UNKNOWN_ERROR" when that finds none). Its FrameXML.log block goes to addOnLog().
std::string Interface::loadAddOn(std::string_view name) {
    if (loadAddOnNow(name, true, m_addOnLog)) {
        return {};
    }
    const core::CVar* check = m_cvars->find("checkAddonVersion");
    const AddOnCheck why = m_addOns.canLoad(name, true, check != nullptr && check->getInt() != 0);
    if (!why.ok && (why.reason != AddOnReason::Loadable || why.dependency != AddOnReason::Loadable)) {
        return addOnReasonText(why.reason, why.dependency);
    }
    return "UNKNOWN_ERROR";
}

// orig: 0x005F80B0. Loads at most once: the checks (0x005F7E90), the optional dependencies (whatever they answer),
// the required ones (any failing undoes the load), then the TOC's files with the add-on's name and table as `...`
// and its taint unless it is secure, its Bindings.xml, its saved variables (the account's, then the character's),
// "Loading add-on <name>" over the block, ADDON_LOADED, and the add-ons that LoadWith it.
// NOLINTNEXTLINE(misc-no-recursion) dependencies and LoadWith as the client walks them; `loading` ends a cycle
bool Interface::loadAddOnNow(std::string_view name, bool ignoreLoadOnDemand, LoadLog& log) {
    AddOn* addOn = m_addOns.find(name);
    if (addOn == nullptr) {
        return false;
    }
    if (addOn->loading) {
        return true;
    }
    const core::CVar* check = m_cvars->find("checkAddonVersion");
    if (!m_addOns.canLoad(name, ignoreLoadOnDemand, check != nullptr && check->getInt() != 0).ok) {
        return false;
    }
    addOn->loading = true;
    const std::string addOnName = addOn->name; // the catalog does not grow while we load, but keep our own copy
    const std::vector<std::string> optional = addOn->optionalDeps;
    for (const auto& dependency : optional) {
        (void)loadAddOnNow(dependency, true, log);
    }
    const std::vector<std::string> required = m_addOns.find(addOnName)->requiredDeps;
    for (const auto& dependency : required) {
        if (!loadAddOnNow(dependency, true, log)) {
            m_addOns.find(addOnName)->loading = false;
            return false;
        }
    }
    LoadLog block;
    const bool secure = m_addOns.find(addOnName)->security == AddOnSecurity::Secure;
    m_vm.beginAddOn(addOnName, secure ? std::string_view{} : std::string_view{addOnName});
    m_loader->loadToc(std::format(R"(Interface\AddOns\{}\{}.toc)", addOnName, addOnName), block);
    m_vm.endAddOn();
    if (const auto xml = m_reader(std::format(R"(Interface\AddOns\{}\Bindings.xml)", addOnName))) {
        (void)m_bindings.loadXml(*xml);
    }
    if (!m_addOnFiles.wtf.empty()) {
        const std::string file = std::format("{}.lua", addOnName);
        loadSavedVariables(
            accountDir() / "SavedVariables" / file,
            std::format(R"(WTF\Account\{}\SavedVariables\{})", core::toUpperAscii(m_addOnFiles.account), file), block);
        loadSavedVariables(characterDir() / "SavedVariables" / file,
                           std::format(R"(WTF\Account\{}\{}\{}\SavedVariables\{})",
                                       core::toUpperAscii(m_addOnFiles.account), m_addOnFiles.realm,
                                       m_addOnFiles.character, file),
                           block);
    }
    log.append(std::move(block), std::format("Loading add-on {}", addOnName), m_debugLevel);
    m_addOns.find(addOnName)->loaded = true;
    const std::array args{addOnName};
    m_script->fireEvent("ADDON_LOADED", args);
    const std::vector<std::size_t> withMe = m_addOns.find(addOnName)->loadWithMe;
    for (const std::size_t i : withMe) {
        (void)loadAddOnNow(m_addOns.all()[i].name, ignoreLoadOnDemand, log); // the list does not grow while loading
    }
    return true;
}

// orig: 0x00818C40. The chunk runs with a fresh table as its environment and "SavedVariables" as its taint; then
// each string key of that table is set in _G. A file that does not read is no error (the caller checked it exists);
// a compile or run error goes to the load log.
void Interface::loadSavedVariables(const std::filesystem::path& file, std::string_view chunkName, LoadLog& log) {
    const auto bytes = core::readFile(file);
    if (!bytes) {
        return;
    }
    const auto code = core::asChars(std::span<const std::uint8_t>(*bytes));
    lua_State* L = m_vm.state();
    const std::string chunk = std::format("@{}", chunkName);
    if (luaL_loadbuffer(L, code.data(), code.size(), chunk.c_str()) != 0) {
        const char* message = lua_tostring(L, -1);
        log.error(message != nullptr ? message : "(error object is not a string)");
        lua_pop(L, 1);
        return;
    }
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfenv(L, -3); // the chunk's globals are the table
    lua_insert(L, -2);  // table, chunk
    const auto scope = ow_taint_begin(L);
    ow_taint_set(L, ow_taint_intern(L, "SavedVariables"));
    const bool ran = m_vm.call(0, 0);
    ow_taint_end(L, scope);
    if (!ran) {
        log.error(m_vm.errors().back());
        lua_pop(L, 1);
        return;
    }
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            lua_pushvalue(L, -2);            // key, value, key
            lua_insert(L, -2);               // key, key, value
            lua_rawset(L, LUA_GLOBALSINDEX); // 0x0084E970, the raw set the client uses on its registry too
        } else {
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
}

void Interface::saveAddOns() {
    if (m_addOnFiles.wtf.empty()) {
        return;
    }
    std::error_code ec;
    const auto accountVariables = accountDir() / "SavedVariables";
    const auto characterVariables = characterDir() / "SavedVariables";
    std::filesystem::create_directories(accountVariables, ec);
    std::filesystem::create_directories(characterVariables, ec);
    // orig: 0x005F5620's per-file step: no names removes the file; else the old one is kept as .bak and the variables
    // are written.
    const auto write = [&](const std::filesystem::path& file, const std::vector<std::string>& names) {
        std::error_code e;
        if (names.empty()) {
            std::filesystem::remove(file, e);
            return;
        }
        if (std::filesystem::exists(file, e)) {
            std::filesystem::path backup = file;
            backup += ".bak";
            std::filesystem::rename(file, backup, e);
        }
        if (const auto written = core::writeFile(file, core::asBytes(savedVariablesText(m_vm.state(), names)));
            !written) {
            log::warn("ui: cannot save {}: {}", file.string(), written.error());
        }
    };
    for (auto& addOn : m_addOns.all()) {
        if (!addOn.loading) {
            continue;
        }
        const std::string file = std::format("{}.lua", addOn.name);
        write(accountVariables / file, addOn.savedVariables);
        write(characterVariables / file, addOn.savedVariablesPerCharacter);
        if (addOn.savedVariablesPerCharacter.empty()) {
            std::filesystem::remove(accountDir() / m_addOnFiles.realm / "SavedVariables" / file, ec);
        }
        addOn.loading = false;
        addOn.loaded = false;
    }
    // orig: 0x005F76A0, only when a state changed.
    if (m_addOns.statesChanged()) {
        std::filesystem::create_directories(characterDir(), ec);
        if (const auto written = core::writeFile(characterDir() / "AddOns.txt", core::asBytes(m_addOns.statesText()));
            !written) {
            log::warn("ui: cannot save AddOns.txt: {}", written.error());
        }
    }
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

// orig: 0x005F84A0, in the client's list order: an add-on with LoadManagers becomes LoadOnDemand when one of them
// loads (it waits for its manager); every other one loads unless it is LoadOnDemand or cannot (0x005F80B0).
void Interface::loadStartupAddOns() {
    LoadLog& log = m_addOnLog;
    // The list does not grow while add-ons load, so the references stay put.
    for (AddOn& addOn : m_addOns.all()) {
        for (const auto& manager : addOn.loadManagers) {
            if (loadAddOnNow(manager, false, log)) {
                addOn.loadOnDemand = true;
                break;
            }
        }
        if (!addOn.loadOnDemand) {
            (void)loadAddOnNow(addOn.name, false, log);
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
