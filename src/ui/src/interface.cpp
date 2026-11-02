/// @file interface.cpp
#include "ow/ui/interface.hpp"

#include "ow/core/bytes.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/m2.hpp"
#include "ow/vfs/filesystem.hpp"

#include <array>
#include <span>
#include <utility>

namespace ow::ui {

namespace {

std::span<const std::string_view> frameTypes(bool game) {
    return game ? std::span<const std::string_view>(kGameFrameTypes)
                : std::span<const std::string_view>(kGlueFrameTypes);
}

} // namespace

Interface::Interface(Token /*token*/, const vfs::FileSystem& fs, InterfaceOptions options, ScriptVm vm)
    // The archives, then the client's loose files (SimpleHTML's tos.html and the like live in Data/<locale>/).
    // The client's SFile looks at its disk index before the archives (0x00424780); only the order differs.
    : m_fs(&fs), m_reader([&fs](std::string_view path) -> std::optional<std::string> {
          std::vector<std::uint8_t> bytes;
          if (auto data = fs.read(path)) {
              bytes = std::move(*data);
          } else if (auto loose = fs.readLoose(path)) {
              bytes = std::move(*loose);
          } else {
              return std::nullopt;
          }
          const auto chars = core::asChars(std::span<const std::uint8_t>(bytes));
          return std::string(chars.begin(), chars.end());
      }),
      m_registry(frameTypes(options.game)), m_vm(std::move(vm)), m_fonts(m_reader),
      m_script(FrameScript::create(m_vm, m_registry)) {
    if (!options.game) {
        m_script->registerGlueApi();
    }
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
    auto& environment = m_script->environment;
    environment.screenWidth = options.screenWidth;
    environment.screenHeight = options.screenHeight;
    // Pixels per UI unit: the window's pixel height over the UI's height (768); without one, one.
    if (options.pixelHeight) {
        m_pixelsPerUnit = *options.pixelHeight / options.screenHeight;
        environment.pixelHeight = static_cast<int>(*options.pixelHeight);
        environment.pixelWidth = static_cast<int>(*options.pixelHeight * options.screenWidth / options.screenHeight);
    }
    m_script->textSize = [this](const FontSpec& font, std::string_view text, float wrapWidth) {
        return m_fonts.measure(font, text, m_pixelsPerUnit, wrapWidth);
    };
    m_loader = std::make_unique<FrameXmlLoader>(m_reader, m_registry, *m_script, options.debugLevel);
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

void Interface::startGlue(std::string_view screen) {
    const std::array none{std::string{}};
    m_script->fireEvent("FRAMES_LOADED", none);
    const std::array first{std::string(screen)};
    m_script->fireEvent("SET_GLUE_SCREEN", first);
}

const DrawList& Interface::layout(const Frame* highlighted) {
    m_drawList.collect(m_registry, screen(), highlighted);
    return m_drawList;
}

Screen Interface::screen() const {
    return {.width = m_script->environment.screenWidth, .height = m_script->environment.screenHeight};
}

} // namespace ow::ui
