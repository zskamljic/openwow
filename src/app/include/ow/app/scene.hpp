#pragma once

// The rendered world and what stands in it: loads a map around a position, spawns the
// --character/--creature (as the player in player mode, or as a preview unit), and moves the
// player and its camera each frame. A map change is another load().

#include "ow/app/look.hpp"
#include "ow/app/mount_rig.hpp"
#include "ow/app/options.hpp"
#include "ow/app/passenger.hpp"
#include "ow/app/screen_effect.hpp"
#include "ow/app/vehicle_seats.hpp"
#include "ow/core/random.hpp"
#include "ow/gx/glow.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/player.hpp"
#include "ow/world/vehicle_seat.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>

namespace ow::vfs {
class FileSystem;
}
namespace ow::core {
class CVarRegistry;
}
namespace ow::db {
class Database;
}
namespace ow::gx {
class Renderer;
}
namespace ow::world {
struct CharacterLook;
class World;
} // namespace ow::world

namespace ow::app {

class Scene {
public:
    // The renderer, file system and database must outlive the scene.
    Scene(gx::Renderer& renderer, const vfs::FileSystem& fs, const db::Database& db, const Options& options);
    ~Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) = delete;
    Scene& operator=(Scene&&) = delete;

    // (Re)creates the world for `map` around `position` and spawns the configured unit: the player
    // facing `yaw`, or a preview unit at --unit-at (default: 5 yards in front of `camera`).
    std::expected<void, std::string> load(const std::string& map, glm::dvec3 position, float yaw,
                                          const world::Camera& camera);

    world::World* world() { return m_world.get(); }                               // null before load()
    world::PlayerController* player() { return m_player ? &*m_player : nullptr; } // null unless player mode
    // The transport the player rides, if any (T-0358); reset by load().
    Passenger& passenger() { return m_passenger; }
    // The unit the controller stands for (Session::activeMover: our player, or a vehicle we drive; docs/re/
    // vehicles.md); 0 until the first, and again after load().
    [[nodiscard]] std::uint64_t controlledUnit() const { return m_controlledUnit; }
    void setControlledUnit(std::uint64_t guid) { m_controlledUnit = guid; }
    // The vehicle seat our own unit should hang on this frame (T-0461); nullopt when not seated.
    struct PlayerVehicleSeat {
        std::uint32_t vehicleUnit = 0;
        world::VehicleSeatPose pose;
        std::optional<std::uint16_t> animation; // the ride animation chosen from VehicleSeat.dbc
    };
    void setPlayerVehicleSeat(std::optional<PlayerVehicleSeat> seat) { m_playerVehicleSeat = seat; }
    // Our mount this frame (Session::mountDisplay, T-0517): 0 for none. placePlayerUnit puts it where we are.
    void setPlayerMount(std::uint32_t display);
    // The Vehicle.dbc/VehicleSeat.dbc row for a vehicle and seat index (T-0461); empty when absent.
    [[nodiscard]] std::optional<VehicleSeatVisual> vehicleSeatVisual(std::uint32_t vehicleId,
                                                                     std::uint8_t seatIndex) const;
    // Draws our unit where the controller is now (after Passenger::carry moved it with a transport),
    // then attaches it to the vehicle seat the app published, if any.
    // Whether placePlayerUnit put us on our mount this frame.
    [[nodiscard]] bool playerMounted() const { return m_playerMounted; }
    void placePlayerUnit();
    // The unit we are drawn as (the player's), so the app can change how it looks - dead, ghost.
    [[nodiscard]] std::uint32_t playerUnit() const { return m_playerUnit; }
    // What load() built that unit from: the options' character and what it wears, or their creature display.
    [[nodiscard]] const Look& builtLook() const { return m_builtLook; }
    // Draws us as `unit` from now on (ObjectPresenter::syncSelf: a new look's model has loaded) and removes the old
    // one: its scale, its collision size for the controller (the client's 0x0073E410 takes the size from the new
    // model's record), its attack animations and the ghost look go with it.
    void replacePlayerUnit(std::uint32_t unit, float scale, const world::UnitShape& collision);
    // Draws our own unit as a spirit (translucent, World::setUnitGhost). Remembered, so the renderer
    // is only touched when the state changes.
    void setGhostLook(bool ghost);
    // The player's ScreenEffect.dbc row (app::playerScreenEffect; 0 none): its full-screen effect over the world and
    // its LightParams slot for the world's light (orig: 0x004F7020, app::worldScreenEffect). Looked up when it changes.
    void setScreenEffect(std::uint32_t id);
    [[nodiscard]] std::uint32_t screenEffectId() const noexcept { return m_screenEffectId; }
    // This frame's full-screen effect: the row's, moved on by `dt` (the nether world's field and fade, the special
    // effect's noise row and fade), or the glow
    // with nothing to add when the row's effect is switched off by its CVar (screenEffectCVar).
    void updateScreenEffect(float dt, const world::Camera& camera, const core::CVarRegistry& cvars);
    // What updateScreenEffect decided; the glow until it runs.
    struct FrameEffect {
        gx::ScreenEffect effect = gx::ScreenEffect::Glow;
        bool disabled = false; // the effect's CVar is 0: no effect at all (out = scene)
        gx::NetherParams nether;
        gx::SpecialParams special;
        void apply(gx::FfxParams& params) const;
    };
    [[nodiscard]] const FrameEffect& frameEffect() const { return m_frameEffect; }
    // The two attack animations our own model can swing with (M2Renderer::unitSwingAnimations);
    // {0, 0} when it has none. Read once, at load().
    [[nodiscard]] std::pair<std::uint16_t, std::uint16_t> swingAnimations() const { return m_swingAnimations; }

