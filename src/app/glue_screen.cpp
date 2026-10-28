/// @file glue_screen.cpp

#include "ow/app/glue_screen.hpp"
#include "ow/core/log.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/resources.hpp"

#include <utility>

namespace ow::app {

namespace {

constexpr float kUiHeight = 768.0f; // the client's UI is 768 units high at any window size

} // namespace

std::expected<std::unique_ptr<GlueScreen>, std::string> GlueScreen::create(const gx::Device& device,
                                                                           vk::Format colorFormat,
                                                                           const vfs::FileSystem& fs, int pixelWidth,
                                                                           int pixelHeight) {
    auto draw = ui::Draw2d::create(device, colorFormat);
    if (!draw) {
        return std::unexpected(draw.error());
    }
    const auto height = static_cast<float>(pixelHeight);
    auto interface = ui::Interface::create(fs, {
                                                   .screenWidth = kUiHeight * static_cast<float>(pixelWidth) / height,
                                                   .screenHeight = kUiHeight,
                                                   .pixelHeight = height,
                                               });
    if (!interface) {
        return std::unexpected(interface.error());
    }
    ui::LoadLog loadLog;
    if (!(*interface)->load("Interface\\GlueXML\\GlueXML.toc", loadLog)) {
        return std::unexpected("glue: cannot load Interface\\GlueXML\\GlueXML.toc");
    }
    for (const auto& error : (*interface)->vm().errors()) {
        log::warn("glue: lua: {}", error);
    }
    (*interface)->startGlue("login");
    auto screen = std::make_unique<GlueScreen>(Token{}, device, fs, std::move(*draw), std::move(*interface));
    // Every font the font strings ask for, then the atlas once (Draw2d builds it a single time).
    if (auto fonts = screen->m_renderer.prepareFonts(screen->m_ui->registry(), screen->m_ui->pixelsPerUnit()); !fonts) {
        return std::unexpected(fonts.error());
    }
    gx::Uploader uploader(device);
    if (auto built = screen->m_draw->build(uploader); !built) {
        return std::unexpected(built.error());
    }
    log::info("glue: {} frames, {} to draw", screen->m_ui->registry().frames().size(),
              screen->m_ui->layout().items().size());
    return screen;
}

GlueScreen::GlueScreen(Token /*token*/, const gx::Device& device, const vfs::FileSystem& fs,
                       std::unique_ptr<ui::Draw2d> draw, std::unique_ptr<ui::Interface> ui)
    : m_device(&device), m_draw(std::move(draw)), m_images(device, fs, *m_draw), m_ui(std::move(ui)),
      m_renderer(*m_draw, m_ui->fonts(), m_ui->reader(), [this](std::string_view path) { return m_images.get(path); }) {
}

GlueScreen::~GlueScreen() {
    if (m_draw) {
        m_draw->release(*m_device);
    }
}

void GlueScreen::draw(const gx::FrameContext& frame) {
    const ui::DrawList& list = m_ui->layout();
    m_draw->begin(frame);
    m_renderer.draw(list, m_ui->screen(), m_ui->pixelsPerUnit());
    m_draw->end();
}

} // namespace ow::app
