#pragma once
// The 3D scene of a glue screen's Model frame (T-0242): the login screen's Northrend background and, later,
// the character screens'. The frame's model (ui::Frame::model) stands in a world::World of its own with no
// map, looked at through the model's camera (Model:SetCamera), lit by the model's own light and fogged with
// the frame's fog, in the frame's rectangle. The original draws it in CSimpleModel's render (0x0095FC30):
// viewport = the frame's rectangle clamped to the screen, depth cleared there, the camera's projection
// (0x004BECF0), then the scene.
//
// The character screen's selected character stands in the same scene, hung on the background model's
// attachment 0 (setCharacter, T-0403).
//
// Not yet: the frame's alpha (the login fade-in), the scene at its frame's strata and level (it goes under
// the whole 2D layer, which is right while nothing draws below a model frame), SetLight and SetPosition/SetFacing.
// The background and the character are lit with the frame's light sets when AddLight / AddCharacterLight filled
// them (T-0390).

#include "ow/formats/m2.hpp"
#include "ow/gx/renderer.hpp"

#include <glm/mat4x4.hpp>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ow::db {
class Database;
}
namespace ow::net {
struct CharacterInfo;
}
namespace ow::ui {
class Frame;
}
namespace ow::vfs {
class FileSystem;
}
namespace ow::world {
class World;
struct AnimTime;
} // namespace ow::world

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
    // The character the character screen shows (null: none), turned by `facing` (radians) on the background
    // model's attachment 0, as the client hangs the selected character's model there (orig: 0x004E3CD0 attaches
    // it with CM2Model 0x00831630 to the background's attachment 0 - a pet, the character's +0x18C, to 1, not
    // drawn here - and 0x004E2E70 -> 0x008251D0 sets its local transform: no offset, rotated about z by the
    // facing, scale 1). Its model loads on the World's worker and shows once loaded. Call before update.
    // Not modelled: a ghost's look (0x004E2CE0, spell visual 0x3DD's colours) and the glow (0x008C02E0).
    void setCharacter(const net::CharacterInfo* character, float facing);
    // Draws the scene in `area` (pixels) of the frame being recorded. Call before the 2D layer.
    void draw(const gx::FrameContext& frame, const vk::Rect2D& area);

private:
    GlueModelScene(const vfs::FileSystem& fs, std::unique_ptr<world::World> world);
    void load(const std::string& file);
    void removeCharacter();
    [[nodiscard]] world::AnimTime animTime() const;
    void placeCharacter();

    const vfs::FileSystem* m_fs; // never null
    std::unique_ptr<world::World> m_world;
    const ui::Frame* m_frame = nullptr;   // the frame shown, as of the last update
    std::string m_file;                   // the model loaded (or that failed), as the frame named it
    std::optional<formats::M2Model> m_m2; // its cameras' tracks
    std::uint32_t m_unit = 0;
    int m_sequence = -1;            // the animation id playing
    std::size_t m_data = 0;         // its data sequence
    double m_timeMs = 0.0;          // into it
    double m_globalMs = 0.0;        // the global sequences' clock
    std::vector<glm::mat4> m_bones; // the background's bones at animTime(), for its attachment

    std::optional<std::uint64_t> m_characterGuid; // the character asked for
    std::uint32_t m_characterTicket = 0;          // its model loading (World::requestUnit)
    std::uint32_t m_characterUnit = 0;            // its model, once loaded
    float m_characterScale = 1.0f;                // its look's scale
    float m_facing = 0.0f;
};

} // namespace ow::app