    // Player mode: moves the player by `input`, updates its unit and makes `camera` follow it
    // (keeping the camera's lens settings), then streams the world around the player. `aspect` is the
    // window's width / height, for the camera's collision.
    void updatePlayer(float dt, const world::PlayerInput& input, world::Camera& camera, float aspect);
    // Preview mode: streams the world (one tile per frame) around the camera, and puts the preview
    // unit on the ground on the first frame its tile has arrived (it was placed before that).
    void updatePreview(const glm::dvec3& cameraPosition);

private:
    void setupUnit(const world::CharacterLook& look, std::uint32_t id, glm::dvec3 position, float yaw,
                   const world::Camera& camera);
    // The default preview placement happens in load(), when the tile under the unit may not have
    // arrived yet; updatePreview() finishes the job: it snaps the unit to the ground once the tile is in.
    void settlePreviewUnit();
    gx::Renderer& m_renderer;
    const vfs::FileSystem& m_fs;
    const db::Database& m_db;
    const Options& m_options;
    std::optional<core::RandomTable> m_randomTable; // from the player's own Wow.exe, read on first load
    std::unique_ptr<world::World> m_world;
    std::optional<world::PlayerController> m_player;
    Passenger m_passenger;
    std::uint64_t m_controlledUnit = 0;
    glm::dvec3 m_loggedCamera{0.0};
    std::uint32_t m_playerUnit = 0;
    std::optional<PlayerVehicleSeat> m_playerVehicleSeat;
    std::uint16_t m_playerSeatAnimation = 0xFFFF;
    MountRig m_playerMount;       // setPlayerMount
    bool m_playerMounted = false; // placePlayerUnit put us on it this frame (the rider's animation is the mount's)
    Look m_builtLook;
    // The preview unit (not player mode): its placement (the user's at --unit-at, or the default 5
    // yards in front of the camera), and whether the ground snap is still pending.
    std::uint32_t m_previewUnit = 0;
    glm::dvec3 m_previewAt{0.0};
    float m_previewOrientation = 0.0f;
    bool m_settleUnit = false;
    bool m_ghostLook = false;
    std::uint32_t m_screenEffectId = 0;
    WorldScreenEffect m_screenEffect; // the row's, applied to each world load() makes
    NetherWorldMotion m_nether;
    SpecialMotion m_special;
    FrameEffect m_frameEffect;
    std::pair<std::uint16_t, std::uint16_t> m_swingAnimations;
    float m_unitScale = 1.0f;
};

} // namespace ow::app
