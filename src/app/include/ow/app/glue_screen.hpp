#pragma once
// The glue screens as GlueXML draws them (T-0218): Interface\GlueXML\GlueXML.toc loaded, run and laid
// out by ow::ui::Interface and drawn by ow::ui::GlueRenderer, in the window's size. `--glue` shows the
// login screen this way instead of the interim front end (screens.hpp). Nothing reacts to input yet,
// and the screen's background model (the Model frame AccountLogin) is not drawn.

#include "ow/app/icons.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/glue_renderer.hpp"
#include "ow/ui/interface.hpp"

#include <expected>
#include <memory>
#include <string>

namespace ow::vfs {
class FileSystem;
}

namespace ow::app {

class GlueScreen {
    struct Token { // only create() makes one
        explicit Token() = default;
    };

public:
    // The UI laid out for a window `pixelWidth` x `pixelHeight` (768 UI units high, as the client's).
    // `device` and `fs` are non-owning observers and must outlive the screen.
    static std::expected<std::unique_ptr<GlueScreen>, std::string> create(const gx::Device& device,
                                                                          vk::Format colorFormat,
                                                                          const vfs::FileSystem& fs, int pixelWidth,
                                                                          int pixelHeight);
    GlueScreen(Token token, const gx::Device& device, const vfs::FileSystem& fs, std::unique_ptr<ui::Draw2d> draw,
               std::unique_ptr<ui::Interface> ui);
    ~GlueScreen();
    GlueScreen(const GlueScreen&) = delete;
    GlueScreen& operator=(const GlueScreen&) = delete;
    GlueScreen(GlueScreen&&) = delete;
    GlueScreen& operator=(GlueScreen&&) = delete;

    void draw(const gx::FrameContext& frame);

private:
    const gx::Device* m_device; // never null: the 2D layer's GPU objects go back to it
    std::unique_ptr<ui::Draw2d> m_draw;
    IconCache m_images;
    std::unique_ptr<ui::Interface> m_ui;
    ui::GlueRenderer m_renderer;
};

} // namespace ow::app
