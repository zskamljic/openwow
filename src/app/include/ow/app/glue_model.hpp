#pragma once
// The 3D scene of a glue screen's Model frame (T-0242): the login screen's Northrend background and, later,
// the character screens'. The frame's model (ui::Frame::model) stands in a world::World of its own with no
// map, looked at through the model's camera (Model:SetCamera), lit by the model's own light and fogged with
// the frame's fog, in the frame's rectangle. The original draws it in CSimpleModel's render (0x0095FC30):
// viewport = the frame's rectangle clamped to the screen, depth cleared there, the camera's projection
// (0x004BECF0), then the scene.
//
// Not yet: the frame's alpha (the login fade-in), the scene at its frame's strata and level (it goes under
// the whole 2D layer, which is right while nothing draws below a model frame), SetLight/Add*Light and
// SetPosition/SetFacing (the character screens', T-0114).

#include "ow/formats/m2.hpp"
#include "ow/gx/renderer.hpp"

#include <expected>
#include <memory>
#include <optional>
#include <string>

namespace ow::db {
class Database;
}
namespace ow::ui {
class Frame;
}
namespace ow::vfs {
class FileSystem;
}
namespace ow::world {
class World;
}

namespace ow::app {

class GlueModelScene {
public:
    // `fs` and `db` must outlive the scene.
    static std::expected<std::unique_ptr<GlueModelScene>, std::string>
    create(const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs, const db::Database& db);
    ~GlueModelScene();
    GlueModelScene(const GlueModelScene&) = delete;
    GlueModelScene& operator=(const GlueModelScene&) = delete;
    GlueModelScene(GlueModelScene&&) = delete;
    GlueModelScene& operator=(GlueModelScene&&) = delete;

    // Follows `frame`'s model: a new file is loaded (and a failed one logged once), a new sequence starts
    // from its beginning. Null shows nothing. `elapsed` (seconds) advances the camera with the animation.
    void update(const ui::Frame* frame, float elapsed);
    // Draws the scene in `area` (pixels) of the frame being recorded. Call before the 2D layer.
    void draw(const gx::FrameContext& frame, const vk::Rect2D& area);

private:
    GlueModelScene(const vfs::FileSystem& fs, std::unique_ptr<world::World> world);
    void load(const std::string& file);

    const vfs::FileSystem* m_fs; // never null
    std::unique_ptr<world::World> m_world;
    const ui::Frame* m_frame = nullptr;  // the frame shown, as of the last update
    std::string m_file;                  // the model loaded (or that failed), as the frame named it
    std::optional<formats::M2Model> m_m2; // its cameras' tracks
    std::uint32_t m_unit = 0;
    int m_sequence = -1;      // the animation id playing
    std::size_t m_data = 0;   // its data sequence
    double m_timeMs = 0.0;    // into it
    double m_globalMs = 0.0;  // the global sequences' clock
};

} // namespace ow::app
