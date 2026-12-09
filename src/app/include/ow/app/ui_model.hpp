#pragma once
// The PlayerModel frames of the world's UI (T-0348): CharacterModelFrame (PaperDollFrame) and DressUpModel show a
// copy of a unit's model (ui::Frame::ModelScene::unit), turned by SetRotation, in the frame's rectangle, at the
// frame's place among the 2D layer (Draw2d::record). docs/re/paperdoll.md "The model".
//
// The client copies the unit's model when SetUnit or RefreshUnit finds the unit (0x005977E0 -> 0x005975E0) and,
// for a frame without a camera of its own, gives it one when the model is there (CGCharacterModelBase's vtable
// +0xF8, 0x005977C0 -> 0x005974A0): the model's character info camera (M2 camera type 1), or without one a camera
// at (5.5556, 0, 2.4167) looking at the centre of the model's M2 header box, with a diagonal field of view of 0.5
// and a near plane of 1/36 (the camera's far plane stays 5000, 0x004BF770). The
// frame's light (CGCharacterModelBase's constructor 0x00597370, the CGxLight at +0x2B0): ambient 0.7 grey, diffuse
// (0.8, 0.8, 0.64), direction (0, 1, 0).
//
// Each frame gets a world::World of its own (no map), made the first time it shows a unit.
//
// A Model frame with a model file and no camera (FrameXML's ItemAnimTemplate, the bag-push animation) is drawn as the
// client draws a camera-less CSimpleModel (CSimpleModel_Render 0x0095FC30 -> 0x004BEE60): an orthographic view of the
// frame's rectangle in the client's normalised units (one is the screen's diagonal), the model's origin at the
// rectangle's bottom left, +y up, depths -500..500; its texture type 14 shows ReplaceIconTexture's image, its sequence
// stands at the frame's time (ui::Frame::ModelScene::timeMs), it is scaled by SetModelScale * the frame's scale *
// g_ddcHeight * 5/3 (0x0095FBA0) and the frame's alpha is its alpha (0x0095FB40).

#include "ow/formats/m2.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/vk.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ow::db {
class Database;
}
namespace ow::ui {
class Draw2d;
class Frame;
class GameWorld;
class Region;
struct Rect;
} // namespace ow::ui
namespace ow::vfs {
class FileSystem;
}
namespace ow::world {
class World;
}

namespace ow::app {

class LookResolver;

class UiModelScenes {
public:
    // `device` and `fs` must outlive the scenes.
    UiModelScenes(const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs);
    ~UiModelScenes();
    UiModelScenes(const UiModelScenes&) = delete;
    UiModelScenes& operator=(const UiModelScenes&) = delete;
    UiModelScenes(UiModelScenes&&) = delete;
    UiModelScenes& operator=(UiModelScenes&&) = delete;

    // `frame`'s unit in `pixels` (y down), recorded into `draw` at this point of its 2D layer. A new copy
    // (unitSerial) reads the unit from `world` again; without the world or the unit the last copy stays.
    // A frame with a model file instead of a unit draws that model (see above) at `alpha`.
    void paint(const ui::Frame& frame, const ui::Rect& pixels, ui::Draw2d& draw, const ui::GameWorld* world,
               float alpha);
    // A Texture's portrait (SetPortraitTexture): the same unit copy, looked through the model's portrait
    // camera (M2 camera type 0) instead of its character-info camera.
    void paintPortrait(const ui::Region& region, const ui::Rect& pixels, ui::Draw2d& draw, const ui::GameWorld* world);

private:
    struct Scene {
        std::unique_ptr<world::World> world;
        bool failed = false;                     // the World could not be made: never tried again
        std::uint32_t serial = 0;                // the copy asked for
        std::uint32_t dressSerial = 0;           // the DressUpModel item override asked for
        std::uint32_t ticket = 0;                // World::requestUnit
        std::uint32_t unit = 0;                  // the copy shown
        float scale = 1.0f;                      // its look's
        glm::vec3 target{0.0f};                  // its M2 header box's centre
        std::optional<formats::M2Camera> camera; // its character info camera, if it has one
        std::vector<std::uint32_t> globalLoops;  // its global sequences, for the camera's tracks
        vk::Rect2D area{};                       // where it is drawn this frame
    };
    // What a unit copy is asked to show: the frame's model scene and a portrait's scene differ only in
    // the camera they want, so both go through the same copies of the unit.
    struct SceneSpec {
        std::uint64_t unit = 0;
        std::uint32_t serial = 0;
        std::uint32_t dressSerial = 0;
        std::array<std::optional<std::uint32_t>, 19> dressItems{};
        float facing = 0.0f;
        bool portraitCamera = false;
    };
    // A model file's frame (paintFile).
    struct FileScene {
        std::unique_ptr<world::World> world;
        bool failed = false;      // the World could not be made: never tried again
        std::string file;         // the model shown (or that failed), as the frame named it
        std::string icon;         // its texture type 14's image, as the frame named it
        std::uint32_t unit = 0;   // 0: none
        std::uint32_t serial = 0; // the frame's sequenceSerial last applied
        vk::Rect2D area{};        // where it is drawn this frame (clamped to the screen)
        glm::vec2 size{0.0f};     // the frame's whole rectangle in pixels
        float scale = 1.0f;       // SetModelScale times the frame's scale
        float facing = 0.0f;      // SetFacing
    };
    void paintFile(const ui::Frame& frame, const ui::Rect& pixels, ui::Draw2d& draw, const ui::GameWorld& world,
                   float alpha);
    static void drawFile(const gx::FrameContext& frame, FileScene& scene);
    void copyUnit(Scene& scene, const SceneSpec& spec, const ui::GameWorld& world, std::uint64_t guid);
    void paintScene(const void* key, const SceneSpec& spec, const ui::Rect& pixels, ui::Draw2d& draw,
                    const ui::GameWorld* world);
    static void drawScene(const gx::FrameContext& frame, Scene& scene);

    const gx::Device* m_device; // never null
    vk::Format m_colorFormat;
    const vfs::FileSystem* m_fs; // never null
    const db::Database* m_db = nullptr;
    std::unique_ptr<LookResolver> m_looks;              // for m_db
    std::unordered_map<const void*, Scene> m_scenes;    // node-based: a Scene stays where it is
    std::unordered_map<const void*, FileScene> m_files; // likewise
};

} // namespace ow::app
