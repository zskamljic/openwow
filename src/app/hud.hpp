#pragma once

// The interim in-world HUD (T-0122): what we target and how it is doing. Click a unit (or Tab
// through the enemies in reach) to target it; the server is told (CMSG_SET_SELECTION). Drawn over
// the world with the front end's 2D layer: our own frame and the target's (name, level, health,
// power), a ring at the target's feet, and names over the units the client names by default.
//
// Like screens.hpp it is a stand-in for the client's own FrameXML (PlayerFrame, TargetFrame,
// nameplates; T-0113/T-0114) and is meant to be deleted with it - keep it small. The targeting
// rules themselves (ow/app/targeting.hpp) are the client's and stay.

#include "ow/app/targeting.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/world/camera.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

union SDL_Event;

namespace ow::client {
class Session;
}
namespace ow::db {
class Database;
}
namespace ow::object {
class Object;
}
namespace ow::vfs {
class FileSystem;
}
namespace ow::world {
class World;
}

namespace ow::app {

class ObjectPresenter;

class Hud {
public:
    static std::expected<std::unique_ptr<Hud>, std::string> create(const gx::Device& device, vk::Format colorFormat,
                                                                   const vfs::FileSystem& fs, const db::Database& db);
    ~Hud();
    Hud(const Hud&) = delete;
    Hud& operator=(const Hud&) = delete;

    // One SDL event while in the world: clicks and Tab target, Escape clears the target. False
    // when the event is not the HUD's (Escape with nothing targeted: the app's own meaning).
    bool handle(const SDL_Event& event);
    // Presses Tab once from the code (--tab-after, for unattended captures).
    void pressTab() { m_tabPressed = true; }

    // Once per frame after the world moved: applies the frame's clicks and Tab presses, drops a
    // target that is gone, and finds the unit under the mouse.
    void update(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                const world::Camera& camera);
    // The overlay, after the world was drawn into `frame`.
    void draw(const gx::FrameContext& frame, client::Session& session, const world::World& world,
              const ObjectPresenter& presenter, const world::Camera& camera);

    [[nodiscard]] std::uint64_t target() const { return m_target; }

private:
    explicit Hud(const gx::Device& device);

    void setTarget(client::Session& session, std::uint64_t guid);
    // The unit whose model box the ray through pixel (x, y) enters first; 0 for none.
    std::uint64_t unitAt(float x, float y, const client::Session& session, const world::World& world,
                         const ObjectPresenter& presenter, const world::Camera& camera) const;
    void tab(client::Session& session, bool reverse);

    // How we react to `o` (kReaction*): the viewer's side, as the client colours and filters.
    int reactionOf(const object::Object& o, const client::Session& session) const;
    std::string nameOf(const object::Object& o, client::Session& session) const;

    void drawUnitFrame(float x, float y, const object::Object& o, client::Session& session, bool isTarget);
    void drawNames(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                   const world::Camera& camera);
    void drawSelectionRing(const object::Object& target, const client::Session& session, const world::World& world,
                           const ObjectPresenter& presenter, const world::Camera& camera);
    void shadowed(const ui::Font& font, float x, float y, std::string_view text, glm::vec4 color, float scale = 1.0f);

    const gx::Device* m_device;
    std::unique_ptr<ui::Draw2d> m_draw;
    ui::Font m_body;
    Factions m_factions;
    TabTargeting m_tab;

    std::uint64_t m_target = 0, m_mouseOver = 0;
    std::uint64_t m_serverTarget = 0; // our UNIT_FIELD_TARGET as the server last sent it
    float m_width = 0, m_height = 0;  // the last frame's extent: clicks are picked against it

    // Input collected by handle() for update(): a click is a press and release without dragging
    // (a drag turns the camera).
    float m_mouseX = -1, m_mouseY = -1;
    float m_pressX = 0, m_pressY = 0, m_dragged = 0;
    bool m_pressed = false;
    std::optional<std::pair<float, float>> m_click;
    bool m_tabPressed = false, m_tabReverse = false, m_clearPressed = false;
};

} // namespace ow::app
