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

#include "ow/app/spell_visuals.hpp"
#include "ow/formats/m2.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/ui/widget.hpp"
#include "ow/world/lighting.hpp"

#include <glm/mat4x4.hpp>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ow::core {
class CVarRegistry;
}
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
struct CharacterLook;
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
    // it with CM2Model 0x00831630 to the background's attachment 0 and its pet, the character's +0x18C, to 1;
    // 0x004E2E70 -> 0x008251D0 sets the character's local transform: no offset, rotated about z by the facing,
    // scale 1). The models load on the World's worker and show once loaded. Call before update.
    // A ghost (flags 0x2000) gets spell visual kit 989, the ghost lights (dressGhost, modelLight) and the death
    // screen effect (draw). Not modelled: the pet's display opacity.
    void setCharacter(const net::CharacterInfo* character, float facing);
    // Draws the scene in `area` (pixels) of the frame being recorded and ends the frame's 3D scene (the glow or the
    // ghost's death effect is applied to what was drawn so far: FrameContext::endScene). Call before the 2D layer.
    // `cvars` holds ffxDeath, which turns the ghost's effect off.
    void draw(const gx::FrameContext& frame, const vk::Rect2D& area, const core::CVarRegistry& cvars);

private:
    GlueModelScene(const vfs::FileSystem& fs, const db::Database& db, std::unique_ptr<world::World> world);
    // A model hung on the background (the character, its pet): loading on the World's worker, then its unit.
    struct Hung {
        std::uint32_t ticket = 0; // World::requestUnit
        std::uint32_t unit = 0;
        float scale = 1.0f; // its own
        void remove(world::World& world);
        void request(world::World& world, world::CharacterLook look, float lookScale);
    };
    void place(Hung& hung, std::uint32_t attachment, float facing, std::size_t lightSlot);
    void dressGhost(std::uint32_t unit);
    [[nodiscard]] std::optional<world::ModelLight> modelLight(const ui::Frame::ModelScene& model,
                                                              ui::Frame::ModelScene::LightSetId live) const;
    [[nodiscard]] bool modelFog(const ui::Frame::ModelScene& model, ui::Frame::ModelScene::LightSetId live) const;
    void load(const std::string& file);
    void removeCharacter();
    [[nodiscard]] world::AnimTime animTime() const;
    void placeCharacter();

    const vfs::FileSystem* m_fs; // never null
    const db::Database* m_db;    // never null
    std::unique_ptr<world::World> m_world;
    const ui::Frame* m_frame = nullptr;   // the frame shown, as of the last update
    std::string m_file;                   // the model loaded (or that failed), as the frame named it
    std::optional<formats::M2Model> m_m2; // its cameras' tracks
    std::uint32_t m_unit = 0;
    int m_sequence = -1;            // the animation id playing
    std::size_t m_data = 0;         // its data sequence
    double m_timeMs = 0.0;          // into it
    double m_globalMs = 0.0;        // the global sequences' clock
    std::vector<glm::mat4> m_bones; // the background's bones at animTime(), for its attachment and lights
    std::vector<world::GxPointLight> m_pointLights; // the background M2's live point lights (reused each frame)

    std::optional<std::uint64_t> m_characterGuid;  // the character asked for
    Hung m_character;                              // on attachment 0, lit with unit light 0
    Hung m_pet;                                    // on attachment 1, lit with unit light 1
    bool m_ghost = false;                          // the character is a ghost (flags 0x2000)
    std::unique_ptr<DbVisualCatalog> m_visuals;    // the ghost's spell visual kit
    std::optional<world::ModelLight> m_ghostLight; // LightParams 3 at midnight (modelLight)
    float m_facing = 0.0f;
};

} // namespace ow::app
